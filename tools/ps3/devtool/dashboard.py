"""Run the Barony PS3 developer dashboard on IPv4 loopback only."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import re
import secrets
import socket
import threading
import time
import webbrowser

import capture
from bridge import Bridge, COMMANDS, RANGES, CHEATS, live
from relay import GAME_PORT, Relay, RelayError

HTTP = ("127.0.0.1", 57170)
ASSETS = {"index.html": "text/html", "dashboard.css": "text/css", "dashboard.js": "text/javascript"}
ROOT = Path(__file__).resolve().parent


class Handler(BaseHTTPRequestHandler):
    def setup(self):
        super().setup()
        self.connection.settimeout(5)

    def log_message(self, *args):
        pass

    def respond(self, code, body, mime="application/json", download=False):
        if mime == "application/json":
            body = json.dumps(body, allow_nan=False, separators=(",", ":")).encode()
        self.send_response(code)
        self.send_header("Content-Type", mime if mime == "image/png" else mime + "; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Content-Security-Policy", "default-src 'none'; script-src 'self'; style-src 'self'; "
                         "img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'")
        if mime == "image/png":
            self.send_header("Content-Disposition", 'attachment; filename="barony-' +
                             time.strftime('%Y%m%d-%H%M%S') + '.png"')
        elif download:
            self.send_header("Content-Disposition", 'attachment; filename="barony-ps3.log"')
        self.end_headers()
        try:
            self.wfile.write(body)
        except (ConnectionError, TimeoutError):
            pass

    def local(self):
        return (self.client_address[0] == HTTP[0] and
                self.headers.get_all("Host") == [self.server.authority] and
                self.headers.get("Sec-Fetch-Site", "none") in ("same-origin", "none"))

    def do_GET(self):
        if not self.local():
            return self.respond(403, {"error": "Use the local dashboard URL."})
        if self.path in self.server.assets:
            # A browser refresh can pick up UI changes without dropping the
            # active UDP connection or losing the log held by this process.
            path, mime = self.server.assets[self.path]
            try:
                data = path.read_bytes()
            except OSError:
                return self.respond(503, {"error": "Dashboard file unavailable. Refresh to retry."})
            return self.respond(200, data, mime)
        if self.path == "/api/config":
            return self.respond(200, dict(token=self.server.token, commands=COMMANDS, ranges=RANGES,
                                          cheats=CHEATS, demo=self.server.bridge.demo))
        if self.path == "/api/log":
            return self.respond(200, self.server.bridge.export(), "text/plain", download=True)
        if self.path == "/api/relay":
            return self.respond(200, self.server.relay.snapshot())
        state = re.fullmatch(r"/api/state\?after=([0-9]{1,20})", self.path)
        if state:
            return self.respond(200, self.server.bridge.snapshot(int(state[1])))
        self.respond(404, {"error": "Not found."})

    def do_POST(self):
        if self.path not in ("/api/command", "/api/screenshot", "/api/relay"):
            return self.respond(404, {"error": "Not found."})
        length = self.headers.get("Content-Length", "")
        if ("Transfer-Encoding" in self.headers or self.headers.get_all("Content-Length") != [length]
                or not re.fullmatch("[1-9][0-9]{0,2}", length) or int(length) > 512):
            return self.respond(400, {"error": "Expected a short JSON command."})
        # Drain bounded bodies even on rejected requests. Closing a socket
        # with unread input can reset the connection on Windows.
        try:
            body = self.rfile.read(int(length))
        except (TimeoutError, ConnectionError):
            return self.respond(408, {"error": "Request timed out."})
        if (not self.local() or self.headers.get_all("Origin") != ["http://" + self.server.authority]
                or self.headers.get_all("X-Barony-Token") != [self.server.token]):
            return self.respond(403, {"error": "Reopen the local dashboard to send commands."})
        if self.headers.get_content_type() != "application/json" or len(body) != int(length):
            return self.respond(400, {"error": "Expected a short JSON request."})
        try:
            msg = json.loads(body.decode("utf-8"))
        except ValueError:
            msg = None
        if self.path == "/api/relay":
            if self.server.bridge.demo:
                return self.respond(409, {"error": "The relay is disabled in simulation."})
            if msg == {"action": "stop"}:
                return self.respond(200, self.server.relay.stop())
            if (not isinstance(msg, dict) or msg.get("action") != "start" or
                    set(msg) not in ({"action", "host"}, {"action", "host", "mode", "port"})):
                return self.respond(400, {"error": "Expected an IPv4 relay target or a stop request."})
            try:
                # Older tabs only send a host, always on the original ZeroTier route.
                state = self.server.relay.start(msg["host"], msg.get("mode", "zerotier"),
                                                msg.get("port", GAME_PORT))
            except RelayError as exc:
                return self.respond(400, {"error": str(exc)})
            return self.respond(200, state)
        if self.path == "/api/screenshot":
            if not isinstance(msg, dict) or set(msg) != {"session"}:
                return self.respond(400, {"error": "Expected the active session."})
            return self.screenshot(msg["session"])
        if not isinstance(msg, dict) or set(msg) != {"command", "session"}:
            return self.respond(400, {"error": "Expected a command and session."})
        try:
            ident = self.server.bridge.command(msg["session"], msg["command"])
        except ValueError as exc:
            return self.respond(400, {"error": str(exc)})
        self.respond(202, {"id": ident})

    def screenshot(self, session):
        bridge = self.server.bridge
        with bridge.lock:
            enabled = (not bridge.demo and bridge.online(time.monotonic()) and
                       session == bridge.session and bridge.stats.get("screenshot") and
                       bridge.stats.get("state") in ("menu", "playing", "paused"))
            if enabled:
                bridge.log("system", "Screenshot requested")
        if not enabled:
            return self.respond(409, {"error": "Requires Barony 1.03 or later at the menu or in play."})
        # This handler has its own thread. Never hold the telemetry lock during
        # a frame transfer or PNG encoding, even if the browser stops reading.
        try:
            data = capture.capture_png(session)
        except capture.CaptureError as exc:
            with bridge.lock:
                bridge.log("error", str(exc))
            return self.respond(503, {"error": str(exc)})
        with bridge.lock:
            bridge.log("system", f"Screenshot received · {len(data):,} bytes")
        self.respond(200, data, "image/png")


class DashboardServer(ThreadingHTTPServer):
    # Windows can otherwise share the HTTP listener between two independent
    # dashboards even though only one of them receives the PS3 packets.
    if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
        allow_reuse_address = False

        def server_bind(self):
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            super().server_bind()


def server(bridge, port=HTTP[1]):
    http = DashboardServer((HTTP[0], port), Handler)
    http.authority = f"{HTTP[0]}:{http.server_port}"
    http.token = secrets.token_hex(24)
    http.bridge = bridge
    http.relay = Relay()
    http.assets = {("/" if name == "index.html" else "/" + name): (ROOT / name, mime)
                   for name, mime in ASSETS.items()}
    return http


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--demo", action="store_true", help="simulate telemetry without opening UDP")
    parser.add_argument("--open", action="store_true", help="open the dashboard in your browser")
    args = parser.parse_args()
    bridge = Bridge(args.demo)
    target = live
    if args.demo:
        from demo import simulate
        target = simulate
    try:
        http = server(bridge)
    except OSError as exc:
        parser.exit(1, f"Cannot serve the dashboard on {HTTP[0]}:{HTTP[1]} ({exc}).\n")
    stop = threading.Event()
    worker = threading.Thread(target=target, args=(bridge, stop), daemon=True)
    with http:
        worker.start()
        url = "http://" + http.authority + "/"
        mode = "Simulation only" if args.demo else "10.1.1.1:57169 <-> 10.1.1.2:57168"
        print(f"Barony PS3    {url}    {mode}\nPress Ctrl+C to close.", flush=True)
        if args.open:
            webbrowser.open(url)
        try:
            http.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            stop.set()
            http.relay.stop()
            worker.join(1)


if __name__ == "__main__":
    main()
