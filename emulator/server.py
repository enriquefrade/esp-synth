#!/usr/bin/env python3
"""Bridge server for the synth emulator.

Starts synth_emu in realtime mode (serial over stdin/stdout, audio/frame/hw over
extra pipes) and serves HTTP on 127.0.0.1. See emulator/PROTOCOL.md, "Bridge server".

Python standard library only.
"""

import argparse
import base64
import os
import queue
import signal
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit

EMULATOR_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(EMULATOR_DIR)
DEFAULT_BIN = os.path.join(EMULATOR_DIR, "build", "synth_emu")
WEB_INDEX = os.path.join(EMULATOR_DIR, "web", "index.html")
UI_INDEX = os.path.join(REPO_ROOT, "firmware", "ui", "index.html")

FRAME_MAGIC = b"FRAM"
FRAME_BYTES = 15000
AUDIO_BLOCK = 512
AUDIO_MAX_QUEUE = 48000  # 1 s of 16-bit mono at 24000 Hz
SSE_PING_INTERVAL = 15
SUBSCRIBER_QUEUE_MAX = 256


def read_exact(fd, n):
    """Read exactly n bytes from fd. Returns None on EOF."""
    buf = bytearray()
    while len(buf) < n:
        chunk = os.read(fd, n - len(buf))
        if not chunk:
            return None
        buf += chunk
    return bytes(buf)


def write_all(fd, data):
    view = memoryview(data)
    while view:
        written = os.write(fd, view)
        view = view[written:]


class Hub:
    """Fan-out of text items to SSE subscriber queues.

    With keep_latest, the most recent item is sent immediately to new subscribers.
    A subscriber whose queue is full loses new items rather than blocking the reader.
    """

    def __init__(self, keep_latest=False):
        self.lock = threading.Lock()
        self.subs = []
        self.keep_latest = keep_latest
        self.latest = None

    def subscribe(self):
        q = queue.Queue(maxsize=SUBSCRIBER_QUEUE_MAX)
        with self.lock:
            if self.keep_latest and self.latest is not None:
                q.put_nowait(self.latest)
            self.subs.append(q)
        return q

    def unsubscribe(self, q):
        with self.lock:
            if q in self.subs:
                self.subs.remove(q)

    def publish(self, item):
        with self.lock:
            if self.keep_latest:
                self.latest = item
            for q in self.subs:
                try:
                    q.put_nowait(item)
                except queue.Full:
                    pass


class AudioClient:
    """One /audio connection. Holds pending PCM; dropped once it exceeds 1 s."""

    def __init__(self):
        self.cond = threading.Condition()
        self.chunks = []
        self.size = 0
        self.closed = False

    def push(self, data):
        with self.cond:
            if not self.closed:
                if self.size + len(data) > AUDIO_MAX_QUEUE:
                    self.closed = True
                    self.chunks = []
                    self.size = 0
                else:
                    self.chunks.append(data)
                    self.size += len(data)
            self.cond.notify()

    def close(self):
        with self.cond:
            self.closed = True
            self.chunks = []
            self.size = 0
            self.cond.notify()

    def take(self, timeout):
        """Return pending bytes (possibly b""), or None if the client is closed."""
        with self.cond:
            if not self.chunks and not self.closed:
                self.cond.wait(timeout)
            if self.closed:
                return None
            data = b"".join(self.chunks)
            self.chunks = []
            self.size = 0
            return data


class AudioFanout:
    def __init__(self):
        self.lock = threading.Lock()
        self.clients = set()

    def add(self, client):
        with self.lock:
            self.clients.add(client)

    def remove(self, client):
        with self.lock:
            self.clients.discard(client)

    def push(self, block):
        with self.lock:
            clients = list(self.clients)
        for c in clients:
            c.push(block)

    def close_all(self):
        with self.lock:
            clients = list(self.clients)
            self.clients.clear()
        for c in clients:
            c.close()


class Emulator:
    def __init__(self, proc, hw_fd):
        self.proc = proc
        self.hw_fd = hw_fd
        self.exited = threading.Event()
        self.stdin_lock = threading.Lock()
        self.hw_lock = threading.Lock()
        self.serial_hub = Hub()
        self.frame_hub = Hub(keep_latest=True)
        self.audio = AudioFanout()

    def write_serial(self, lines):
        data = "".join(line + "\n" for line in lines).encode("utf-8")
        with self.stdin_lock:
            if self.exited.is_set():
                raise BrokenPipeError("emulator is not running")
            self.proc.stdin.write(data)
            self.proc.stdin.flush()

    def write_hw(self, lines):
        data = "".join(line + "\n" for line in lines).encode("utf-8")
        with self.hw_lock:
            if self.exited.is_set():
                raise BrokenPipeError("emulator is not running")
            write_all(self.hw_fd, data)


def split_body_lines(body):
    return [line.strip() for line in body.decode("utf-8", "replace").splitlines() if line.strip()]


def serial_reader(emu):
    for raw in iter(emu.proc.stdout.readline, b""):
        emu.serial_hub.publish(raw.decode("utf-8", "replace").rstrip("\r\n"))


def frame_reader(emu, fd):
    window = read_exact(fd, len(FRAME_MAGIC))
    while window is not None:
        if window != FRAME_MAGIC:
            # Out of sync: slide the 4-byte window by one byte until the magic appears.
            nxt = read_exact(fd, 1)
            if nxt is None:
                break
            window = window[1:] + nxt
            continue
        body = read_exact(fd, FRAME_BYTES)
        if body is None:
            break
        emu.frame_hub.publish(base64.b64encode(body).decode("ascii"))
        window = read_exact(fd, len(FRAME_MAGIC))


def audio_reader(emu, fd):
    while True:
        block = read_exact(fd, AUDIO_BLOCK)
        if block is None:
            break
        emu.audio.push(block)
    emu.audio.close_all()


def watcher(emu):
    rc = emu.proc.wait()
    emu.exited.set()
    print("synth_emu exited with status %s; /status now reports running: false" % rc,
          file=sys.stderr, flush=True)


class Handler(BaseHTTPRequestHandler):
    server_version = "synth-emu-bridge"

    @property
    def emu(self):
        return self.server.emu

    def do_GET(self):
        path = urlsplit(self.path).path
        try:
            if path == "/":
                self._file(WEB_INDEX)
            elif path in ("/ui", "/ui/"):
                self._file(UI_INDEX)
            elif path == "/serial/events":
                self._sse(self.emu.serial_hub)
            elif path == "/frame/events":
                self._sse(self.emu.frame_hub)
            elif path == "/audio":
                self._audio()
            elif path == "/status":
                running = not self.emu.exited.is_set()
                body = '{"emulator": true, "running": %s, "pid": %d}\n' % (
                    "true" if running else "false", self.emu.proc.pid)
                self._reply(200, "application/json", body.encode("ascii"))
            else:
                self._reply(404, "text/plain; charset=utf-8", b"not found\n")
        except OSError:
            pass  # client went away

    def do_POST(self):
        path = urlsplit(self.path).path
        try:
            length = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(length) if length > 0 else b""
            if path not in ("/serial", "/hw"):
                self._reply(404, "text/plain; charset=utf-8", b"not found\n")
                return
            lines = split_body_lines(body)
            try:
                if path == "/serial":
                    if lines:
                        self.emu.write_serial(lines)
                else:
                    if lines:
                        self.emu.write_hw(lines)
            except OSError as e:
                print("write to emulator failed: %s" % e, file=sys.stderr, flush=True)
                self._reply(503, "text/plain; charset=utf-8", b"emulator is not running\n")
                return
            self._reply(204)
        except OSError:
            pass  # client went away

    def _reply(self, status, ctype=None, body=b""):
        self.send_response(status)
        if ctype:
            self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if body:
            self.wfile.write(body)
            self.wfile.flush()

    def _file(self, path):
        try:
            with open(path, "rb") as f:
                body = f.read()
        except FileNotFoundError:
            self._reply(404, "text/plain; charset=utf-8", b"not found\n")
            return
        self._reply(200, "text/html; charset=utf-8", body)

    def _sse(self, hub):
        q = hub.subscribe()
        try:
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.flush()
            while True:
                try:
                    item = q.get(timeout=SSE_PING_INTERVAL)
                except queue.Empty:
                    payload = b": ping\n\n"
                else:
                    payload = ("data: %s\n\n" % item).encode("utf-8")
                self.wfile.write(payload)
                self.wfile.flush()
        except OSError:
            pass
        finally:
            hub.unsubscribe(q)

    def _audio(self):
        client = AudioClient()
        self.emu.audio.add(client)
        try:
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.flush()
            while True:
                data = client.take(timeout=1.0)
                if data is None:
                    break  # dropped (too far behind) or emulator ended
                if data:
                    self.wfile.write(data)
                    self.wfile.flush()
        except OSError:
            pass
        finally:
            self.emu.audio.remove(client)

    def log_message(self, fmt, *args):
        sys.stderr.write("%s - %s\n" % (self.address_string(), fmt % args))


def stop_child(emu, hw_fd):
    with emu.stdin_lock:
        try:
            emu.proc.stdin.close()
        except OSError:
            pass
    if emu.proc.poll() is None:
        emu.proc.terminate()
        try:
            emu.proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            emu.proc.kill()
            emu.proc.wait()
    try:
        os.close(hw_fd)
    except OSError:
        pass


def _on_sigterm(signum, frame):
    raise SystemExit(0)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Bridge server for the synth emulator.")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--bin", default=DEFAULT_BIN, help="path to synth_emu")
    args = parser.parse_args(argv)

    bin_path = os.path.abspath(args.bin)
    if not (os.path.isfile(bin_path) and os.access(bin_path, os.X_OK)):
        print("error: emulator binary not found or not executable: %s" % bin_path, file=sys.stderr)
        return 1

    try:
        server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    except OSError as e:
        print("error: cannot bind 127.0.0.1:%d: %s" % (args.port, e), file=sys.stderr)
        return 1
    server.daemon_threads = True

    audio_r, audio_w = os.pipe()
    frame_r, frame_w = os.pipe()
    hw_r, hw_w = os.pipe()
    cmd = [bin_path, "--audio-fd", str(audio_w), "--frame-fd", str(frame_w), "--hw-fd", str(hw_r)]
    try:
        proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                pass_fds=(audio_w, frame_w, hw_r))
    except OSError as e:
        print("error: cannot start %s: %s" % (bin_path, e), file=sys.stderr)
        for fd in (audio_r, audio_w, frame_r, frame_w, hw_r, hw_w):
            os.close(fd)
        server.server_close()
        return 1
    # The child has its own copies of these ends now.
    os.close(audio_w)
    os.close(frame_w)
    os.close(hw_r)

    emu = Emulator(proc, hw_w)
    server.emu = emu

    threads = [
        threading.Thread(target=serial_reader, args=(emu,), daemon=True),
        threading.Thread(target=frame_reader, args=(emu, frame_r), daemon=True),
        threading.Thread(target=audio_reader, args=(emu, audio_r), daemon=True),
        threading.Thread(target=watcher, args=(emu,), daemon=True),
    ]
    for t in threads:
        t.start()

    signal.signal(signal.SIGTERM, _on_sigterm)

    print("Emulator running at http://127.0.0.1:%d/" % args.port, flush=True)
    try:
        server.serve_forever()
    except (KeyboardInterrupt, SystemExit):
        pass
    finally:
        server.server_close()
        stop_child(emu, hw_w)
        for fd in (audio_r, frame_r):
            try:
                os.close(fd)
            except OSError:
                pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
