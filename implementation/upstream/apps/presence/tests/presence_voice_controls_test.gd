extends SceneTree

const VoiceControllerScript = preload("res://scripts/voice_agent_controller.gd")

var test_root := ""
var runtime_dir := ""
var agent_path := ""
var presence: Node3D


func _initialize() -> void:
    call_deferred("_run")


func _run() -> void:
    var temp_base := OS.get_environment("TMPDIR")
    if temp_base.is_empty():
        temp_base = "/tmp"
    test_root = temp_base.path_join("sovereign-presence-voice-ui-" + str(OS.get_process_id()))
    runtime_dir = test_root.path_join("runtime")
    agent_path = test_root.path_join("fake-voice-agent.py")

    assert(DirAccess.make_dir_recursive_absolute(runtime_dir) == OK)
    assert(FileAccess.set_unix_permissions(runtime_dir, 448) == OK)
    OS.set_environment("XDG_RUNTIME_DIR", runtime_dir)
    OS.set_environment("SOVEREIGN_VOICE_AGENT_BIN", "")
    var unavailable_controller = VoiceControllerScript.new()
    root.add_child(unavailable_controller)
    await process_frame
    assert(unavailable_controller.agent_state == "UNAVAILABLE")
    assert(not unavailable_controller.is_available())
    unavailable_controller.queue_free()
    await process_frame

    OS.set_environment("SOVEREIGN_VOICE_AGENT_BIN", agent_path)
    var fake_agent := FileAccess.open(agent_path, FileAccess.WRITE)
    assert(fake_agent != null)
    fake_agent.store_string(FAKE_AGENT_SOURCE)
    fake_agent.close()
    assert(FileAccess.set_unix_permissions(agent_path, 493) == OK)

    presence = load("res://scenes/presence.tscn").instantiate()
    root.add_child(presence)
    await process_frame

    assert(presence.voice_controller.agent_state == "OFF")
    assert(presence.voice_controller.agent_pid == -1)
    var panel_rect := Rect2(presence.voice_panel.position, presence.voice_panel.size)
    var hit_rect := Rect2(presence.avatar_hit.position, presence.avatar_hit.size)
    assert(hit_rect.encloses(panel_rect), "voice controls must remain inside the avatar's interactive contour")
    assert(presence.voice_primary_button.text == "Start Voice")
    assert(presence.voice_stop_button.disabled, "Stop must be disabled while capture is off")

    presence._on_voice_primary_pressed()
    assert(await _wait_for_state("LISTENING"), "Start button did not begin the fake voice agent")
    assert(presence.voice_primary_button.text == "Pause Microphone")
    assert(not presence.voice_stop_button.disabled)

    presence._on_voice_primary_pressed()
    assert(await _wait_for_state("PAUSED"), "Pause button did not stop the fake recorder")
    assert(presence.voice_primary_button.text == "Resume Voice")
    assert(presence.voice_status_label.text.contains("MICROPHONE OFF"))

    presence._on_voice_primary_pressed()
    assert(await _wait_for_state("LISTENING"), "Resume button did not restart the fake agent")
    assert(presence.voice_primary_button.text == "Pause Microphone")

    presence._notification(Node.NOTIFICATION_WM_CLOSE_REQUEST)
    assert(presence.close_requested, "window-close request must enter the stop handshake")
    assert(presence.close_stop_sent, "window-close request must send an Owner-verified stop")
    assert(presence.is_inside_tree(), "Presence must remain open until the child agent exits")

    print("PASS: Presence controls start/pause/resume and close waits for voice-agent shutdown")
    # The Presence timer calls SceneTree.quit only after its verified process check
    # reports the fake voice agent has exited.
    await create_timer(0.3).timeout
    quit(0)


func _wait_for_state(expected: String, attempts: int = 80) -> bool:
    for _index in range(attempts):
        await create_timer(0.05).timeout
        presence.voice_controller.refresh_status()
        presence._refresh_voice_controls()
        if presence.voice_controller.agent_state == expected:
            return true
    return false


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
