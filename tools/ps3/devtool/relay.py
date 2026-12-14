"""One PS3 Direct Connect client joining one Barony host via IPv4 or ZeroTier."""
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
TOOL_PORTS = (PS3[1], PC[1], 57170, 57172)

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
    same_link = ($ps3.InterfaceIndex -eq $peer.InterfaceIndex)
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
        raise RelayError("Could not check Windows routes. Check the PS3 cable and host network.") from exc


def _source(host, mode="zerotier"):
    try:
        if not isinstance(host, str):
            raise ValueError
        peer = IPv4Address(host)
        if (peer.is_loopback or peer.is_link_local or peer.is_multicast or peer.is_reserved
                or int(peer) < 1 << 24 or host in (PC[0], PS3[0])):
            raise ValueError
    except ValueError:
        raise RelayError("Enter the host's IPv4 address and UDP port in separate fields.") from None
    route = _routes(str(peer))
    if not isinstance(route, dict) or route.get("console") != PC[0]:
        raise RelayError("The route to 10.1.1.2 must use 10.1.1.1 on the PS3 link.")
    if route.get("own") is not False:
        raise RelayError("Choose a different computer or console as the host.")
    if route.get("same_link") is not False or route.get("source") == PC[0]:
        raise RelayError("The host must be reachable on a different adapter from your PS3.")
    if mode == "zerotier" and route.get("zerotier") is not True:
        raise RelayError("Windows isn't routing this host through ZeroTier. Check the address and network.")
    try:
        local = IPv4Interface((route["source"], route["prefix"]))
        if (local.ip.is_loopback or local.ip.is_unspecified or local.ip.is_link_local
                or local.ip.is_multicast or local.ip.is_reserved):
            raise ValueError
    except (KeyError, TypeError, ValueError):
        raise RelayError("The host network needs an assigned IPv4 address.") from None
    if mode == "zerotier" and peer not in local.network:
        raise RelayError("Choose a different computer on this PC's ZeroTier subnet.")
    if peer == local.ip or (local.network.prefixlen < 31 and
                            peer in (local.network.network_address, local.network.broadcast_address)):
        raise RelayError("Choose the IPv4 address of a single remote host.")
    return str(local.ip)


def _socket(address, remote=None):
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
            udp.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
        udp.bind(address)
        if remote:
            # UDP connect selects a single return peer. It sends no datagram.
            udp.connect(remote)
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
        self._mode, self._host_port = "zerotier", GAME_PORT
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
                        mode=self._mode, host_port=self._host_port,
                        client_port=self._port, error=self._error, last_up=up, last_down=down,
                        up_packets=self._up_packets, down_packets=self._down_packets,
                        up_bytes=self._up_bytes, down_bytes=self._down_bytes)

    def start(self, host, mode="zerotier", port=GAME_PORT):
        # The routing check runs only on explicit Start, on the HTTP request
        # thread. It never takes a telemetry lock or blocks status reads.
        with self._control:
            if self._running:
                raise RelayError("Stop the active relay before starting another.")
            if mode not in ("zerotier", "direct"):
                raise RelayError("Choose Direct IPv4 or ZeroTier.")
            if type(port) is not int or not 1024 <= port <= 65535 or port in TOOL_PORTS:
                raise RelayError("Use UDP port 1024–65535, excluding 57168, 57169, 57170 and 57172.")
            local = _source(host, mode)
            target = (host, port)
            try:
                lan = _socket(LISTEN)
            except OSError as exc:
                raise RelayError("Cannot use 10.1.1.1:57165. Check the PS3 link and close any local LAN host.") from exc
            try:
                remote = _socket((local, 0), target)
            except OSError as exc:
                lan.close()
                raise RelayError("Cannot open the game connection. Check the host and network adapter.") from exc
            with self._lock:
                self._reset()
                self._local, self._host, self._error = local, host, ""
                self._mode, self._host_port = mode, port
                self._running = True
            self._stop.clear()
            self._thread = threading.Thread(target=self._run, args=(lan, remote, target), daemon=True)
            self._thread.start()
            return self.snapshot()

    def stop(self):
        with self._control:
            self._stop.set()
            if self._thread is not None:
                self._thread.join()
                self._thread = None
            return self.snapshot()

    def _run(self, lan, remote, target):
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
                                    replacement = _socket((self._local, 0), target)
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
