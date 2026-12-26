#!/usr/bin/env python3
"""Local same-origin tests for the desktop Presence conversation API."""
from __future__ import annotations

import http.client
import json
from pathlib import Path
import sys
import threading
from http.server import ThreadingHTTPServer

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mission_control"))

import capability_api
import caps_sidecar


def test_ipc_encoding_and_validation() -> None:
    calls: list[str] = []
    original = capability_api._daemon_request
    try:
        capability_api._daemon_request = lambda request: (
            calls.append(request) or {"ok": True, "job_id": "17", "state": "queued"}
        )
        result = capability_api.presence_chat_submit("Owner: hello", "Respond in one sentence.")
        assert result["ok"] is True
        assert calls[-1].startswith("presence-chat ")
        payload = bytes.fromhex(calls[-1].split(" ", 1)[1]).decode("utf-8")
        assert "Owner: hello" in payload
        assert "Respond in one sentence." in payload

        assert capability_api.presence_chat_submit(None, "hello")["error"] == "invalid_presence_message"
        assert capability_api.presence_chat_submit("", "   ")["error"] == "invalid_presence_prompt"
        assert capability_api.presence_chat_submit("", "x" * 1401)["error"] == "invalid_presence_prompt"
        assert capability_api.presence_chat_submit("x" * 900, "y" * 900)["error"] == "presence_prompt_too_long"

        # Context is budgeted in UTF-8 bytes, not Unicode code points.
        capability_api._daemon_request = lambda request: (
            calls.append(request) or {"ok": True, "job_id": "18", "state": "queued"}
        )
        unicode_result = capability_api.presence_chat_submit("ab" + "界" * 500 + "x", "Hi")
        assert unicode_result["ok"] is True
        unicode_payload = bytes.fromhex(calls[-1].split(" ", 1)[1]).decode("utf-8")
        unicode_context = unicode_payload.split(
            "Recent conversation context (transient; not stored):\n", 1
        )[1].split("\nCurrent user message:", 1)[0]
        assert 0 < len(unicode_context.encode("utf-8")) <= 900
        assert unicode_context.startswith("界") and unicode_context.endswith("x")
        assert "\ufffd" not in unicode_context

        capability_api._daemon_request = lambda request: (
            calls.append(request) or {"ok": True, "job_id": "17", "state": "running"}
        )
        assert capability_api.presence_chat_result("17")["state"] == "running"
        assert calls[-1] == "presence-chat-result 17"
        assert capability_api.presence_chat_result("../17")["error"] == "invalid_presence_job_id"
        preflight = capability_api.presence_visual_preflight()
        assert preflight["ok"] is True
        assert calls[-1] == "presence-visual-preflight"

        enabled = capability_api.presence_visual_enable(True, True)
        assert enabled["ok"] is True
        assert calls[-1] == "presence-visual-enable on true"
        disabled = capability_api.presence_visual_enable(False, False)
        assert disabled["ok"] is True
        assert calls[-1] == "presence-visual-enable off false"
        assert capability_api.presence_visual_enable(True, False)["error"] == "camera_permission_required"
        assert capability_api.presence_visual_enable("true", True)["error"] == "explicit_boolean_visual_presence_state_required"
        activity = capability_api.presence_visual_activity(True)
        assert activity["ok"] is True
        assert calls[-1] == "presence-visual-activity true"
        assert capability_api.presence_visual_activity(1)["error"] == "explicit_boolean_activity_signal_required"
    finally:
        capability_api._daemon_request = original


def test_http_same_origin_and_no_store() -> None:
    submitted: list[tuple[str, str]] = []
    visual_preflights: list[bool] = []
    visual_enabled: list[tuple[bool, bool]] = []
    visual_events: list[bool] = []
    original_submit = caps_sidecar.presence_chat_submit
    original_result = caps_sidecar.presence_chat_result
    original_visual_preflight = caps_sidecar.presence_visual_preflight
    original_visual_enable = caps_sidecar.presence_visual_enable
    original_visual_activity = caps_sidecar.presence_visual_activity
    caps_sidecar.presence_chat_submit = lambda context, prompt: (
        submitted.append((context, prompt)) or {"ok": True, "job_id": "21", "state": "queued"}
    )
    caps_sidecar.presence_chat_result = lambda job_id: (
        {"ok": True, "job_id": job_id, "state": "completed",
         "model": "test-model", "content": "Hello.", "memory_written": False,
         "tools_executed": 0}
    )
    caps_sidecar.presence_visual_preflight = lambda: (
        visual_preflights.append(True) or {"ok": True, "allowed": True}
    )
    caps_sidecar.presence_visual_enable = lambda enabled, permission: (
        visual_enabled.append((enabled, permission)) or {"ok": True, "enabled": enabled}
    )
    caps_sidecar.presence_visual_activity = lambda detected: (
        visual_events.append(detected) or {"ok": True, "job_id": "22", "state": "queued"}
    )
    server = ThreadingHTTPServer(("127.0.0.1", 0), caps_sidecar.H)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = server.server_port
    try:
        connection = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
        body = json.dumps({"context": "Owner: hi", "prompt": "Hello."})
        origin = f"http://127.0.0.1:{port}"
        connection.request("POST", "/api/presence/chat", body=body,
                           headers={"Content-Type": "application/json", "Origin": origin})
        response = connection.getresponse()
        payload = json.loads(response.read())
        assert response.status == 202 and payload["job_id"] == "21"
        assert submitted == [("Owner: hi", "Hello.")]
        assert response.getheader("Cache-Control") == "no-store"

        connection.request("GET", "/api/presence/chat/21")
        response = connection.getresponse()
        payload = json.loads(response.read())
        assert response.status == 200 and payload["content"] == "Hello."
        assert response.getheader("Cache-Control") == "no-store"

        connection.request("POST", "/api/presence/visual/preflight", body="{}",
                           headers={"Content-Type": "application/json", "Origin": origin})
        response = connection.getresponse()
        payload = json.loads(response.read())
        assert response.status == 200 and payload["allowed"] is True
        assert visual_preflights == [True]

        visual_enable_body = json.dumps({"enabled": True, "portal_permission_confirmed": True})
        connection.request("POST", "/api/presence/visual/enable", body=visual_enable_body,
                           headers={"Content-Type": "application/json", "Origin": origin})
        response = connection.getresponse()
        payload = json.loads(response.read())
        assert response.status == 200 and payload["enabled"] is True
        assert visual_enabled == [(True, True)]

        visual_event_body = json.dumps({"detected": True})
        connection.request("POST", "/api/presence/visual/activity", body=visual_event_body,
                           headers={"Content-Type": "application/json", "Origin": origin})
        response = connection.getresponse()
        payload = json.loads(response.read())
        assert response.status == 202 and payload["job_id"] == "22"
        assert visual_events == [True]

        connection.request("POST", "/api/presence/visual/activity",
                           body=json.dumps({"detected": 1}),
                           headers={"Content-Type": "application/json", "Origin": origin})
        response = connection.getresponse()
        response.read()
        assert response.status == 400

        connection.request("POST", "/api/presence/visual/activity",
                           body=json.dumps({"detected": True, "frame": "must-not-be-accepted"}),
                           headers={"Content-Type": "application/json", "Origin": origin})
        response = connection.getresponse()
        response.read()
        assert response.status == 400
        assert visual_events == [True]

        connection.request("POST", "/api/presence/chat", body=body,
                           headers={"Content-Type": "application/json", "Origin": "http://evil.example"})
        response = connection.getresponse()
        response.read()
        assert response.status == 403
        connection.close()
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
        caps_sidecar.presence_chat_submit = original_submit
        caps_sidecar.presence_chat_result = original_result
        caps_sidecar.presence_visual_preflight = original_visual_preflight
        caps_sidecar.presence_visual_enable = original_visual_enable
        caps_sidecar.presence_visual_activity = original_visual_activity


if __name__ == "__main__":
    test_ipc_encoding_and_validation()
    test_http_same_origin_and_no_store()
    print("PRESENCE_CHAT_API_OK")
