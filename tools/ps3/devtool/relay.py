"""One PS3 Direct Connect client joining one Barony LAN host over ZeroTier."""
from ipaddress import IPv4Address, IPv4Interface
import json
import os
import select
import socket
import subprocess
import threading
import time

from bridge import PC, PS3

GAME_PORT = 57165
LISTEN = (PC[0], GAME_PORT)
MAX_PACKET = 512  # src/game.hpp

# Find-NetRoute reads Windows' routing decision locally. No peer probes.
# Pass only a validated numeric address, never user input as PowerShell code.
_ROUTES = r"""
$ErrorActionPreference = 'Stop'
$ps3 = Find-NetRoute -RemoteIPAddress 10.1.1.2 | Where-Object IPAddress
$peer = Find-NetRoute -RemoteIPAddress $env:BARONY_LAN_HOST | Where-Object IPAddress
$zt = @(Get-NetAdapter -InterfaceDescription 'ZeroTier*' -ErrorAction SilentlyContinue |
    Where-Object Status -eq Up | Select-Object -ExpandProperty InterfaceIndex)
[pscustomobject]@{
    console = $ps3.IPAddress
    source = $peer.IPAddress
    prefix = $peer.PrefixLength
    zerotier = ($zt -contains $peer.InterfaceIndex)
    own = $env:BARONY_LAN_HOST -in (Get-NetIPAddress -AddressFamily IPv4).IPAddress
} | ConvertTo-Json -Compress
"""


class RelayError(ValueError):
    """An actionable error for the local dashboard."""


def _routes(host):
    try:
        result = subprocess.run(
            ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", _ROUTES],
            env=dict(os.environ, BARONY_LAN_HOST=host), capture_output=True, check=True,
            timeout=8, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return json.loads(result.stdout)
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        raise RelayError("Could not check Windows routes. Check the PS3 cable and ZeroTier connection.") from exc


def _source(host):
    try:
        if not isinstance(host, str):
            raise ValueError
        peer = IPv4Address(host)
        if (peer.is_loopback or peer.is_link_local or peer.is_multicast or peer.is_reserved
                or int(peer) < 1 << 24 or host in (PC[0], PS3[0])):
            raise ValueError
    except ValueError:
        raise RelayError("Enter your friend's ZeroTier IPv4 address without a port.") from None
    route = _routes(str(peer))
    if route.get("console") != PC[0]:
        raise RelayError("The route to 10.1.1.2 must use 10.1.1.1 on the PS3 link.")
    if route.get("own"):
        raise RelayError("That address belongs to this PC. Enter your friend's ZeroTier IPv4 address.")
    if not route.get("zerotier"):
        raise RelayError("Windows isn't routing this host through ZeroTier. Check the address and network.")
    try:
        local = IPv4Interface((route["source"], route["prefix"]))
    except (KeyError, TypeError, ValueError):
        raise RelayError("ZeroTier needs an assigned IPv4 address.") from None
    if (peer not in local.network or peer in (local.ip, local.network.network_address,
                                              local.network.broadcast_address)):
        raise RelayError("Choose a different computer on this PC's ZeroTier subnet.")
    return str(local.ip)


def _socket(address, host=None):
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            udp.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        udp.bind(address)
        if host:
            # UDP connect selects a single return peer. It sends no datagram.
            udp.connect((host, GAME_PORT))
        udp.setblocking(False)
        return udp
    except OSError:
        udp.close()
        raise


def _join(data):
    # src/engine/lan_packets.hpp. Only a real join can select a return port.
    return (len(data) == 69 and data[:4] == b"JOIN" and data[48:56] == b"v5.0.2\0\0"
            and data[56] < 4)


class Relay:
    def __init__(self):
        self._control = threading.Lock()
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread = None
        self._running = False
        self._local = self._host = self._error = ""
        self._reset()

    def _reset(self):
        self._port = self._up = self._down = None
        self._up_packets = self._down_packets = self._up_bytes = self._down_bytes = 0

    def snapshot(self):
        with self._lock:
            now = time.monotonic()
            up = None if self._up is None else round(now - self._up, 1)
            down = None if self._down is None else round(now - self._down, 1)
            if not self._running:
                state = "Stopped"
            elif up is None:
                state = "Waiting for PS3"
            elif down is None:
                state = "Waiting for host"
            elif min(up, down) >= 5:
                state = "Idle"
            elif down >= 5:
                state = "Waiting for host"
            elif up >= 5:
                state = "Waiting for PS3"
            else:
                state = "Two-way traffic"
            return dict(running=self._running, state=state, local=self._local, host=self._host,
                        client_port=self._port, error=self._error, last_up=up, last_down=down,
                        up_packets=self._up_packets, down_packets=self._down_packets,
                        up_bytes=self._up_bytes, down_bytes=self._down_bytes)

    def start(self, host):
        # The routing check runs only on explicit Start, on the HTTP request
        # thread. It never takes a telemetry lock or blocks status reads.
        with self._control:
            if self._running:
                raise RelayError("Stop the active relay before starting another.")
            local = _source(host)
            try:
                lan = _socket(LISTEN)
            except OSError as exc:
                raise RelayError("Cannot use 10.1.1.1:57165. Check the PS3 link and close any local LAN host.") from exc
            try:
                remote = _socket((local, 0), host)
            except OSError as exc:
                lan.close()
                raise RelayError("Cannot open the game connection on ZeroTier.") from exc
            with self._lock:
                self._reset()
                self._local, self._host, self._error = local, host, ""
                self._running = True
            self._stop.clear()
            self._thread = threading.Thread(target=self._run, args=(lan, remote), daemon=True)
            self._thread.start()
            return self.snapshot()

    def stop(self):
        with self._control:
            self._stop.set()
            if self._thread is not None:
                self._thread.join()
                self._thread = None
            return self.snapshot()

    def _run(self, lan, remote):
        client = None
        greeted = False
        try:
            while not self._stop.is_set():
                ready, _, _ = select.select([lan, remote], [], [], .1)
                for sock in ready:
                    if self._stop.is_set():
                        return
                    # A JOIN handled earlier in this batch can close the
                    # previous lobby's socket while it is still in ready.
                    if sock is not lan and sock is not remote:
                        continue
                    try:
                        # Receive whole datagrams so an oversized one cannot
                        # become a valid packet by truncation.
                        data, peer = sock.recvfrom(65535)
                        if not 4 <= len(data) <= MAX_PACKET or data.startswith(b"SCAN"):
                            continue
                        if sock is lan:
                            if peer[0] != PS3[0] or peer[1] == PS3[1]:
                                continue
                            if data[:4] == b"JOIN":
                                if not _join(data):
                                    continue
                                if client is not None:
                                    # Even when the PS3 reuses its client port,
                                    # a fresh lobby must not inherit delayed replies.
                                    replacement = _socket((self._local, 0), self._host)
                                    remote.close()
                                    remote = replacement
                                client, greeted = peer, False
                                with self._lock:
                                    self._port = peer[1]
                                    self._down = None
                            elif peer != client or not greeted:
                                continue
                            remote.send(data)
                            with self._lock:
                                self._up = time.monotonic()
                                self._up_packets += 1
                                self._up_bytes += len(data)
                        elif client is not None:
                            # Both successful joins and lobby errors use SAFE/HELO.
                            if not greeted and not (len(data) >= 17 and data[:4] == b"SAFE"
                                                    and data[9:13] == b"HELO"):
                                continue
                            lan.sendto(data, client)
                            greeted = True
                            with self._lock:
                                self._down = time.monotonic()
                                self._down_packets += 1
                                self._down_bytes += len(data)
                    except (BlockingIOError, ConnectionResetError, ConnectionRefusedError):
                        # A lobby can close and reopen. Never retry a JOIN on
                        # the player's behalf or buffer stale game updates.
                        continue
        except OSError as exc:
            with self._lock:
                self._error = f"Game link stopped ({exc.errno}). Check both adapters and start again."
        finally:
            lan.close()
            remote.close()
            with self._lock:
                self._running = False
