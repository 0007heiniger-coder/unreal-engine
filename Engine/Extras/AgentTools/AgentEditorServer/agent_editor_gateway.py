#!/usr/bin/env python3
"""
Authenticated HTTP Gateway + Thin-Client Server for Unreal Engine 5.9 AgentEditor.

Wraps an `-AgentEditor -RenderOffScreen -AgentEditorCLI` process (either the dedicated
`AgentEditor` binary or `UnrealEditor -AgentEditor`), exposes health/readiness probes,
proxies JSON-RPC 2.0 calls over POST /api/rpc, provides live PNG backbuffer frames over
GET /api/frame.png (interactive fallback when WebRTC signaling is not attached), and serves
the minimal thin-client browser UI at GET /.

Zero third-party Python dependencies (standard library only).
"""

import argparse
import json
import os
import select
import shlex
import signal
import subprocess
import sys
import tempfile
import threading
import time
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

PREFIX = "AGENT_RPC:"


class AgentEditorProcess:
    def __init__(self, cmd, boot_timeout=180.0):
        self.cmd = cmd
        self.boot_timeout = boot_timeout
        self.proc = None
        self.ready = threading.Event()
        self.ready_payload = None
        self.lock = threading.Lock()
        self.pending = {}
        self.req_id = 0
        self.stdout_buf = bytearray()
        self.reader_thread = None
        self.frame_dir = tempfile.mkdtemp(prefix="agent_editor_frames_")
        self.frame_path = os.path.join(self.frame_dir, "live_frame.png")
        self.frame_lock = threading.Lock()
        self.last_error = None
        self.exited = False

    def start(self):
        print(f"[gateway] Launching: {' '.join(self.cmd)}", flush=True)
        self.proc = subprocess.Popen(
            self.cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )
        self.reader_thread = threading.Thread(target=self._read_loop, daemon=True)
        self.reader_thread.start()

    def _read_loop(self):
        fd = self.proc.stdout.fileno()
        try:
            while True:
                rlist, _, _ = select.select([fd], [], [], 0.25)
                if not rlist:
                    if self.proc.poll() is not None:
                        break
                    continue
                chunk = os.read(fd, 8192)
                if not chunk:
                    if self.proc.poll() is not None:
                        break
                    continue
                self.stdout_buf.extend(chunk)
                while True:
                    nl = self.stdout_buf.find(b"\n")
                    if nl == -1:
                        break
                    raw = bytes(self.stdout_buf[:nl])
                    del self.stdout_buf[: nl + 1]
                    line = raw.decode("utf-8", errors="replace").rstrip("\r")
                    self._handle_line(line)
        except Exception as exc:
            self.last_error = str(exc)
        finally:
            self.exited = True
            with self.lock:
                for entry in self.pending.values():
                    entry["error"] = "AgentEditor process exited"
                    entry["event"].set()
                self.pending.clear()

    def _handle_line(self, line):
        if line.startswith(PREFIX):
            payload_str = line[len(PREFIX) :].strip()
            try:
                msg = json.loads(payload_str)
            except json.JSONDecodeError:
                return
            if msg.get("method") == "agent/ready":
                self.ready_payload = msg.get("params", {})
                self.ready.set()
                print(
                    f"[gateway] AgentEditor ready (plugins={self.ready_payload.get('enabled_plugins')}, "
                    f"map={self.ready_payload.get('map')})",
                    flush=True,
                )
                return
            msg_id = msg.get("id")
            if msg_id is not None:
                with self.lock:
                    entry = self.pending.pop(msg_id, None)
                if entry is not None:
                    if "error" in msg:
                        entry["error"] = msg["error"]
                    else:
                        entry["result"] = msg.get("result")
                    entry["event"].set()
        elif any(k in line for k in ("LogAgentEditor", "LogPixelStreaming", "Critical error", "Fatal error", "Assertion")):
            print(f"[ue] {line}", flush=True)

    def is_alive(self):
        return self.proc is not None and self.proc.poll() is None and not self.exited

    def call_rpc(self, method, params=None, timeout=60.0):
        if not self.ready.is_set():
            if not self.ready.wait(timeout=min(timeout, self.boot_timeout)):
                raise RuntimeError("AgentEditor is still starting up")
        if not self.is_alive():
            raise RuntimeError("AgentEditor process is not running")

        ev = threading.Event()
        entry = {"event": ev, "result": None, "error": None}
        with self.lock:
            self.req_id += 1
            rid = self.req_id
            self.pending[rid] = entry
            req = {"jsonrpc": "2.0", "id": rid, "method": method, "params": params or {}}
            raw = (json.dumps(req) + "\n").encode("utf-8")
            self.proc.stdin.write(raw)
            self.proc.stdin.flush()

        if not ev.wait(timeout=timeout):
            with self.lock:
                self.pending.pop(rid, None)
            raise TimeoutError(f"RPC '{method}' timed out after {timeout}s")

        if entry["error"] is not None:
            raise RuntimeError(str(entry["error"]))
        return entry["result"]

    def capture_png_bytes(self, settle_frames=0, buffer_name=None):
        with self.frame_lock:
            params = {"path": self.frame_path, "settle_frames": settle_frames}
            if buffer_name:
                params["buffer"] = buffer_name
            meta = self.call_rpc("capture", params, timeout=30.0)
            with open(meta["path"], "rb") as f:
                return f.read(), meta

    def stop(self):
        if self.proc is None or self.proc.poll() is not None:
            return
        try:
            if self.ready.is_set():
                self.call_rpc("quit", {}, timeout=5.0)
            self.proc.wait(timeout=10.0)
        except Exception:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5.0)
            except Exception:
                self.proc.kill()
                self.proc.wait()


def make_handler(editor_proc, web_dir, auth_token, signalling_url):
    index_path = os.path.join(web_dir, "index.html")

    class GatewayHandler(BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            # Keep gateway logs concise; skip noisy frame poll logs.
            if self.path.startswith("/api/frame.png") or self.path.startswith("/healthz"):
                return
            sys.stderr.write(f"[http] {self.address_string()} - {fmt % args}\n")

        def _send_json(self, status_code, obj):
            body = json.dumps(obj).encode("utf-8")
            self.send_response(status_code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def _check_auth(self):
            if not auth_token:
                return True
            header = self.headers.get("Authorization", "")
            if header == f"Bearer {auth_token}":
                return True
            parsed = urlparse(self.path)
            qs = parse_qs(parsed.query)
            if qs.get("token", [""])[0] == auth_token:
                return True
            self._send_json(HTTPStatus.UNAUTHORIZED, {"error": "Unauthorized (provide Authorization: Bearer <token>)"})
            return False

        def do_GET(self):
            parsed = urlparse(self.path)
            path = parsed.path

            if path == "/healthz":
                if editor_proc.is_alive():
                    self._send_json(HTTPStatus.OK, {"ok": True, "ready": editor_proc.ready.is_set()})
                else:
                    self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"ok": False, "error": editor_proc.last_error or "process exited"})
                return

            if path == "/readyz":
                if editor_proc.is_alive() and editor_proc.ready.is_set():
                    self._send_json(HTTPStatus.OK, {"ready": True})
                else:
                    self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"ready": False})
                return

            if path in ("/", "/index.html"):
                if not os.path.exists(index_path):
                    self._send_json(HTTPStatus.NOT_FOUND, {"error": "index.html not found"})
                    return
                with open(index_path, "rb") as f:
                    data = f.read()
                self.send_response(HTTPStatus.OK)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(data)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(data)
                return

            if not self._check_auth():
                return

            if path == "/api/status":
                try:
                    st = editor_proc.call_rpc("status", {}, timeout=15.0)
                    st["signalling_url"] = signalling_url or ""
                    st["auth_required"] = bool(auth_token)
                    self._send_json(HTTPStatus.OK, st)
                except Exception as exc:
                    self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
                return

            if path == "/api/frame.png":
                qs = parse_qs(parsed.query)
                settle = int(qs.get("settle", ["0"])[0])
                buf = qs.get("buffer", [""])[0] or None
                try:
                    png_bytes, meta = editor_proc.capture_png_bytes(settle_frames=settle, buffer_name=buf)
                    self.send_response(HTTPStatus.OK)
                    self.send_header("Content-Type", "image/png")
                    self.send_header("Content-Length", str(len(png_bytes)))
                    self.send_header("Cache-Control", "no-store")
                    self.send_header("X-Frame-Mode", str(meta.get("mode", "")))
                    self.send_header("X-Frame-Size", f"{meta.get('width', 0)}x{meta.get('height', 0)}")
                    self.end_headers()
                    self.wfile.write(png_bytes)
                except Exception as exc:
                    self._send_json(HTTPStatus.INTERNAL_SERVER_ERROR, {"error": str(exc)})
                return

            self._send_json(HTTPStatus.NOT_FOUND, {"error": f"Unknown path: {path}"})

        def do_POST(self):
            parsed = urlparse(self.path)
            if not self._check_auth():
                return

            if parsed.path != "/api/rpc":
                self._send_json(HTTPStatus.NOT_FOUND, {"error": f"Unknown path: {parsed.path}"})
                return

            content_len = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(content_len) if content_len > 0 else b"{}"
            try:
                req = json.loads(raw.decode("utf-8"))
            except json.JSONDecodeError as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"Invalid JSON: {exc}"})
                return

            method = req.get("method", "")
            params = req.get("params") or {}
            timeout = float(req.get("timeout", 60.0))
            if not method:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Missing 'method'"})
                return

            try:
                result = editor_proc.call_rpc(method, params, timeout=timeout)
                self._send_json(HTTPStatus.OK, {"ok": True, "result": result})
            except Exception as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": str(exc)})

    return GatewayHandler


def main():
    parser = argparse.ArgumentParser(description="UE 5.9 AgentEditor HTTP Gateway & Thin-Client Server")
    parser.add_argument("--binary", default=os.environ.get("AGENT_EDITOR_BIN", ""), help="Path to AgentEditor or UnrealEditor binary")
    parser.add_argument("--project", default=os.environ.get("AGENT_EDITOR_PROJECT", ""), help="Path to .uproject file (optional)")
    parser.add_argument("--host", default=os.environ.get("AGENT_EDITOR_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("AGENT_EDITOR_PORT", "8090")))
    parser.add_argument("--res-x", type=int, default=int(os.environ.get("AGENT_EDITOR_RES_X", "960")))
    parser.add_argument("--res-y", type=int, default=int(os.environ.get("AGENT_EDITOR_RES_Y", "540")))
    parser.add_argument("--preset", default=os.environ.get("AGENT_EDITOR_PRESET", ""))
    parser.add_argument("--plugins", default=os.environ.get("AGENT_EDITOR_PLUGINS", ""))
    parser.add_argument("--low-mem", action="store_true", default=os.environ.get("AGENT_EDITOR_LOW_MEM", "0") in ("1", "true", "yes"))
    parser.add_argument("--texture-pool-mb", type=int, default=int(os.environ.get("AGENT_EDITOR_TEXTURE_POOL_MB", "0")))
    parser.add_argument("--mcp-port", type=int, default=int(os.environ.get("AGENT_EDITOR_MCP_PORT", "0")))
    parser.add_argument("--signalling-url", default=os.environ.get("PIXEL_STREAMING_URL", ""), help="Optional PixelStreaming2 signalling ws:// URL")
    parser.add_argument("--token", default=os.environ.get("AGENT_EDITOR_TOKEN", ""), help="Bearer token for API auth")
    parser.add_argument("--allow-unauthenticated", action="store_true", default=os.environ.get("AGENT_EDITOR_ALLOW_UNAUTH", "0") in ("1", "true", "yes"))
    parser.add_argument("--ddc-path", default=os.environ.get("AGENT_EDITOR_DDC_PATH", ""), help="Optional shared local DDC path")
    parser.add_argument("--log", default=os.environ.get("AGENT_EDITOR_LOG", ""), help="Optional -ABSLog path")
    parser.add_argument("--extra-args", default=os.environ.get("AGENT_EDITOR_EXTRA_ARGS", ""))
    args = parser.parse_args()

    if not args.binary:
        print("ERROR: --binary (or AGENT_EDITOR_BIN) is required", file=sys.stderr)
        sys.exit(2)

    if args.host not in ("127.0.0.1", "localhost", "::1") and not args.token and not args.allow_unauthenticated:
        print(
            "ERROR: Refusing to bind non-loopback host without --token / AGENT_EDITOR_TOKEN "
            "(pass --allow-unauthenticated only on trusted private networks).",
            file=sys.stderr,
        )
        sys.exit(2)

    cmd = [args.binary]
    if args.project:
        cmd.append(args.project)
    cmd.extend([
        "-AgentEditor",
        "-RenderOffScreen",
        "-NoSound",
        "-AgentEditorCLI",
        f"-AgentEditorResponsePrefix={PREFIX}",
        f"-ResX={args.res_x}",
        f"-ResY={args.res_y}",
    ])
    if args.preset:
        cmd.append(f"-AgentEditorPreset={args.preset}")
    if args.plugins:
        cmd.append(f"-AgentEditorPlugins={args.plugins}")
    if args.low_mem:
        cmd.append("-AgentEditorLowMem")
    if args.texture_pool_mb > 0:
        cmd.append(f"-AgentEditorTexturePoolMB={args.texture_pool_mb}")
    if args.mcp_port > 0:
        cmd.append(f"-ModelContextProtocolPort={args.mcp_port}")
    if args.signalling_url:
        cmd.append("-AgentEditorPixelStreaming")
        cmd.append(f"-PixelStreamingURL={args.signalling_url}")
    if args.ddc_path:
        cmd.append(f"-LocalDataCachePath={args.ddc_path}")
    if args.log:
        cmd.append(f"-ABSLog={args.log}")
    if args.extra_args:
        cmd.extend(shlex.split(args.extra_args))

    editor_proc = AgentEditorProcess(cmd)
    editor_proc.start()

    web_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "web")
    server = ThreadingHTTPServer((args.host, args.port), make_handler(editor_proc, web_dir, args.token, args.signalling_url))

    def shutdown_handler(signum, _frame):
        print(f"[gateway] Received signal {signum}; shutting down...", flush=True)
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGINT, shutdown_handler)
    signal.signal(signal.SIGTERM, shutdown_handler)

    print(f"[gateway] Thin-client web viewer listening on http://{args.host}:{args.port}/", flush=True)
    try:
        server.serve_forever()
    finally:
        server.server_close()
        editor_proc.stop()


if __name__ == "__main__":
    main()
