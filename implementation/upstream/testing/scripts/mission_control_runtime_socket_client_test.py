#!/usr/bin/env python3
"""Exercise the Mission Control -> daemon Unix-socket activation protocol."""
import json
import os
import socket
import sys
import tempfile
import threading
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/mission_control"))
from capability_api import activate_workspace_runtime_provider, runtime_provider_control_request  # noqa: E402


class RuntimeSocketClientTest(unittest.TestCase):
    def test_rejects_missing_or_malformed_credentials_before_connect(self):
        with tempfile.TemporaryDirectory() as tmp:
            os.environ["SOVEREIGN_RUNTIME_PROVIDER_SOCKET"] = str(Path(tmp) / "absent.sock")
            self.assertEqual(
                activate_workspace_runtime_provider("a" * 32, "invalid")["error"],
                "authenticated_owner_session_required")
            self.assertEqual(
                activate_workspace_runtime_provider("invalid", "a" * 32)["error"],
                "invalid_decision_id")

    def test_sends_explicit_session_and_approved_decision_over_unix_socket(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "runtime.sock")
            listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            listener.bind(path)
            listener.listen(1)
            observed = {}

            def serve():
                connection, _ = listener.accept()
                with connection:
                    data = connection.recv(512)
                    observed["request"] = data.decode("ascii")
                    connection.sendall((json.dumps({
                        "ok": True, "status": "activated", "session_active": True
                    }) + "\n").encode("utf-8"))
                listener.close()

            thread = threading.Thread(target=serve, daemon=True)
            thread.start()
            old = os.environ.get("SOVEREIGN_RUNTIME_PROVIDER_SOCKET")
            os.environ["SOVEREIGN_RUNTIME_PROVIDER_SOCKET"] = path
            try:
                result = activate_workspace_runtime_provider("b" * 32, "c" * 32)
            finally:
                if old is None:
                    os.environ.pop("SOVEREIGN_RUNTIME_PROVIDER_SOCKET", None)
                else:
                    os.environ["SOVEREIGN_RUNTIME_PROVIDER_SOCKET"] = old
            thread.join(timeout=2)
            self.assertEqual(observed["request"], "activate " + "c" * 32 + " " + "b" * 32 + "\n")
            self.assertTrue(result["ok"])
            self.assertEqual(result["status"], "activated")

    def test_owner_enrollment_operations_use_the_same_bounded_socket_protocol(self):
        operations = [
            ("inspect", "", "inspect"),
            ("trust-request", "", "trust-request"),
            ("trust-apply", "d" * 32, "trust-apply"),
            ("pin-request", "", "pin-request"),
            ("pin-apply", "e" * 32, "pin-apply"),
        ]
        for operation, decision_id, expected_operation in operations:
            with self.subTest(operation=operation), tempfile.TemporaryDirectory() as tmp:
                path = str(Path(tmp) / "runtime.sock")
                listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                listener.bind(path)
                listener.listen(1)
                observed = {}

                def serve():
                    connection, _ = listener.accept()
                    with connection:
                        observed["request"] = connection.recv(512).decode("ascii")
                        connection.sendall((json.dumps({
                            "ok": True, "status": "pending_owner_approval"
                        }) + "\n").encode("utf-8"))
                    listener.close()

                thread = threading.Thread(target=serve, daemon=True)
                thread.start()
                old = os.environ.get("SOVEREIGN_RUNTIME_PROVIDER_SOCKET")
                os.environ["SOVEREIGN_RUNTIME_PROVIDER_SOCKET"] = path
                try:
                    result = runtime_provider_control_request(
                        operation, "c" * 32, decision_id
                    )
                finally:
                    if old is None:
                        os.environ.pop("SOVEREIGN_RUNTIME_PROVIDER_SOCKET", None)
                    else:
                        os.environ["SOVEREIGN_RUNTIME_PROVIDER_SOCKET"] = old
                thread.join(timeout=2)
                expected = expected_operation + " " + "c" * 32
                if decision_id:
                    expected += " " + decision_id
                self.assertEqual(observed["request"], expected + chr(10))
                self.assertTrue(result["ok"])
                self.assertEqual(result["status"], "pending_owner_approval")


if __name__ == "__main__":
    unittest.main(verbosity=2)
