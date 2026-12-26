#!/usr/bin/env python3
from __future__ import annotations

import http.client
import json
import os
import socket
import sys
import tempfile
import threading
import unittest
from http.server import ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/mission_control"))
import caps_sidecar  # noqa: E402


class WorkspaceExecutionHttpApiTest(unittest.TestCase):
    def setUp(self):
        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), caps_sidecar.H)
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()
        self.port = self.httpd.server_address[1]
        self.old_socket = os.environ.get("SOVEREIGN_MISSION_CONTROL_SOCKET")

    def tearDown(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=2)
        if self.old_socket is None:
            os.environ.pop("SOVEREIGN_MISSION_CONTROL_SOCKET", None)
        else:
            os.environ["SOVEREIGN_MISSION_CONTROL_SOCKET"] = self.old_socket

    def fake_daemon(self, response):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        path = str(Path(tmp.name) / "mission.sock")
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        listener.bind(path)
        listener.listen(1)
        observed = {}

        def serve():
            connection, _ = listener.accept()
            with connection:
                data = bytearray()
                while b"\n" not in data and len(data) <= 4096:
                    chunk = connection.recv(1024)
                    if not chunk:
                        break
                    data.extend(chunk)
                observed["request"] = bytes(data).decode("ascii")
                connection.sendall((json.dumps(response) + "\n").encode("utf-8"))
            listener.close()

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        os.environ["SOVEREIGN_MISSION_CONTROL_SOCKET"] = path
        return observed, thread

    def post(self, path, body, token="b" * 32):
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=3)
        headers = {
            "Host": f"127.0.0.1:{self.port}",
            "Origin": f"http://127.0.0.1:{self.port}",
            "Content-Type": "application/json",
        }
        if token:
            headers["Authorization"] = "Bearer " + token
        connection.request("POST", path, body=json.dumps(body), headers=headers)
        response = connection.getresponse()
        value = json.loads(response.read().decode("utf-8"))
        connection.close()
        return response.status, value

    def test_prepare_requires_authenticated_owner_session(self):
        status, value = self.post(
            "/api/workspace-runtime/execute/prepare",
            {"workspace_slug": "development", "task_id": "t1",
             "working_directory_relative": ".", "arguments": ["true"]},
            token="",
        )
        self.assertEqual(status, 401)
        self.assertEqual(value["error"], "authenticated_owner_session_required")

    def test_prepare_http_route_calls_daemon_and_returns_pending_approval(self):
        observed, daemon_thread = self.fake_daemon({
            "ok": True, "status": "pending_owner_approval", "decision_id": "a" * 32,
            "context": {"request_id": "r"}, "payload": {"task_id": "t"},
            "owner_approval_required": True, "dispatch_performed": False,
        })
        status, value = self.post(
            "/api/workspace-runtime/execute/prepare",
            {"workspace_slug": "development", "task_id": "task-1",
             "working_directory_relative": "build", "arguments": ["python3", "--version"],
             "timeout_ms": 5000},
        )
        daemon_thread.join(timeout=2)
        self.assertEqual(status, 200)
        self.assertTrue(value["ok"])
        self.assertFalse(value["dispatch_performed"])
        self.assertTrue(observed["request"].startswith(
            "workspace-runtime-prepare " + "b" * 32 + " development "
        ))

    def test_dispatch_http_route_calls_daemon_with_prepared_owner_decision(self):
        observed, daemon_thread = self.fake_daemon({
            "ok": True, "operation": "execute", "outcome": "completed",
            "dispatch_performed": True,
        })
        context = {
            "request_id": "1" * 32, "idempotency_key": "2" * 32, "core_nonce": "3" * 64,
            "core_host_id": "4" * 32, "workspace_id_hex": "5" * 32,
            "workspace_slug": "development", "substrate": "container",
            "runtime_instance_id": "6" * 32, "instance_generation": 1,
            "image_digest": "sha256:" + "a" * 64, "profile_digest": "sha256:" + "b" * 64,
            "policy_digest": "sha256:" + "c" * 64, "resource_policy_digest": "sha256:" + "d" * 64,
            "isolation_policy_digest": "sha256:" + "e" * 64, "issued_at_unix": 100,
            "expires_at_unix": 400, "request_payload_digest": "sha256:" + "f" * 64,
        }
        payload = {
            "task_id": "task-1", "task_digest": "sha256:" + "9" * 64,
            "capability_id": "workspace.runtime.execute", "working_directory_relative": "build",
            "timeout_ms": 5000, "arguments": ["python3", "--version"],
        }
        status, value = self.post(
            "/api/workspace-runtime/execute/dispatch",
            {"decision_id": "a" * 32, "context": context, "payload": payload},
        )
        daemon_thread.join(timeout=2)
        self.assertEqual(status, 200)
        self.assertTrue(value["ok"])
        self.assertTrue(value["dispatch_performed"])
        self.assertTrue(observed["request"].startswith(
            "workspace-runtime-dispatch " + "b" * 32 + " " + "a" * 32 + " "
        ))

    def test_dispatch_http_route_requires_authenticated_owner_session(self):
        status, value = self.post(
            "/api/workspace-runtime/execute/dispatch",
            {"decision_id": "a" * 32, "context": {}, "payload": {}},
            token="",
        )
        self.assertEqual(status, 401)
        self.assertEqual(value["error"], "authenticated_owner_session_required")


if __name__ == "__main__":
    unittest.main(verbosity=2)
