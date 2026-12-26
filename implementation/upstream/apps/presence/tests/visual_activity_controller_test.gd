extends SceneTree

const ControllerScript = preload("res://scripts/visual_activity_controller.gd")

var test_root := ""
var runtime_dir := ""
var agent_path := ""


func _initialize() -> void:
    call_deferred("_run")


func _run() -> void:
    var temp_base := OS.get_environment("TMPDIR")
    if temp_base.is_empty():
        temp_base = "/tmp"
    test_root = temp_base.path_join("sovereign-presence-visual-controller-" + str(OS.get_process_id()))
    runtime_dir = test_root.path_join("runtime")
    agent_path = test_root.path_join("fake-visual-agent.py")

    assert(DirAccess.make_dir_recursive_absolute(runtime_dir) == OK)
    assert(FileAccess.set_unix_permissions(runtime_dir, 448) == OK)
    OS.set_environment("XDG_RUNTIME_DIR", runtime_dir)
    OS.set_environment("SOVEREIGN_VISUAL_ACTIVITY_AGENT_BIN", "")
    OS.set_environment("SOVEREIGN_OWNER_FACE_CREDENTIAL_ID", "owner-face-primary")
    OS.set_environment("SOVEREIGN_FACE_THRESHOLD_QUALIFIED", "1")
    var unavailable_controller = ControllerScript.new()
    root.add_child(unavailable_controller)
    await process_frame
    assert(unavailable_controller.agent_state == "UNAVAILABLE")
    assert(not unavailable_controller.is_available())
    assert(unavailable_controller.agent_pid <= 1)
    unavailable_controller.queue_free()
    await process_frame

    var fake_agent := FileAccess.open(agent_path, FileAccess.WRITE)
    assert(fake_agent != null)
    fake_agent.store_string(FAKE_AGENT_SOURCE)
    fake_agent.close()
    assert(FileAccess.set_unix_permissions(agent_path, 493) == OK)

    var controller = ControllerScript.new()
    root.add_child(controller)
    await process_frame
    controller.configure_for_test(agent_path, runtime_dir)

    assert(controller.agent_state == "OFF")
    assert(controller.owner_face_credential_id == "owner-face-primary")
    assert(controller.agent_pid == -1)
    assert(controller.agent_pid <= 1, "visual presence must never auto-start")
    assert(controller.start_agent(), "explicit Owner start should create the local fake process")
    await create_timer(0.1).timeout
    var helper_args_path := runtime_dir.path_join("helper-args")
    assert(FileAccess.get_file_as_string(helper_args_path) == "--owner-face-presence owner-face-primary",
        "Presence must launch the owner-gated helper with the configured credential ID")
    assert(await _wait_for_state(controller, "OWNER_FACE_VERIFICATION_ACTIVE"), "helper did not publish the face-verification prompt")
    assert(controller.agent_message == "Turn your head to the left.", "pose prompt must be visible in Presence")
    assert(await _wait_for_state(controller, "ACTIVE"), "helper did not publish ACTIVE")
    var first_pid: int = controller.agent_pid
    assert(first_pid > 1)
    assert(not controller.start_agent(), "duplicate visual-presence start must be rejected")

    assert(controller.stop_agent(), "stop request should be accepted")
    assert(await _wait_for_state(controller, "OFF"), "helper did not confirm camera shutdown and exit")
    assert(controller.agent_pid == -1)

    # The helper publishes STARTING before its simulated delay, so stop remains
    # available before portal permission or capture begins.
    OS.set_environment("SOVEREIGN_FAKE_STARTUP_DELAY", "1.0")
    assert(controller.start_agent(), "a second explicit start should be accepted after confirmed exit")
    assert(await _wait_for_state(controller, "STARTING"), "delayed helper did not remain in STARTING")
    assert(controller.stop_agent(), "Stop must remain available during startup")
    assert(await _wait_for_state(controller, "OFF"), "startup stop did not confirm helper exit")
    OS.set_environment("SOVEREIGN_FAKE_STARTUP_DELAY", "")

    # A newly spawned process may not have published its private status file
    # yet. The controller must retain the child PID and queue stop until the
    # helper becomes controllable, rather than losing the process reference.
    OS.set_environment("SOVEREIGN_FAKE_STATUS_DELAY", "0.3")
    assert(controller.start_agent(), "start should be accepted before the helper publishes status")
    var unpublished_pid: int = controller.agent_pid
    assert(unpublished_pid > 1)
    await create_timer(0.05).timeout
    controller.refresh_status()
    assert(controller.agent_pid == unpublished_pid, "missing startup status must not orphan a live helper")
    assert(controller.agent_state == "STARTING")
    assert(controller.stop_agent(), "stop should queue while the helper is publishing its status")
    assert(await _wait_for_state(controller, "OFF"), "queued startup stop did not confirm helper exit")
    OS.set_environment("SOVEREIGN_FAKE_STATUS_DELAY", "")

    print("PASS: visual-presence controller requires explicit start, tracks lifecycle, rejects duplicates, and stops safely during and before startup status publication")
    _cleanup()
    quit(0)


func _wait_for_state(controller: Node, expected: String, attempts: int = 100) -> bool:
    for _index in range(attempts):
        await create_timer(0.05).timeout
        controller.refresh_status()
        if controller.agent_state == expected:
            return true
    return false


func _cleanup() -> void:
    var status_path := runtime_dir.path_join("sovereign-visual-activity.status")
    if FileAccess.file_exists(status_path):
        DirAccess.remove_absolute(status_path)
    if FileAccess.file_exists(agent_path):
        DirAccess.remove_absolute(agent_path)
    if DirAccess.dir_exists_absolute(runtime_dir):
        DirAccess.remove_absolute(runtime_dir)
    if DirAccess.dir_exists_absolute(test_root):
        DirAccess.remove_absolute(test_root)


const FAKE_AGENT_SOURCE := """#!/usr/bin/env python3
import os
import pathlib
import signal
import sys
import time

runtime = pathlib.Path(os.environ["XDG_RUNTIME_DIR"])
status = runtime / "sovereign-visual-activity.status"
running = True

def publish(value, prompt=0):
    temporary = status.with_name(status.name + ".tmp")
    temporary.write_text(f"{os.getpid()}:1:{value}:{prompt}\\n", encoding="ascii")
    os.chmod(temporary, 0o600)
    temporary.replace(status)

def stop(_signum, _frame):
    global running
    publish("STOPPING")
    publish("STOPPED")
    running = False

signal.signal(signal.SIGTERM, stop)

if len(sys.argv) == 4 and sys.argv[1] == "--control":
    action = sys.argv[2]
    target = int(sys.argv[3])
    if not status.exists():
        raise SystemExit(2)
    record = status.read_text(encoding="ascii").strip().split(":")
    if len(record) < 3 or int(record[0]) != target:
        raise SystemExit(2)
    if action == "check":
        command = pathlib.Path(f"/proc/{target}/cmdline").read_bytes()
        expected = str(pathlib.Path(__file__).resolve()).encode()
        raise SystemExit(0 if expected in command else 2)
    if action == "stop":
        os.kill(target, signal.SIGTERM)
        raise SystemExit(0)
    raise SystemExit(2)

(runtime / "helper-args").write_text(" ".join(sys.argv[1:]), encoding="ascii")
status_delay = float(os.environ.get("SOVEREIGN_FAKE_STATUS_DELAY", "0") or "0")
if status_delay > 0:
    time.sleep(status_delay)
publish("STARTING")
startup_delay = float(os.environ.get("SOVEREIGN_FAKE_STARTUP_DELAY", "0") or "0")
if startup_delay > 0:
    time.sleep(startup_delay)
if running:
    publish("CAMERA_PERMISSION_REQUESTED")
    publish("OWNER_FACE_VERIFICATION_ACTIVE", 2)
    time.sleep(0.2)
    publish("OWNER_VERIFIED")
    publish("ACTIVE")
while running:
    time.sleep(0.02)
publish("STOPPED")
"""
