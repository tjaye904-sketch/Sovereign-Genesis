#!/usr/bin/env python3
"""Mission Control routes local reads through daemon IPC and defers federation mutations."""
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/mission_control"))
import capability_api  # noqa: E402


class FederationActionContractTest(unittest.TestCase):
    def test_discovery_uses_daemon_owned_node_registry(self):
        session = "b" * 32
        with patch.object(capability_api, "_daemon_request", return_value={
            "ok": True, "discovered": 0, "authority": "none_unenrolled", "candidates": [],
        }) as request:
            result = capability_api.federation_action({"action": "discover"}, session)
        self.assertTrue(result["ok"])
        request.assert_called_once_with(f"fleet-discover {session}")
        self.assertEqual(result["authority"], "none_unenrolled")

    def test_discovery_requires_authenticated_owner_session_before_ipc(self):
        with patch.object(capability_api, "_daemon_request") as request:
            result = capability_api.federation_action({"action": "discover"})
        self.assertFalse(result["ok"])
        self.assertEqual(result["error"], "authenticated_owner_session_required")
        request.assert_not_called()

    def test_network_probe_is_rejected_without_owner_approved_scope(self):
        with patch.object(capability_api, "_daemon_request") as request:
            result = capability_api.federation_action({
                "action": "discover", "target": "10.0.0.0/24",
            })
        self.assertFalse(result["ok"])
        self.assertEqual(result["error"], "network_scope_not_owner_approved")
        request.assert_not_called()

    def test_permanent_workspace_federation_is_not_supported_in_unified_model(self):
        for action, payload in (
            ("provision", {"node": "node-01", "target": "local:/tmp/node-01"}),
            ("apply", {"node": "node-01", "workspace": "development"}),
            ("install_app", {"node": "node-01", "app": "repoman"}),
            ("terminal", {"node": "node-01", "cmd": "uname -a"}),
        ):
            with self.subTest(action=action), patch.object(capability_api, "_daemon_request") as request:
                result = capability_api.federation_action({"action": action, **payload})
                self.assertFalse(result["ok"])
                self.assertEqual(
                    result["error"],
                    "permanent_workspace_federation_not_supported_optional_remote_adapters_only",
                )
                request.assert_not_called()

    def test_capability_enable_requests_owner_approval_over_daemon_ipc(self):
        session = "b" * 32
        decision = "c" * 32
        with patch.object(capability_api, "_daemon_request", return_value={
            "ok": True, "id": "host.voice", "enabled": False,
            "pending_approval": True, "decision_id": decision,
        }) as request:
            result = capability_api.set_capability("host.voice", True, session_id=session)
        request.assert_called_once_with(f"capability-set {session} enable host.voice")
        self.assertTrue(result["pending_approval"])
        self.assertEqual(result["decision_id"], decision)
        self.assertFalse(result["enabled"])

    def test_capability_enable_forwards_approved_decision_to_daemon(self):
        session = "b" * 32
        decision = "d" * 32
        with patch.object(capability_api, "_daemon_request", return_value={
            "ok": True, "id": "host.voice", "enabled": True, "pending_approval": False,
        }) as request, patch.object(capability_api, "list_capabilities", return_value={
            "ok": True, "capabilities": [{"id": "host.voice", "enabled": True}],
        }):
            result = capability_api.set_capability(
                "host.voice", True, decision_id=decision, session_id=session,
            )
        request.assert_called_once_with(
            f"capability-set {session} enable host.voice {decision}"
        )
        self.assertTrue(result["enabled"])
        self.assertFalse(result["pending_approval"])

    def test_capability_disable_requires_session_but_not_owner_decision(self):
        session = "b" * 32
        with patch.object(capability_api, "_daemon_request", return_value={
            "ok": True, "id": "host.voice", "enabled": False, "pending_approval": False,
        }) as request, patch.object(capability_api, "list_capabilities", return_value={
            "ok": True, "capabilities": [{"id": "host.voice", "enabled": False}],
        }):
            result = capability_api.set_capability("host.voice", False, session_id=session)
        request.assert_called_once_with(f"capability-set {session} disable host.voice")
        self.assertFalse(result["enabled"])

    def test_invalid_session_or_decision_is_rejected_before_ipc(self):
        with patch.object(capability_api, "_daemon_request") as request:
            result = capability_api.set_capability("host.voice", True, "invalid", "bad-session")
        self.assertFalse(result["ok"])
        self.assertEqual(result["error"], "authenticated_session_required")
        request.assert_not_called()

    def test_invalid_capability_id_is_rejected_before_ipc(self):
        with patch.object(capability_api, "_daemon_request") as request:
            result = capability_api.set_capability("bad capability id", False, session_id="b" * 32)
        self.assertFalse(result["ok"])
        self.assertEqual(result["error"], "invalid capability id")
        request.assert_not_called()


if __name__ == "__main__":
    unittest.main(verbosity=2)
