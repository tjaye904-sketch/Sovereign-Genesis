extends SceneTree

const ControllerScript = preload("res://scripts/voice_agent_controller.gd")

var test_root := ""
var runtime_dir := ""
var agent_path := ""


func _initialize() -> void:
    call_deferred("_run")


func _run() -> void:
    var temp_base := OS.get_environment("TMPDIR")
    if temp_base.is_empty():
        temp_base = "/tmp"
    test_root = temp_base.path_join("sovereign-presence-voice-controller-" + str(OS.get_process_id()))
    runtime_dir = test_root.path_join("runtime")
    agent_path = test_root.path_join("fake-voice-agent.py")

    assert(DirAccess.make_dir_recursive_absolute(runtime_dir) == OK)
    assert(FileAccess.set_unix_permissions(runtime_dir, 448) == OK)
    OS.set_environment("XDG_RUNTIME_DIR", runtime_dir)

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
    assert(controller.agent_pid == -1)
    assert(controller.agent_pid <= 1, "controller must not auto-start a process")
    assert(controller.start_agent(), "Owner start action should create the local fake process")

    assert(await _wait_for_state(controller, "LISTENING"), "agent did not publish LISTENING")
    var first_pid: int = controller.agent_pid
    assert(first_pid > 1)
    assert(not controller.start_agent(), "duplicate start must be rejected")

    assert(controller.pause_agent(), "pause request should be accepted")
    assert(await _wait_for_state(controller, "PAUSED"), "agent did not report PAUSED")
    assert(controller.agent_pid == first_pid)

    assert(controller.resume_agent(), "resume request should be accepted")
    assert(await _wait_for_state(controller, "LISTENING"), "agent did not resume LISTENING")
    assert(controller.agent_pid == first_pid)

    assert(controller.stop_agent(), "stop request should be accepted")
    assert(await _wait_for_state(controller, "OFF"), "agent process did not exit after stop")
    assert(controller.agent_pid == -1)

    # Owner can also abort startup before the agent installs signal handlers or opens capture.
    OS.set_environment("SOVEREIGN_FAKE_STARTUP_DELAY", "1.0")
    assert(controller.start_agent(), "a second explicit start should be accepted after confirmed exit")
    assert(await _wait_for_state(controller, "STARTING"), "delayed agent did not remain in STARTING")
    assert(controller.stop_agent(), "Stop must remain available during STARTING")
    assert(await _wait_for_state(controller, "OFF"), "startup stop did not confirm child exit")
    OS.set_environment("SOVEREIGN_FAKE_STARTUP_DELAY", "")

    print("PASS: voice controller requires explicit start, tracks lifecycle, pauses, resumes, stops during startup, and confirms exit")
    _cleanup()
    quit(0)


func _wait_for_state(controller: Node, expected: String, attempts: int = 80) -> bool:
    for _index in range(attempts):
        await create_timer(0.05).timeout
        controller.refresh_status()
        if controller.agent_state == expected:
            return true
    return false


func _cleanup() -> void:
    if FileAccess.file_exists(runtime_dir.path_join("sovereign-voice-agent.status")):
        DirAccess.remove_absolute(runtime_dir.path_join("sovereign-voice-agent.status"))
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
status = runtime / "sovereign-voice-agent.status"
running = True

def publish(value):
    temporary = status.with_name(status.name + ".tmp")
    temporary.write_text(f"{os.getpid()}:{value}\\n", encoding="ascii")
    os.chmod(temporary, 0o600)
    temporary.replace(status)

if len(sys.argv) == 4 and sys.argv[1] == "--control":
    action = sys.argv[2]
    target = int(sys.argv[3])
    if action == "check":
        command = pathlib.Path(f"/proc/{target}/cmdline").read_bytes()
        expected = str(pathlib.Path(__file__).resolve()).encode()
        raise SystemExit(0 if expected in command else 2)
    signals = {"pause": signal.SIGUSR1, "resume": signal.SIGUSR2, "stop": signal.SIGTERM}
    if action not in signals:
        raise SystemExit(2)
    os.kill(target, signals[action])
    raise SystemExit(0)

startup_delay = float(os.environ.get("SOVEREIGN_FAKE_STARTUP_DELAY", "0") or "0")
if startup_delay > 0:
    time.sleep(startup_delay)

def pause(_signum, _frame):
    publish("PAUSED")

def resume(_signum, _frame):
    publish("LISTENING")

def stop(_signum, _frame):
    global running
    publish("STOPPED")
    running = False

signal.signal(signal.SIGUSR1, pause)
signal.signal(signal.SIGUSR2, resume)
signal.signal(signal.SIGTERM, stop)
publish("LISTENING")
while running:
    time.sleep(0.02)
publish("STOPPED")
""";
