#!/usr/bin/env python3
"""Verify the Mission Control hub's loopback, origin, and safe-method boundary."""
import http.client
import importlib.machinery
import importlib.util
import sys
import threading
import unittest
from pathlib import Path
from http.server import ThreadingHTTPServer

ROOT = Path(__file__).resolve().parents[2]
source = ROOT / "tools/mission_control/sovereign-hub-server"
loader = importlib.machinery.SourceFileLoader("sovereign_hub_server", str(source))
spec = importlib.util.spec_from_loader(loader.name, loader)
module = importlib.util.module_from_spec(spec)
sys.modules[loader.name] = module
loader.exec_module(module)


class MissionControlHubSecurityTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), module.Handler)
        cls.port = cls.server.server_port
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.thread.join(timeout=2)

    def request(self, method, path, *, host=None, origin=None, content_type=None, body=None):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=3)
        headers = {"Host": host or f"127.0.0.1:{self.port}"}
        if origin is not None:
            headers["Origin"] = origin
        if content_type is not None:
            headers["Content-Type"] = content_type
        if body is not None:
            headers["Content-Length"] = str(len(body))
        conn.request(method, path, body=body, headers=headers)
        response = conn.getresponse()
        result = response.status, response.read()
        conn.close()
        return result

    def test_dns_rebinding_host_rejected(self):
        status, body = self.request("GET", "/api/status", host=f"attacker.invalid:{self.port}")
        self.assertEqual(status, 403)
        self.assertEqual(module.json.loads(body)["error"], "local_same_origin_only")

    def test_cross_origin_post_rejected(self):
        status, body = self.request("POST", "/api/ensure", origin="https://attacker.invalid",
                                    content_type="application/json", body=b"{}")
        self.assertEqual(status, 403)
        self.assertEqual(module.json.loads(body)["error"], "local_same_origin_only")

    def test_cross_loopback_alias_origin_mismatch_rejected(self):
        status, body = self.request("GET", "/api/status", host=f"127.0.0.1:{self.port}",
                                    origin=f"http://localhost:{self.port}")
        self.assertEqual(status, 403)
        self.assertEqual(module.json.loads(body)["error"], "local_same_origin_only")

    def test_originless_post_rejected(self):
        status, _ = self.request("POST", "/api/ensure", content_type="application/json", body=b"{}")
        self.assertEqual(status, 403)

    def test_get_cannot_trigger_ensure(self):
        status, body = self.request("GET", "/api/ensure")
        self.assertEqual(status, 405)
        self.assertEqual(module.json.loads(body)["error"], "post_required_for_state_change")

    def test_get_cannot_scan_or_set_inventory(self):
        for path in ("/api/inventory/scan", "/api/inventory/set"):
            with self.subTest(path=path):
                status, body = self.request("GET", path)
                self.assertEqual(status, 405)
                self.assertEqual(module.json.loads(body)["error"], "post_required_for_state_change")

    def test_cross_origin_preflight_rejected(self):
        status, body = self.request("OPTIONS", "/api/ensure", origin="https://attacker.invalid")
        self.assertEqual(status, 403)
        self.assertEqual(module.json.loads(body)["error"], "local_same_origin_only")

    def test_empty_post_body_rejected(self):
        status, body = self.request("POST", "/api/ensure", origin=f"http://127.0.0.1:{self.port}",
                                    content_type="application/json", body=b"")
        self.assertEqual(status, 400)
        self.assertEqual(module.json.loads(body)["error"], "request_body_required")

    def test_ensure_requires_explicit_confirmation(self):
        status, body = self.request("POST", "/api/ensure", origin=f"http://127.0.0.1:{self.port}",
                                    content_type="application/json", body=b"{}")
        self.assertEqual(status, 400)
        self.assertEqual(module.json.loads(body)["error"], "explicit_confirm_true_required")

    def test_inventory_policy_requires_explicit_boolean(self):
        status, body = self.request("POST", "/api/inventory/set", origin=f"http://127.0.0.1:{self.port}",
                                    content_type="application/json", body=b'{"id":"firefox"}')
        self.assertEqual(status, 400)
        self.assertEqual(module.json.loads(body)["error"], "explicit_app_id_and_boolean_allow_required")

    def test_same_origin_json_passes_transport_gate(self):
        status, body = self.request("POST", "/not-an-api", origin=f"http://127.0.0.1:{self.port}",
                                    content_type="application/json", body=b"{}")
        self.assertEqual(status, 404)
        self.assertEqual(module.json.loads(body)["error"], "unknown api /not-an-api")

    def test_host_observability_panel_renders_daemon_doctor_summary(self):
        ui = (ROOT / "tools/mission_control/ui.html").read_text(encoding="utf-8")
        self.assertIn("Host Observability", ui)
        self.assertIn('id="metrics"', ui)
        self.assertIn("doc.observability", ui)
        self.assertIn("Bounded, transient, allowlisted metrics only", ui)


if __name__ == "__main__":
    unittest.main(verbosity=2)
