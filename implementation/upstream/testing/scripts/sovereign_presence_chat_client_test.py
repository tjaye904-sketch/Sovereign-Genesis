#!/usr/bin/env python3
"""Contract tests for the Voice Talk -> daemon-owned Presence API client."""
from __future__ import annotations

import json
import os
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import subprocess
import sys
import threading

ROOT = Path(__file__).resolve().parents[2]
CLIENT = ROOT / "scripts" / "sovereign-presence-chat.py"


def test_presence_job_round_trip() -> None:
    observed: dict[str, object] = {"polls": 0}

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args) -> None:
            pass

        def _send(self, status: int, payload: dict) -> None:
            body = json.dumps(payload).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self) -> None:
            observed["path"] = self.path
            observed["origin"] = self.headers.get("Origin")
            observed["content_type"] = self.headers.get("Content-Type")
            observed["body"] = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            self._send(202, {"ok": True, "job_id": "51", "state": "queued"})

        def do_GET(self) -> None:
            observed["polls"] = int(observed["polls"]) + 1
            if observed["polls"] == 1:
                self._send(200, {"ok": True, "job_id": "51", "state": "running"})
            else:
                self._send(200, {
                    "ok": True, "job_id": "51", "state": "completed",
                    "content": "Hello, Owner.\nI am Sovereign.",
                    "memory_written": False, "tools_executed": 0
                })

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    base = f"http://127.0.0.1:{server.server_port}"
    env = dict(os.environ)
    env["SOVEREIGN_PRESENCE_CHAT_URL"] = base
    try:
        result = subprocess.run(
            [sys.executable, str(CLIENT), "--stdin"],
            input="hello sovereign",
            capture_output=True, text=True, timeout=10, env=env, check=False,
        )
        assert result.returncode == 0, result.stderr
        assert result.stdout.strip() == "content=Hello, Owner. I am Sovereign."
        assert result.stderr == ""
        assert observed["path"] == "/api/presence/chat"
        assert observed["origin"] == base
        assert observed["content_type"] == "application/json"
        assert observed["body"] == {"context": "", "prompt": "hello sovereign"}
        assert observed["polls"] == 2
        assert "hello sovereign" not in result.stderr
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def test_rejects_non_loopback_endpoint() -> None:
    env = dict(os.environ)
    env["SOVEREIGN_PRESENCE_CHAT_URL"] = "http://example.com:8769"
    result = subprocess.run(
        [sys.executable, str(CLIENT), "hello"],
        capture_output=True, text=True, timeout=5, env=env, check=False,
    )
    assert result.returncode == 1
    assert "loopback HTTP origin" in result.stderr


def test_rejects_oversized_transcript_before_network() -> None:
    result = subprocess.run(
        [sys.executable, str(CLIENT), "--stdin"],
        input="界" * 500,
        capture_output=True, text=True, timeout=5, check=False,
    )
    assert result.returncode == 2
    assert "exceeds the input limit" in result.stderr


if __name__ == "__main__":
    test_presence_job_round_trip()
    test_rejects_non_loopback_endpoint()
    test_rejects_oversized_transcript_before_network()
    print("PRESENCE_VOICE_CHAT_CLIENT_OK")
