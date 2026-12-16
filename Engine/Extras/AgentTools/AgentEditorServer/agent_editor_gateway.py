#!/usr/bin/env python3
"""
Authenticated HTTP Gateway + Thin-Client Server for Unreal Engine 5.9 AgentEditor.

Wraps an `-AgentEditor -RenderOffScreen -AgentEditorCLI` process (either the dedicated
`AgentEditor` binary or `UnrealEditor -AgentEditor`), exposes health/readiness probes,
proxies allowlisted JSON-RPC 2.0 calls over POST /api/rpc, provides rate-limited cached
PNG backbuffer frames over GET /api/frame.png, and serves the thin-client WebRTC + PNG
fallback browser UI at GET /.

Zero third-party Python dependencies (standard library only).
"""

import argparse
import glob
import hmac
import json
import math
import os
import secrets
import shlex
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

PREFIX = "AGENT_RPC:"
MAX_HTTP_BODY_BYTES = 1 * 1024 * 1024  # 1 MiB
MAX_STDOUT_LINE_BYTES = 2 * 1024 * 1024  # 2 MiB
MAX_CONCURRENT_REQUESTS = 32
DEFAULT_FRAME_CACHE_TTL_SEC = 0.12

# Default HTTP-exposed RPC methods (safe interactive inspection, viewport, and PIE play).
# Administrative methods (exec, quit, load_map, save_map) require --allow-unsafe-rpc.
SAFE_RPC_METHODS = frozenset(
    {
        "ping",
        "status",
        "list_plugins",
        "get_camera",
        "set_camera",
        "set_view_mode",
        "set_realtime",
        "list_actors",
        "spawn_actor",
        "set_actor_transform",
        "destroy_actor",
        "get_actor_properties",
        "set_actor_property",
        "start_pie",
        "stop_pie",
        "send_key",
        "send_mouse",
        "send_axis",
        "trim_memory",
        "wait_frames",
        "capture",
    }
)

UNSAFE_RPC_METHODS = frozenset({"exec", "quit", "load_map", "save_map"})


def redact_url_credentials(url):
    if not url:
        return ""
    try:
        parsed = urlparse(url)
        if parsed.username or parsed.password:
            host = parsed.hostname or ""
            port = f":{parsed.port}" if parsed.port else ""
            return f"{parsed.scheme}://***@{host}{port}{parsed.path}"
        if parsed.query:
            return f"{parsed.scheme}://{parsed.netloc}{parsed.path}?<redacted>"
    except Exception:
        return "<redacted>"
    return url


def redact_cmd_for_log(cmd):
    redacted = []
    for arg in cmd:
        lower = arg.lower()
        if any(k in lower for k in ("token=", "password=", "secret=", "pixelstreamingurl=", "pixelstreamingconnectionurl=")):
            key, _, val = arg.partition("=")
            redacted.append(f"{key}={redact_url_credentials(val) if '://' in val else '<redacted>'}")
        else:
            redacted.append(arg)
    return " ".join(redacted)


class AgentEditorProcess:
    def __init__(self, cmd, frame_dir, boot_timeout=180.0, on_exit=None):
        self.cmd = cmd
        self.boot_timeout = boot_timeout
        self.on_exit = on_exit
        self.proc = None
        self.ready = threading.Event()
        self.ready_payload = None
        self.pending_lock = threading.Lock()
        self.write_lock = threading.Lock()
        self.pending = {}
        self.req_id = 0
        self.reader_thread = None
        self.frame_dir = frame_dir
        self.frame_path = os.path.join(self.frame_dir, "live_frame.png")
        self.frame_lock = threading.Lock()
        self._cached_frame_bytes = None
        self._cached_frame_meta = None
        self._cached_frame_time = 0.0
        self.last_error = None
        self.exited = False
        self._stopping = False

    def start(self):
        print(f"[gateway] Launching: {redact_cmd_for_log(self.cmd)}", flush=True)
        popen_kwargs = {
            "stdin": subprocess.PIPE,
            "stdout": subprocess.PIPE,
            "stderr": subprocess.STDOUT,
            "bufsize": 0,
        }
        if os.name != "nt":
            popen_kwargs["start_new_session"] = True
        self.proc = subprocess.Popen(self.cmd, **popen_kwargs)
        self.reader_thread = threading.Thread(target=self._read_loop, daemon=True)
        self.reader_thread.start()

    def _read_loop(self):
        buf = bytearray()
        discarding_oversized = False
        stdout = self.proc.stdout
        try:
            while True:
                # Cross-platform blocking read (works on macOS, Linux, AND Windows).
                chunk = stdout.read(8192)
                if not chunk:
                    break
                offset = 0
                n = len(chunk)
                while offset < n:
                    nl = chunk.find(b"\n", offset)
                    end = nl if nl != -1 else n
                    seg_len = end - offset
                    if not discarding_oversized:
                        if len(buf) + seg_len > MAX_STDOUT_LINE_BYTES:
                            buf.clear()
                            discarding_oversized = True
                            print("[gateway] Discarding oversized stdout line from UE", file=sys.stderr, flush=True)
                        else:
                            buf.extend(chunk[offset:end])
                    if nl != -1:
                        if discarding_oversized:
                            discarding_oversized = False
                        else:
                            line = buf.decode("utf-8", errors="replace").rstrip("\r")
                            buf.clear()
                            try:
                                self._handle_line(line)
                            except Exception as line_exc:
                                print(f"[gateway] Error handling UE output line: {line_exc}", file=sys.stderr, flush=True)
                        offset = nl + 1
                    else:
                        break
        except Exception as exc:
            self.last_error = str(exc)
        finally:
            self.exited = True
            self.ready.set()  # Unblock any boot waiters immediately on crash/exit
            with self.pending_lock:
                for entry in self.pending.values():
                    entry["error"] = self.last_error or "AgentEditor process exited"
                    entry["event"].set()
                self.pending.clear()
            if self.on_exit and not self._stopping:
                try:
                    self.on_exit()
                except Exception:
                    pass

    def _handle_line(self, line):
        if line.startswith(PREFIX):
            payload_str = line[len(PREFIX) :].strip()
            try:
                msg = json.loads(payload_str)
            except json.JSONDecodeError:
                return
            if not isinstance(msg, dict):
                return
            if msg.get("method") == "agent/ready":
                params = msg.get("params")
                self.ready_payload = params if isinstance(params, dict) else {}
                self.ready.set()
                print(
                    f"[gateway] AgentEditor ready (plugins={self.ready_payload.get('enabled_plugins')}, "
                    f"map={self.ready_payload.get('map')})",
                    flush=True,
                )
                return
            msg_id = msg.get("id")
            if msg_id is not None:
                with self.pending_lock:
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

    def is_ready(self):
        return self.is_alive() and self.ready.is_set() and self.ready_payload is not None

    def call_rpc(self, method, params=None, timeout=60.0):
        timeout = max(0.5, min(float(timeout), 120.0))
        deadline = time.time() + timeout
        if not self.ready.is_set():
            wait_time = max(0.1, min(timeout, self.boot_timeout))
            if not self.ready.wait(timeout=wait_time):
                raise RuntimeError("AgentEditor is still starting up")
        if not self.is_alive() or self.ready_payload is None:
            raise RuntimeError(self.last_error or "AgentEditor process is not running")

        ev = threading.Event()
        entry = {"event": ev, "result": None, "error": None}
        with self.pending_lock:
            if len(self.pending) >= 128:
                raise RuntimeError("Too many concurrent RPC requests in flight")
            self.req_id += 1
            rid = self.req_id
            self.pending[rid] = entry

        req = {
            "jsonrpc": "2.0",
            "id": rid,
            "method": method,
            "params": params if isinstance(params, dict) else {},
            "deadline_unix": deadline,
        }
        raw = (json.dumps(req) + "\n").encode("utf-8")

        # Hold write_lock separately from pending_lock so blocked writes never starve response dispatch.
        try:
            with self.write_lock:
                if self.proc is None or self.proc.stdin is None or self.proc.stdin.closed:
                    raise RuntimeError("AgentEditor stdin is closed")
                self.proc.stdin.write(raw)
                self.proc.stdin.flush()
        except Exception:
            with self.pending_lock:
                self.pending.pop(rid, None)
            raise

        remaining = max(0.1, deadline - time.time())
        if not ev.wait(timeout=remaining):
            with self.pending_lock:
                self.pending.pop(rid, None)
            raise TimeoutError(f"RPC '{method}' timed out after {timeout:.1f}s")

        if entry["error"] is not None:
            raise RuntimeError(str(entry["error"]))
        return entry["result"]

    def capture_png_bytes(self, settle_frames=0, buffer_name=None):
        settle_frames = max(0, min(int(settle_frames), 120))
        use_cache = (settle_frames == 0 and not buffer_name)
        with self.frame_lock:
            now = time.monotonic()
            if (
                use_cache
                and self._cached_frame_bytes is not None
                and (now - self._cached_frame_time) < DEFAULT_FRAME_CACHE_TTL_SEC
            ):
                return self._cached_frame_bytes, self._cached_frame_meta

            # Always use server-owned frame path inside frame_dir (never trust client or response paths).
            params = {"path": self.frame_path, "settle_frames": settle_frames}
            if buffer_name:
                params["buffer"] = buffer_name
            meta = self.call_rpc("capture", params, timeout=30.0)
            with open(self.frame_path, "rb") as f:
                data = f.read()
            if use_cache:
                self._cached_frame_bytes = data
                self._cached_frame_meta = meta
                self._cached_frame_time = time.monotonic()
            return data, meta

    def stop(self):
        self._stopping = True
        try:
            if self.proc is not None and self.proc.poll() is None:
                if self.is_ready():
                    try:
                        self.call_rpc("quit", {}, timeout=5.0)
                    except Exception:
                        pass
                # Close stdin so -AgentEditorQuitOnEof can exit cleanly even if quit RPC wasn't processed.
                try:
                    if self.proc.stdin and not self.proc.stdin.closed:
                        self.proc.stdin.close()
                except Exception:
                    pass

                wait_secs = 8.0 if self.ready_payload is not None else 2.0
                try:
                    self.proc.wait(timeout=wait_secs)
                except subprocess.TimeoutExpired:
                    self._terminate_process_group(force=False)
                    try:
                        self.proc.wait(timeout=5.0)
                    except subprocess.TimeoutExpired:
                        self._terminate_process_group(force=True)
                        try:
                            self.proc.wait(timeout=3.0)
                        except Exception:
                            pass
        finally:
            if self.frame_dir and os.path.isdir(self.frame_dir):
                shutil.rmtree(self.frame_dir, ignore_errors=True)

    def _terminate_process_group(self, force=False):
        if self.proc is None:
            return
        try:
            if os.name != "nt":
                pgid = os.getpgid(self.proc.pid)
                os.killpg(pgid, signal.SIGKILL if force else signal.SIGTERM)
            else:
                if force:
                    self.proc.kill()
                else:
                    self.proc.terminate()
        except Exception:
            pass


class BoundedThreadingHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True
    daemon_threads = True

    def __init__(self, server_address, RequestHandlerClass, max_concurrent=MAX_CONCURRENT_REQUESTS):
        if ":" in server_address[0]:
            self.address_family = socket.AF_INET6
        self._conn_sem = threading.BoundedSemaphore(max_concurrent)
        super().__init__(server_address, RequestHandlerClass)

    def process_request(self, request, client_address):
        if not self._conn_sem.acquire(blocking=False):
            try:
                request.sendall(
                    b"HTTP/1.1 503 Service Unavailable\r\n"
                    b"Content-Type: application/json\r\n"
                    b"Content-Length: 35\r\n"
                    b"Connection: close\r\n\r\n"
                    b'{"error":"Too many active clients"}'
                )
            except Exception:
                pass
            self.shutdown_request(request)
            return
        super().process_request(request, client_address)

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self._conn_sem.release()


def make_handler(
    editor_proc,
    web_dir,
    auth_token,
    player_signalling_url,
    allowed_hosts,
    allow_unsafe_rpc,
):
    index_path = os.path.join(web_dir, "index.html")
    allowed_methods = SAFE_RPC_METHODS | (UNSAFE_RPC_METHODS if allow_unsafe_rpc else frozenset())

    class GatewayHandler(BaseHTTPRequestHandler):
        timeout = 30.0

        def log_message(self, fmt, *args):
            # Keep gateway logs concise; redact query strings so sensitive params can never be logged.
            clean_path = urlparse(self.path).path
            if clean_path in ("/api/frame.png", "/healthz"):
                return
            sys.stderr.write(f"[http] {self.address_string()} - {self.command} {clean_path}\n")

        def _write_security_headers(self):
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("X-Frame-Options", "DENY")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("Cache-Control", "no-store")

        def _send_json(self, status_code, obj):
            body = json.dumps(obj).encode("utf-8")
            self.send_response(status_code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self._write_security_headers()
            self.end_headers()
            self.wfile.write(body)

        def _check_host_and_origin(self, require_json_ct=False):
            host = (self.headers.get("Host") or "").strip().lower()
            if allowed_hosts and host not in allowed_hosts:
                self._send_json(HTTPStatus.FORBIDDEN, {"error": "Disallowed Host header"})
                return False

            origin = (self.headers.get("Origin") or "").strip()
            if origin:
                parsed_origin = urlparse(origin)
                origin_host = (parsed_origin.netloc or "").lower()
                if parsed_origin.scheme not in ("http", "https") or origin_host != host:
                    self._send_json(HTTPStatus.FORBIDDEN, {"error": "Cross-origin request rejected"})
                    return False

            if require_json_ct:
                ct = (self.headers.get("Content-Type") or "").split(";")[0].strip().lower()
                if ct != "application/json":
                    self._send_json(
                        HTTPStatus.UNSUPPORTED_MEDIA_TYPE,
                        {"error": "Content-Type must be application/json"},
                    )
                    return False
            return True

        def _check_auth(self):
            if not auth_token:
                return True
            header = self.headers.get("Authorization", "")
            expected = f"Bearer {auth_token}"
            if hmac.compare_digest(header, expected):
                return True
            self._send_json(
                HTTPStatus.UNAUTHORIZED,
                {"error": "Unauthorized (provide Authorization: Bearer <token> header)"},
            )
            return False

        def do_GET(self):
            parsed = urlparse(self.path)
            path = parsed.path

            if path == "/healthz":
                if editor_proc.is_alive():
                    self._send_json(HTTPStatus.OK, {"ok": True, "ready": editor_proc.is_ready()})
                else:
                    self._send_json(
                        HTTPStatus.SERVICE_UNAVAILABLE,
                        {"ok": False, "error": editor_proc.last_error or "process exited"},
                    )
                return

            if path == "/readyz":
                if editor_proc.is_ready():
                    self._send_json(HTTPStatus.OK, {"ready": True})
                else:
                    self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"ready": False})
                return

            if not self._check_host_and_origin(require_json_ct=False):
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
                self.send_header(
                    "Content-Security-Policy",
                    "default-src 'self'; img-src 'self' blob: data:; media-src 'self' blob:; "
                    "connect-src 'self' ws: wss:; style-src 'self' 'unsafe-inline'; script-src 'self' 'unsafe-inline'",
                )
                self._write_security_headers()
                self.end_headers()
                self.wfile.write(data)
                return

            if not self._check_auth():
                return

            if path == "/api/status":
                try:
                    st = editor_proc.call_rpc("status", {}, timeout=15.0)
                    st["player_signalling_url"] = player_signalling_url or ""
                    st["signalling_url"] = player_signalling_url or ""
                    st["auth_required"] = bool(auth_token)
                    st["unsafe_rpc_enabled"] = bool(allow_unsafe_rpc)
                    self._send_json(HTTPStatus.OK, st)
                except Exception as exc:
                    self._send_json(HTTPStatus.SERVICE_UNAVAILABLE, {"error": str(exc)})
                return

            if path == "/api/frame.png":
                qs = parse_qs(parsed.query)
                try:
                    settle = int(qs.get("settle", ["0"])[0])
                except (ValueError, IndexError):
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Invalid integer 'settle'"})
                    return
                if settle < 0 or settle > 120:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": "'settle' must be between 0 and 120"})
                    return
                buf = (qs.get("buffer", [""])[0] or "").strip() or None
                if buf and len(buf) >= 256:
                    self._send_json(HTTPStatus.BAD_REQUEST, {"error": "'buffer' name too long"})
                    return
                try:
                    png_bytes, meta = editor_proc.capture_png_bytes(settle_frames=settle, buffer_name=buf)
                    self.send_response(HTTPStatus.OK)
                    self.send_header("Content-Type", "image/png")
                    self.send_header("Content-Length", str(len(png_bytes)))
                    self._write_security_headers()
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
            if not self._check_host_and_origin(require_json_ct=True):
                return
            if not self._check_auth():
                return

            if parsed.path != "/api/rpc":
                self._send_json(HTTPStatus.NOT_FOUND, {"error": f"Unknown path: {parsed.path}"})
                return

            try:
                content_len = int(self.headers.get("Content-Length", "0"))
            except ValueError:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Invalid Content-Length"})
                return
            if content_len < 0 or content_len > MAX_HTTP_BODY_BYTES:
                self._send_json(
                    HTTPStatus.REQUEST_ENTITY_TOO_LARGE,
                    {"error": f"Request body exceeds {MAX_HTTP_BODY_BYTES} bytes"},
                )
                return

            raw = self.rfile.read(content_len) if content_len > 0 else b"{}"
            try:
                req = json.loads(raw.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError) as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": f"Invalid UTF-8 JSON: {exc}"})
                return

            if not isinstance(req, dict):
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "JSON body must be an object"})
                return

            method = req.get("method")
            if not isinstance(method, str) or not method:
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Missing string 'method'"})
                return

            if method not in allowed_methods:
                hint = (
                    " (restart gateway with --allow-unsafe-rpc to enable admin RPCs)"
                    if method in UNSAFE_RPC_METHODS
                    else ""
                )
                self._send_json(HTTPStatus.FORBIDDEN, {"ok": False, "error": f"Method '{method}' is not allowed{hint}"})
                return

            params = req.get("params", {})
            if params is None:
                params = {}
            if not isinstance(params, dict):
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "'params' must be a JSON object"})
                return

            # Never allow HTTP callers to choose an arbitrary filesystem path for capture.
            if method == "capture":
                params = dict(params)
                params["path"] = os.path.join(editor_proc.frame_dir, f"rpc_capture_{int(time.time() * 1000)}.png")

            try:
                timeout = float(req.get("timeout", 60.0))
                if not math.isfinite(timeout) or timeout <= 0.0:
                    raise ValueError("non-finite or non-positive")
            except (TypeError, ValueError):
                self._send_json(HTTPStatus.BAD_REQUEST, {"error": "Invalid 'timeout'"})
                return
            timeout = max(0.5, min(timeout, 120.0))

            try:
                result = editor_proc.call_rpc(method, params, timeout=timeout)
                if method == "capture" and isinstance(result, dict):
                    # Redact internal server temp path from HTTP RPC response.
                    result = dict(result)
                    result["path"] = "/api/frame.png"
                self._send_json(HTTPStatus.OK, {"ok": True, "result": result})
            except TimeoutError as exc:
                self._send_json(HTTPStatus.GATEWAY_TIMEOUT, {"ok": False, "error": str(exc)})
            except Exception as exc:
                self._send_json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": str(exc)})

    return GatewayHandler


def discover_project_path(explicit_project):
    if explicit_project:
        return explicit_project
    if os.path.isdir("/project"):
        matches = sorted(glob.glob("/project/*.uproject"))
        if len(matches) == 1:
            print(f"[gateway] Auto-discovered project: {matches[0]}", flush=True)
            return matches[0]
        elif len(matches) > 1:
            print(
                f"ERROR: Multiple .uproject files found in /project ({matches}); set AGENT_EDITOR_PROJECT explicitly.",
                file=sys.stderr,
            )
            sys.exit(2)
    return ""


def build_allowed_hosts(bind_host, port, extra_hosts_csv):
    hosts = set()
    if bind_host in ("0.0.0.0", "::"):
        # Wildcard container bind: allow any Host header unless AGENT_EDITOR_ALLOWED_HOSTS restricts it.
        if not extra_hosts_csv:
            return set()
    else:
        fmt_host = f"[{bind_host}]" if ":" in bind_host else bind_host
        hosts.add(f"{fmt_host}:{port}".lower())
        hosts.add(fmt_host.lower())
        if bind_host in ("127.0.0.1", "localhost", "::1"):
            for lb in ("127.0.0.1", "localhost", "[::1]"):
                hosts.add(f"{lb}:{port}")
                hosts.add(lb)
    if extra_hosts_csv:
        for h in extra_hosts_csv.split(","):
            h = h.strip().lower()
            if h:
                hosts.add(h)
    return hosts


def main():
    parser = argparse.ArgumentParser(description="UE 5.9 AgentEditor HTTP Gateway & Thin-Client Server")
    parser.add_argument("--binary", default=os.environ.get("AGENT_EDITOR_BIN", ""), help="Path to AgentEditor or UnrealEditor binary")
    parser.add_argument("--project", default=os.environ.get("AGENT_EDITOR_PROJECT", ""), help="Path to .uproject file (optional; auto-discovers single /project/*.uproject)")
    parser.add_argument("--host", default=os.environ.get("AGENT_EDITOR_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("AGENT_EDITOR_PORT", "8090")))
    parser.add_argument("--res-x", type=int, default=int(os.environ.get("AGENT_EDITOR_RES_X", "960")))
    parser.add_argument("--res-y", type=int, default=int(os.environ.get("AGENT_EDITOR_RES_Y", "540")))
    parser.add_argument("--preset", default=os.environ.get("AGENT_EDITOR_PRESET", ""))
    parser.add_argument("--plugins", default=os.environ.get("AGENT_EDITOR_PLUGINS", ""))
    parser.add_argument("--low-mem", action="store_true", default=os.environ.get("AGENT_EDITOR_LOW_MEM", "0") in ("1", "true", "yes"))
    parser.add_argument("--low-quality", action="store_true", default=os.environ.get("AGENT_EDITOR_LOW_QUALITY", "0") in ("1", "true", "yes"))
    parser.add_argument("--texture-pool-mb", type=int, default=int(os.environ.get("AGENT_EDITOR_TEXTURE_POOL_MB", "0")))
    parser.add_argument("--mcp-port", type=int, default=int(os.environ.get("AGENT_EDITOR_MCP_PORT", "0")))
    parser.add_argument("--signalling-url", default=os.environ.get("PIXEL_STREAMING_URL", ""), help="PixelStreaming2 streamer signalling ws:// URL for UE")
    parser.add_argument("--player-signalling-url", default=os.environ.get("PIXEL_STREAMING_PLAYER_URL", ""), help="Browser-facing WebRTC signalling ws:// URL (optional)")
    parser.add_argument("--token", default=os.environ.get("AGENT_EDITOR_TOKEN", ""), help="Bearer token for API auth (auto-generated if omitted)")
    parser.add_argument("--allow-unauthenticated", action="store_true", default=os.environ.get("AGENT_EDITOR_ALLOW_UNAUTH", "0") in ("1", "true", "yes"))
    parser.add_argument("--allow-unsafe-rpc", action="store_true", default=os.environ.get("AGENT_EDITOR_ALLOW_UNSAFE_RPC", "0") in ("1", "true", "yes"), help="Allow admin RPCs (exec, quit, load_map, save_map) over HTTP")
    parser.add_argument("--allowed-hosts", default=os.environ.get("AGENT_EDITOR_ALLOWED_HOSTS", ""), help="Comma-separated allowed Host header values")
    parser.add_argument("--ddc-path", default=os.environ.get("AGENT_EDITOR_DDC_PATH", ""), help="Optional local DDC path")
    parser.add_argument("--zen-host", default=os.environ.get("AGENT_EDITOR_ZEN_HOST", ""), help="Optional shared Zen DDC server host:port")
    parser.add_argument("--log", default=os.environ.get("AGENT_EDITOR_LOG", ""), help="Optional -ABSLog path")
    parser.add_argument("--extra-args", default=os.environ.get("AGENT_EDITOR_EXTRA_ARGS", ""))
    args = parser.parse_args()

    if not args.binary:
        print("ERROR: --binary (or AGENT_EDITOR_BIN) is required", file=sys.stderr)
        sys.exit(2)

    is_loopback = args.host in ("127.0.0.1", "localhost", "::1")
    token = args.token
    if not token:
        if args.allow_unauthenticated:
            if not is_loopback:
                print(
                    "ERROR: Refusing --allow-unauthenticated on non-loopback host; provide AGENT_EDITOR_TOKEN / --token.",
                    file=sys.stderr,
                )
                sys.exit(2)
            print("[gateway] WARNING: Running unauthenticated on loopback (--allow-unauthenticated).", file=sys.stderr, flush=True)
        else:
            token = secrets.token_urlsafe(32)
            print(f"[gateway] Auto-generated session Bearer token: {token}", flush=True)

    project_path = discover_project_path(args.project)
    frame_dir = tempfile.mkdtemp(prefix="agent_editor_frames_")

    cmd = [args.binary]
    if project_path:
        cmd.append(project_path)
    cmd.extend(
        [
            "-AgentEditor",
            "-RenderOffScreen",
            "-NoSound",
            "-AgentEditorCLI",
            "-AgentEditorQuitOnEof",
            f"-AgentEditorResponsePrefix={PREFIX}",
            f"-AgentEditorConfineCaptureDir={frame_dir}",
            f"-ResX={args.res_x}",
            f"-ResY={args.res_y}",
        ]
    )
    if not args.allow_unsafe_rpc:
        cmd.append("-AgentEditorDisableExec")
    if args.preset:
        cmd.append(f"-AgentEditorPreset={args.preset}")
    if args.plugins:
        cmd.append(f"-AgentEditorPlugins={args.plugins}")
    if args.low_mem:
        cmd.append("-AgentEditorLowMem")
    if args.low_quality:
        cmd.append("-AgentEditorLowQuality")
    if args.texture_pool_mb > 0:
        cmd.append(f"-AgentEditorTexturePoolMB={args.texture_pool_mb}")
    if args.mcp_port > 0:
        cmd.append(f"-ModelContextProtocolPort={args.mcp_port}")
    if args.signalling_url:
        cmd.append("-AgentEditorPixelStreaming")
        cmd.append(f"-PixelStreamingURL={args.signalling_url}")
    if args.ddc_path:
        cmd.append(f"-LocalDataCachePath={args.ddc_path}")
    if args.zen_host:
        cmd.append(f"-ZenStoreHost={args.zen_host}")
    if args.log:
        cmd.append(f"-ABSLog={args.log}")
    if args.extra_args:
        cmd.extend(shlex.split(args.extra_args))

    # Bind HTTP socket BEFORE launching UE so port conflicts never leak an orphaned UE process.
    web_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "web")
    allowed_hosts = build_allowed_hosts(args.host, args.port, args.allowed_hosts)

    server_ref = {"server": None}

    def on_editor_exit():
        print("[gateway] AgentEditor exited; shutting down HTTP gateway...", flush=True)
        srv = server_ref.get("server")
        if srv is not None:
            threading.Thread(target=srv.shutdown, daemon=True).start()

    editor_proc = AgentEditorProcess(cmd, frame_dir=frame_dir, on_exit=on_editor_exit)

    try:
        handler_cls = make_handler(
            editor_proc=editor_proc,
            web_dir=web_dir,
            auth_token=token,
            player_signalling_url=args.player_signalling_url,
            allowed_hosts=allowed_hosts,
            allow_unsafe_rpc=args.allow_unsafe_rpc,
        )
        server = BoundedThreadingHTTPServer((args.host, args.port), handler_cls)
        server_ref["server"] = server
    except Exception:
        shutil.rmtree(frame_dir, ignore_errors=True)
        raise

    def shutdown_handler(signum, _frame):
        print(f"[gateway] Received signal {signum}; shutting down...", flush=True)
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGINT, shutdown_handler)
    signal.signal(signal.SIGTERM, shutdown_handler)
    if hasattr(signal, "SIGHUP"):
        signal.signal(signal.SIGHUP, shutdown_handler)

    try:
        editor_proc.start()
        host_disp = f"[{args.host}]" if ":" in args.host else args.host
        print(f"[gateway] Thin-client web viewer listening on http://{host_disp}:{args.port}/", flush=True)
        server.serve_forever()
    finally:
        server.server_close()
        editor_proc.stop()


if __name__ == "__main__":
    main()
