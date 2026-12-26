#!/usr/bin/env python3
"""Exercise Mission Control's loopback and same-origin administrative API boundary."""
import http.client
import json
import sys
import threading
import unittest
from unittest.mock import patch
from pathlib import Path
from http.server import ThreadingHTTPServer

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/mission_control"))
from caps_sidecar import H  # noqa: E402


class MissionControlOriginSecurityTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), H)
        cls.port = cls.server.server_port
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.thread.join(timeout=2)

    def request(self, method, path, *, host=None, origin=None, content_type=None, body=None, authorization=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=3)
        headers = {"Host": host or f"127.0.0.1:{self.port}"}
        if authorization is not None:
            headers["Authorization"] = authorization
        if origin is not None:
            headers["Origin"] = origin
        if content_type is not None:
            headers["Content-Type"] = content_type
        if body is not None:
            headers["Content-Length"] = str(len(body))
        conn.request(method, path, body=body, headers=headers)
        response = conn.getresponse()
        result = response.status, response.read(), dict(response.getheaders())
        conn.close()
        return result

    def test_loopback_health_is_available(self):
        status, body, headers = self.request("GET", "/health")
        self.assertEqual(status, 200)
        self.assertTrue(json.loads(body)["ok"])
        self.assertNotIn("Access-Control-Allow-Origin", headers)

    def test_host_header_rejects_dns_rebinding(self):
        status, body, _ = self.request("GET", "/health", host=f"attacker.invalid:{self.port}")
        self.assertEqual(status, 403)
        self.assertEqual(json.loads(body)["error"], "local_same_origin_only")

    def test_cross_origin_get_is_rejected(self):
        status, _, _ = self.request("GET", "/health", origin=f"https://attacker.invalid:{self.port}")
        self.assertEqual(status, 403)

    def test_cross_loopback_alias_origin_mismatch_is_rejected(self):
        status, _, _ = self.request("GET", "/health", host=f"127.0.0.1:{self.port}",
                                    origin=f"http://localhost:{self.port}")
        self.assertEqual(status, 403)

    def test_cross_origin_post_is_rejected_before_governance_route(self):
        body = json.dumps({"decision": "approve"}).encode()
        status, response, _ = self.request(
            "POST", "/api/governance/00000000000000000000000000000000",
            origin="https://attacker.invalid", content_type="application/json", body=body)
        self.assertEqual(status, 403)
        self.assertEqual(json.loads(response)["error"], "local_same_origin_only")

    def test_originless_post_is_rejected(self):
        status, _, _ = self.request("POST", "/api/governance/invalid",
                                    content_type="application/json", body=b"{}")
        self.assertEqual(status, 403)

    def test_form_post_is_rejected(self):
        status, _, _ = self.request("POST", "/api/governance/invalid",
                                    origin=f"http://127.0.0.1:{self.port}",
                                    content_type="application/x-www-form-urlencoded", body=b"decision=approve")
        self.assertEqual(status, 415)

    def test_empty_post_body_is_rejected(self):
        status, body, _ = self.request(
            "POST", "/api/governance/invalid", origin=f"http://127.0.0.1:{self.port}",
            content_type="application/json", body=b"")
        self.assertEqual(status, 400)
        self.assertEqual(json.loads(body)["error"], "request_body_required")

    def test_governance_decision_must_be_explicit(self):
        status, body, _ = self.request(
            "POST", "/api/governance/00000000000000000000000000000000",
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json", body=b"{}",
            authorization="Bearer " + "a" * 32)
        self.assertEqual(status, 400)
        self.assertEqual(json.loads(body)["error"], "explicit_approve_or_reject_required")

    def test_capability_toggle_requires_explicit_boolean(self):
        status, body, _ = self.request(
            "POST", "/api/capabilities/host.voice", origin=f"http://127.0.0.1:{self.port}",
            content_type="application/json", body=b"{}", authorization="Bearer " + "a" * 32)
        self.assertEqual(status, 400)
        self.assertEqual(json.loads(body)["error"], "explicit_boolean_enabled_required")

    def test_same_origin_explicit_decision_reaches_route_validation(self):
        status, body, _ = self.request(
            "POST", "/api/governance/invalid", origin=f"http://127.0.0.1:{self.port}",
            content_type="application/json", body=b'{"decision":"approve"}', authorization="Bearer " + "a" * 32)
        self.assertEqual(status, 200)
        self.assertFalse(json.loads(body)["ok"])
        self.assertEqual(json.loads(body)["error"], "invalid decision id")

    def test_capability_enable_forwards_decision_id(self):
        decision = "e" * 32
        with patch("caps_sidecar.set_capability", return_value={"ok": True, "pending_approval": True}) as set_cap:
            status, body, _ = self.request(
                "POST", "/api/capabilities/host.voice", origin=f"http://127.0.0.1:{self.port}",
                content_type="application/json", body=json.dumps({"enabled": True, "decision_id": decision}).encode(),
                authorization="Bearer " + "a" * 32)
        self.assertEqual(status, 200)
        self.assertTrue(json.loads(body)["pending_approval"])
        set_cap.assert_called_once_with("host.voice", True, decision, "a" * 32)

    def test_capability_mutation_requires_authenticated_session(self):
        status, body, _ = self.request(
            "POST", "/api/capabilities/host.voice", origin=f"http://127.0.0.1:{self.port}",
            content_type="application/json", body=b'{"enabled":false}')
        self.assertEqual(status, 401)
        self.assertEqual(json.loads(body)["error"], "authenticated_session_required")

    def test_capability_enable_rejects_malformed_decision_id(self):
        status, body, _ = self.request(
            "POST", "/api/capabilities/host.voice", origin=f"http://127.0.0.1:{self.port}",
            content_type="application/json", body=b'{"enabled":true,"decision_id":"approve"}',
            authorization="Bearer " + "a" * 32)
        self.assertEqual(status, 400)
        self.assertEqual(json.loads(body)["error"], "invalid_decision_id")

    def test_pending_governance_requires_cli_session(self):
        status, body, _ = self.request("GET", "/api/governance/pending")
        self.assertEqual(status, 401)
        self.assertEqual(json.loads(body)["error"], "authenticated_session_required")

    def test_pending_governance_forwards_bearer_session_to_core_cli(self):
        token = "a" * 32
        with patch("caps_sidecar.list_pending_decisions", return_value={"ok": True, "pending": []}) as listing:
            status, body, _ = self.request(
                "GET", "/api/governance/pending", authorization="Bearer " + token)
        self.assertEqual(status, 200)
        self.assertTrue(json.loads(body)["ok"])
        listing.assert_called_once_with(token)

    def test_governance_decision_requires_authenticated_owner_session(self):
        status, body, _ = self.request(
            "POST", "/api/governance/" + "b" * 32,
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
            body=b'{"decision":"approve"}')
        self.assertEqual(status, 401)
        self.assertEqual(json.loads(body)["error"], "authenticated_owner_session_required")

    def test_governance_decision_forwards_session_to_owner_checked_cli(self):
        token = "c" * 32
        decision_id = "b" * 32
        with patch("caps_sidecar.decide_governance", return_value={"ok": True}) as decide:
            status, body, _ = self.request(
                "POST", "/api/governance/" + decision_id,
                origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
                body=b'{"decision":"approve","reason":"owner-reviewed"}',
                authorization="Bearer " + token)
        self.assertEqual(status, 200)
        self.assertTrue(json.loads(body)["ok"])
        decide.assert_called_once_with(decision_id, True, "owner-reviewed", token)

    def test_runtime_activation_request_requires_authenticated_session(self):
        body = json.dumps({
            "provider_id": "sovereign.hybrid.workspace-runtime",
            "key_id": "key-01",
            "catalog_digest": "sha256:" + "d" * 64,
            "summary": "Owner reviewed runtime activation",
        }).encode()
        status, response, _ = self.request(
            "POST", "/api/workspace-runtime/activation-request",
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json", body=body)
        self.assertEqual(status, 401)
        self.assertEqual(json.loads(response)["error"], "authenticated_session_required")

    def test_runtime_activation_request_rejects_invalid_catalog_digest(self):
        body = json.dumps({
            "provider_id": "sovereign.hybrid.workspace-runtime",
            "key_id": "key-01",
            "catalog_digest": "sha256:not-a-digest",
            "summary": "Owner reviewed runtime activation",
        }).encode()
        status, response, _ = self.request(
            "POST", "/api/workspace-runtime/activation-request",
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
            body=body, authorization="Bearer " + "d" * 32)
        self.assertEqual(status, 400)
        self.assertEqual(json.loads(response)["error"], "invalid_catalog_sha256")

    def test_runtime_activation_request_forwards_authenticated_session(self):
        token = "e" * 32
        expected = {
            "provider_id": "sovereign.hybrid.workspace-runtime",
            "key_id": "provider-key-01",
            "catalog_digest": "sha256:" + "f" * 64,
            "summary": "Owner reviewed runtime activation",
        }
        with patch("caps_sidecar.workspace_runtime_activation_request",
                   return_value={"ok": True, "activation_performed": False}) as request_activation:
            status, response, _ = self.request(
                "POST", "/api/workspace-runtime/activation-request",
                origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
                body=json.dumps(expected).encode(), authorization="Bearer " + token)
        self.assertEqual(status, 200)
        self.assertFalse(json.loads(response)["activation_performed"])
        request_activation.assert_called_once_with(
            expected["provider_id"], expected["key_id"], expected["catalog_digest"],
            expected["summary"], token)

    def test_runtime_activation_requires_authenticated_session(self):
        body = json.dumps({"decision_id": "a" * 32}).encode()
        status, response, _ = self.request(
            "POST", "/api/workspace-runtime/activate",
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json", body=body)
        self.assertEqual(status, 401)
        self.assertEqual(json.loads(response)["error"], "authenticated_owner_session_required")

    def test_runtime_activation_requires_valid_decision_id(self):
        status, response, _ = self.request(
            "POST", "/api/workspace-runtime/activate",
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
            body=b'{"decision_id":"not-a-decision"}', authorization="Bearer " + "a" * 32)
        self.assertEqual(status, 409)
        self.assertEqual(json.loads(response)["error"], "invalid_decision_id")

    def test_runtime_activation_rejects_non_string_decision_id(self):
        status, response, _ = self.request(
            "POST", "/api/workspace-runtime/activate",
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
            body=b'{"decision_id":123}', authorization="Bearer " + "a" * 32)
        self.assertEqual(status, 409)
        self.assertEqual(json.loads(response)["error"], "invalid_decision_id")

    def test_runtime_activation_forwards_owner_session_and_approved_decision(self):
        token = "f" * 32
        decision_id = "1" * 32
        with patch("caps_sidecar.activate_workspace_runtime_provider",
                   return_value={"ok": True, "status": "activated"}) as activate:
            status, response, _ = self.request(
                "POST", "/api/workspace-runtime/activate",
                origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
                body=json.dumps({"decision_id": decision_id}).encode(),
                authorization="Bearer " + token)
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(response)["status"], "activated")
        activate.assert_called_once_with(decision_id, token)


    def test_provider_inspection_requires_authenticated_owner_session(self):
        status, response, _ = self.request(
            "POST", "/api/workspace-runtime/provider-info",
            origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
            body=b"{}", authorization=None)
        self.assertEqual(status, 401)
        self.assertEqual(json.loads(response)["error"], "authenticated_owner_session_required")

    def test_provider_trust_request_forwards_owner_session(self):
        token = "e" * 32
        with patch("caps_sidecar.runtime_provider_control_request",
                   return_value={"ok": True, "status": "pending_owner_approval"}) as control:
            status, response, _ = self.request(
                "POST", "/api/workspace-runtime/provider-trust-request",
                origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
                body=b"{}", authorization="Bearer " + token)
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(response)["status"], "pending_owner_approval")
        control.assert_called_once_with("trust-request", token, "")

    def test_descriptor_pin_apply_requires_and_forwards_decision_id(self):
        token = "e" * 32
        decision_id = "9" * 32
        with patch("caps_sidecar.runtime_provider_control_request",
                   return_value={"ok": True, "status": "pinned"}) as control:
            status, response, _ = self.request(
                "POST", "/api/workspace-runtime/provider-descriptor-pin-apply",
                origin=f"http://127.0.0.1:{self.port}", content_type="application/json",
                body=json.dumps({"decision_id": decision_id}).encode(),
                authorization="Bearer " + token)
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(response)["status"], "pinned")
        control.assert_called_once_with("pin-apply", token, decision_id)

    def test_cross_origin_preflight_is_rejected(self):
        status, _, _ = self.request("OPTIONS", "/api/governance/invalid", origin="https://attacker.invalid")
        self.assertEqual(status, 403)


if __name__ == "__main__":
    unittest.main(verbosity=2)
