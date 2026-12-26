extends SceneTree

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
    test_root = temp_base.path_join("sovereign-presence-visual-ui-" + str(OS.get_process_id()))
    runtime_dir = test_root.path_join("runtime")
    agent_path = test_root.path_join("fake-visual-agent.py")

    assert(DirAccess.make_dir_recursive_absolute(runtime_dir) == OK)
    assert(FileAccess.set_unix_permissions(runtime_dir, 448) == OK)
    OS.set_environment("XDG_RUNTIME_DIR", runtime_dir)
    OS.set_environment("SOVEREIGN_VISUAL_ACTIVITY_AGENT_BIN", agent_path)
    OS.set_environment("SOVEREIGN_OWNER_FACE_CREDENTIAL_ID", "owner-face-primary")
    OS.set_environment("SOVEREIGN_FACE_THRESHOLD_QUALIFIED", "1")

    var fake_agent := FileAccess.open(agent_path, FileAccess.WRITE)
    assert(fake_agent != null)
    fake_agent.store_string(FAKE_AGENT_SOURCE)
    fake_agent.close()
    assert(FileAccess.set_unix_permissions(agent_path, 493) == OK)

    presence = load("res://scenes/presence.tscn").instantiate()
    root.add_child(presence)
    await process_frame
    while not presence.window_ready:
        await process_frame

    assert(presence.visual_controller.agent_state == "OFF")
    assert(presence.visual_controller.agent_pid == -1)
    assert(presence.visual_primary_button.text == "Verify Owner & Start")
    assert(presence.visual_stop_button.disabled, "Stop Camera must be disabled while capture is off")

    var visual_rect := Rect2(presence.visual_panel.position, presence.visual_panel.size)
    var hit_rect := Rect2(presence.avatar_hit.position, presence.avatar_hit.size)
    assert(hit_rect.encloses(visual_rect), "visual controls must remain inside the avatar's interactive contour")
    var synthetic := Image.create(720, 960, false, Image.FORMAT_RGBA8)
    synthetic.fill(Color(0, 0, 0, 0))
    synthetic.fill_rect(Rect2i(300, 220, 120, 520), Color(1, 1, 1, 1))
    var interactive_rects: Array[Rect2] = [
        Rect2(presence.voice_panel.position, presence.voice_panel.size),
        visual_rect,
    ]
    var passthrough: PackedVector2Array = presence.build_alpha_passthrough_polygon(
        synthetic, Rect2i(hit_rect.position, hit_rect.size), 2, 2, 0.08, interactive_rects)
    assert(Geometry2D.is_point_in_polygon(visual_rect.get_center(), passthrough),
        "visual controls must remain inside the click-through capture region")
    assert(Geometry2D.is_point_in_polygon(presence.voice_panel.position + presence.voice_panel.size / 2.0, passthrough),
        "voice controls must remain inside the click-through capture region")

    presence._on_visual_primary_pressed()
    assert(await _wait_for_visual_state("ACTIVE"), "Start Visual Presence did not reach ACTIVE")
    assert(presence.visual_primary_button.text == "Owner Session Active")
    assert(not presence.visual_stop_button.disabled)
    assert(presence.visual_stop_button.text == "Stop Presence")

    # Window close must stop the camera helper and wait for its process exit.
    presence._notification(Node.NOTIFICATION_WM_CLOSE_REQUEST)
    assert(presence.close_requested, "window-close request must enter the shared helper shutdown handshake")
    assert(presence.visual_controller.agent_state == "STOPPING")
    assert(presence.is_inside_tree(), "Presence must remain open until the camera helper exits")

    print("PASS: visual controls require explicit start, show live state, expose stop, and close waits for camera-helper exit")
    await create_timer(0.4).timeout
    _cleanup()
    quit(0)


func _wait_for_visual_state(expected: String, attempts: int = 100) -> bool:
    for _index in range(attempts):
        await create_timer(0.05).timeout
        presence.visual_controller.refresh_status()
        presence._refresh_visual_controls()
        if presence.visual_controller.agent_state == expected:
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

def publish(value):
    temporary = status.with_name(status.name + ".tmp")
    temporary.write_text(f"{os.getpid()}:1:{value}\\n", encoding="ascii")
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
    if action == "check":
        command = pathlib.Path(f"/proc/{target}/cmdline").read_bytes()
        expected = str(pathlib.Path(__file__).resolve()).encode()
        raise SystemExit(0 if expected in command else 2)
    if action == "stop":
        os.kill(target, signal.SIGTERM)
        raise SystemExit(0)
    raise SystemExit(2)

publish("STARTING")
time.sleep(0.1)
publish("CAMERA_PERMISSION_REQUESTED")
publish("PERMISSION_GRANTED")
publish("ACTIVE")
while running:
    time.sleep(0.02)
publish("STOPPED")
"""
