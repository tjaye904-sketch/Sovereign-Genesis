#!/usr/bin/env python3
"""Exercise Mission Control API contracts against an isolated daemon IPC stub."""
from __future__ import annotations

import json
import os
from pathlib import Path
import socket
import sys
import tempfile
import threading


def run(mode: str) -> int:
    if mode not in {"federation", "workspace"}:
        raise SystemExit("usage: mission_control_api_contract_smoke_test.py federation|workspace")
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "mission_control"))
    import capability_api as api

    with tempfile.TemporaryDirectory(prefix="sovereign-mc-api-") as temporary:
        socket_path = str(Path(temporary) / "mission-control.sock")
        response = (
            {"ok": True, "nodes": []}
            if mode == "federation"
            else {
                "ok": True,
                "count": 16,
                "workspace_model": "on_demand_isolated_execution_contexts",
                "permanent_federation_required": False,
                "profiles_are_templates": True,
            }
        )
        listener = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        listener.bind(socket_path)
        listener.listen(1)
        listener.settimeout(5)
        requests: list[str] = []

        def serve() -> None:
            try:
                connection, _ = listener.accept()
                with connection:
                    payload = bytearray()
                    while b"\n" not in payload and len(payload) <= 4096:
                        chunk = connection.recv(1024)
                        if not chunk:
                            break
                        payload.extend(chunk)
                    requests.append(bytes(payload).split(b"\n", 1)[0].decode("ascii"))
                    connection.sendall(json.dumps(response, separators=(",", ":")).encode() + b"\n")
            finally:
                listener.close()

        worker = threading.Thread(target=serve, daemon=True)
        worker.start()
        os.environ["SOVEREIGN_MISSION_CONTROL_SOCKET"] = socket_path
        if mode == "federation":
            status = api.federation_status()
            pending = api.list_pending_decisions()
            assert status.get("ok") is True, status
            assert pending.get("ok") is False
            assert pending.get("error") == "authenticated_owner_session_required"
            assert requests == ["federation-status"], requests
            print("mc_fed_gov_ok")
        else:
            catalog = api.workspace_catalog()
            assert catalog.get("ok") is True, catalog
            assert catalog.get("count") == 16, catalog
            assert catalog.get("permanent_federation_required") is False, catalog
            assert catalog.get("workspace_model") == "on_demand_isolated_execution_contexts", catalog
            ui = (Path(__file__).resolve().parents[2] / "tools" / "mission_control" / "ui.html").read_text()
            assert "Unified Capability Domains" in ui
            assert "Plug-and-Play Federation" not in ui
            assert requests == ["workspace-catalog"], requests
            print("MC_UNIFIED_CAPABILITY_UI_OK")
        worker.join(timeout=5)
        assert not worker.is_alive(), "daemon IPC stub did not finish"
    return 0


if __name__ == "__main__":
    raise SystemExit(run(sys.argv[1] if len(sys.argv) == 2 else ""))
