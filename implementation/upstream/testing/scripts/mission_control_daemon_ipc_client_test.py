#!/usr/bin/env python3
"""Mission Control capability operations use the daemon-owned host over AF_UNIX."""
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
from capability_api import _daemon_request, doctor_status, gate_check, list_capabilities, set_capability  # noqa: E402


class MissionControlDaemonIpcClientTest(unittest.TestCase):
    def serve_once(self, path, response, observed):
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        listener.bind(path)
        listener.listen(1)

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
        return thread

    def with_socket_path(self, path):
        old = os.environ.get("SOVEREIGN_MISSION_CONTROL_SOCKET")
        os.environ["SOVEREIGN_MISSION_CONTROL_SOCKET"] = path
        return old

    def restore_socket_path(self, old):
        if old is None:
            os.environ.pop("SOVEREIGN_MISSION_CONTROL_SOCKET", None)
        else:
            os.environ["SOVEREIGN_MISSION_CONTROL_SOCKET"] = old

    def test_list_capabilities_uses_daemon_owned_registry(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {
                "ok": True,
                "capabilities": [{"id": "host.computer_use", "enabled": False}],
            }, observed)
            old = self.with_socket_path(path)
            try:
                result = list_capabilities()
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(observed["request"], "capability-list\n")
            self.assertTrue(result["ok"])
            self.assertEqual(result["capabilities"][0]["id"], "host.computer_use")

    def test_gate_check_uses_daemon_owned_gate(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {
                "ok": True, "allowed": False, "capability_id": "host.browser_open",
                "reason": "capability_disabled", "lock_state": "locked",
            }, observed)
            old = self.with_socket_path(path)
            try:
                result = gate_check("browser_open")
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(observed["request"], "gate-check browser_open\n")
            self.assertFalse(result["allowed"])
            self.assertEqual(result["capability_id"], "host.browser_open")

    def test_enable_request_requires_session_and_requests_owner_approval(self):
        self.assertEqual(
            set_capability("host.browser_open", True)["error"],
            "authenticated_session_required",
        )
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {
                "ok": True, "id": "host.browser_open", "enabled": False,
                "pending_approval": True, "decision_id": "a" * 32,
            }, observed)
            old = self.with_socket_path(path)
            try:
                result = set_capability("host.browser_open", True, session_id="b" * 32)
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(
                observed["request"],
                "capability-set " + "b" * 32 + " enable host.browser_open\n",
            )
            self.assertTrue(result["ok"])
            self.assertTrue(result["pending_approval"])
            self.assertEqual(result["decision_id"], "a" * 32)

    def test_ipc_rejects_multiline_or_oversized_request_before_connect(self):
        self.assertEqual(_daemon_request("capability-list\ncapability-set").get("error"),
                         "daemon_ipc_invalid_request")
        self.assertEqual(_daemon_request("x" * 4097).get("error"),
                         "daemon_ipc_invalid_request")

    def test_daemon_unavailable_fails_closed_without_cli_fallback(self):
        with tempfile.TemporaryDirectory() as tmp:
            old = self.with_socket_path(str(Path(tmp) / "missing.sock"))
            try:
                result = _daemon_request("capability-list")
            finally:
                self.restore_socket_path(old)
            self.assertFalse(result["ok"])
            self.assertTrue(result["error"].startswith("daemon_ipc_unavailable:"))


    def test_governance_pending_reads_the_daemon_owned_governance_store(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {
                "ok": True,
                "pending": [{"id": "a" * 32, "action": "workspace.runtime.activate",
                             "summary": "Owner review", "raw": "a" * 32 + " workspace.runtime.activate Owner review"}],
                "count": 1,
            }, observed)
            old = self.with_socket_path(path)
            try:
                from capability_api import list_pending_decisions
                result = list_pending_decisions("b" * 32)
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(observed["request"], "governance-pending " + "b" * 32 + "\n")
            self.assertTrue(result["ok"])
            self.assertEqual(result["count"], 1)

    def test_governance_decision_transmits_reason_as_bounded_hex(self):
        from capability_api import decide_governance
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {
                "ok": True, "decision_id": "a" * 32, "status": "approved",
            }, observed)
            old = self.with_socket_path(path)
            reason = "Approved after reviewing the bounded evidence."
            try:
                result = decide_governance("a" * 32, True, reason, "b" * 32)
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(
                observed["request"],
                "governance-decide " + "b" * 32 + " approve " + "a" * 32 +
                " " + reason.encode("utf-8").hex() + "\n",
            )
            self.assertTrue(result["ok"])
            self.assertEqual(result["status"], "approved")

    def test_governance_decision_rejects_invalid_reason_before_connect(self):
        from capability_api import decide_governance
        result = decide_governance("a" * 32, True, "bad\\0reason", "b" * 32)
        self.assertFalse(result["ok"])
        self.assertEqual(result["error"], "invalid_reason")


    def test_desktop_status_uses_daemon_owned_host(self):
        from capability_api import desktop_status
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {"ok": True, "mode": "local", "has_display": True}, observed)
            old = self.with_socket_path(path)
            try:
                result = desktop_status()
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(observed["request"], "desktop-status\n")
            self.assertTrue(result["ok"])
            self.assertEqual(result["mode"], "local")

    def test_doctor_status_returns_daemon_observability_snapshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            response = {
                "ok": True,
                "all_ok": True,
                "observability": {
                    "retained_samples": 2,
                    "capacity": 2048,
                    "metrics": [{"id": "audit.chain.integrity", "kind": "state", "last_value": 1.0}],
                },
            }
            thread = self.serve_once(path, response, observed)
            old = self.with_socket_path(path)
            try:
                result = doctor_status()
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(observed["request"], "doctor-status\n")
            self.assertTrue(result["ok"])
            self.assertEqual(result["observability"]["retained_samples"], 2)
            self.assertEqual(result["observability"]["metrics"][0]["id"], "audit.chain.integrity")

    def test_workspace_runtime_activation_request_uses_daemon_governance(self):
        from capability_api import workspace_runtime_activation_request
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            summary = "Enable isolated local runtime only after approval"
            thread = self.serve_once(path, {
                "ok": True, "status": "pending_owner_approval",
                "decision_id": "c" * 32, "owner_approval_required": True,
                "activation_performed": False,
            }, observed)
            old = self.with_socket_path(path)
            try:
                result = workspace_runtime_activation_request(
                    "local-qemu", "key-main", "sha256:" + "d" * 64,
                    summary, "b" * 32,
                )
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            expected = (
                "workspace-runtime-activation-request " + "b" * 32 +
                " local-qemu key-main sha256:" + "d" * 64 + " " +
                summary.encode("utf-8").hex() + "\n"
            )
            self.assertEqual(observed["request"], expected)
            self.assertTrue(result["ok"])
            self.assertFalse(result["activation_performed"])
            self.assertEqual(result["decision_id"], "c" * 32)

    def test_federation_discovery_uses_local_daemon_and_probe_is_rejected(self):
        from capability_api import federation_action
        self.assertEqual(
            federation_action({"action": "discover", "target": "10.0.0.0/24"})["error"],
            "network_scope_not_owner_approved",
        )
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {
                "ok": True, "discovered": 0, "authority": "none_unenrolled", "candidates": [],
            }, observed)
            old = self.with_socket_path(path)
            try:
                result = federation_action({"action": "discover"}, "b" * 32)
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            self.assertEqual(observed["request"], "fleet-discover " + "b" * 32 + "\n")
            self.assertTrue(result["ok"])
            self.assertEqual(result["authority"], "none_unenrolled")

    def test_permanent_workspace_federation_is_not_supported(self):
        from capability_api import federation_action
        result = federation_action({"action": "provision", "node": "node-a", "target": "local"})
        self.assertFalse(result["ok"])
        self.assertEqual(
            result["error"],
            "permanent_workspace_federation_not_supported_optional_remote_adapters_only",
        )


    def test_workspace_runtime_prepare_is_owner_authenticated_and_bounded(self):
        from capability_api import prepare_workspace_runtime_execute
        self.assertEqual(
            prepare_workspace_runtime_execute("engineering", "task-1", "build", ["python3", "--version"], 5000, "")["error"],
            "authenticated_owner_session_required",
        )
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {
                "ok": True, "status": "pending_owner_approval",
                "decision_id": "d" * 32, "dispatch_performed": False,
            }, observed)
            old = self.with_socket_path(path)
            try:
                result = prepare_workspace_runtime_execute(
                    "engineering", "task-1", "build", ["python3", "--version"], 5000, "b" * 32
                )
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            request = observed["request"].rstrip("\n")
            self.assertTrue(request.startswith("workspace-runtime-prepare " + "b" * 32 + " engineering "))
            self.assertLessEqual(len(request), 4096)
            self.assertTrue(result["ok"])
            self.assertFalse(result["dispatch_performed"])

    def test_workspace_runtime_dispatch_transmits_complete_context_and_payload(self):
        from capability_api import dispatch_workspace_runtime_execute
        context = {
            "request_id": "1" * 32, "idempotency_key": "2" * 32, "core_nonce": "3" * 64,
            "core_host_id": "4" * 32, "workspace_id_hex": "5" * 32,
            "workspace_slug": "engineering", "substrate": "container",
            "runtime_instance_id": "6" * 32, "instance_generation": 1,
            "image_digest": "sha256:" + "a" * 64, "profile_digest": "sha256:" + "b" * 64,
            "policy_digest": "sha256:" + "c" * 64, "resource_policy_digest": "sha256:" + "d" * 64,
            "isolation_policy_digest": "sha256:" + "e" * 64, "issued_at_unix": 100,
            "expires_at_unix": 160, "request_payload_digest": "sha256:" + "f" * 64,
        }
        payload = {
            "task_id": "task-1", "task_digest": "sha256:" + "9" * 64,
            "capability_id": "workspace.runtime.execute", "working_directory_relative": "build",
            "timeout_ms": 5000, "arguments": ["python3", "--version"],
        }
        with tempfile.TemporaryDirectory() as tmp:
            path = str(Path(tmp) / "mission.sock")
            observed = {}
            thread = self.serve_once(path, {"ok": True, "outcome": "completed"}, observed)
            old = self.with_socket_path(path)
            try:
                result = dispatch_workspace_runtime_execute("a" * 32, context, payload, "b" * 32)
            finally:
                self.restore_socket_path(old)
            thread.join(timeout=2)
            request = observed["request"].rstrip("\n")
            self.assertTrue(request.startswith("workspace-runtime-dispatch " + "b" * 32 + " " + "a" * 32 + " "))
            self.assertLessEqual(len(request), 4096)
            self.assertTrue(result["ok"])

    def test_workspace_runtime_rejects_oversized_arguments_before_ipc(self):
        from capability_api import prepare_workspace_runtime_execute
        result = prepare_workspace_runtime_execute(
            "engineering", "task-1", "build", ["x" * 301], 5000, "b" * 32
        )
        self.assertFalse(result["ok"])
        self.assertEqual(result["error"], "argument_payload_too_large")


if __name__ == "__main__":
    unittest.main(verbosity=2)
