# Avatar appearance editor and local persistence regression.
extends SceneTree

var presence: Node3D
var config_path := ""

func _initialize() -> void:
    call_deferred("_run")

func _run() -> void:
    config_path = ProjectSettings.globalize_path("user://avatar_profile.cfg")
    if FileAccess.file_exists(config_path):
        DirAccess.remove_absolute(config_path)

    presence = load("res://scenes/presence.tscn").instantiate()
    root.add_child(presence)
    await process_frame
    while not presence.window_ready:
        await process_frame

    assert(not presence.appearance_panel.visible, "appearance panel must remain hidden until explicitly opened")
    var original_body: Color = presence.avatar.profile.body_color
    presence.appearance_body_input.text = "GG0000"
    assert(not presence._apply_appearance_inputs(), "invalid hex colors must be rejected")
    assert(presence.avatar.profile.body_color.is_equal_approx(original_body), "invalid input must not partially mutate the profile")

    presence.appearance_body_input.text = "#663311"
    presence.appearance_accent_input.text = "33CCAA"
    presence.appearance_face_input.text = "8899AA"
    presence.appearance_joint_input.text = "445566"
    presence.appearance_scale_slider.value = 1.2
    assert(presence._apply_appearance_inputs(), "valid appearance values must apply")
    assert(presence.avatar.body_material.albedo_color.is_equal_approx(Color("#663311")), "body color must update live")
    assert(presence.avatar.accent_material.albedo_color.is_equal_approx(Color("#33CCAA")), "accent color must update live")
    assert(presence.avatar.scale.is_equal_approx(Vector3.ONE * 1.2), "avatar scale must update live")

    var shortcut := InputEventKey.new()
    shortcut.pressed = true
    shortcut.keycode = KEY_F7
    presence._input(shortcut)
    assert(presence.appearance_panel.visible, "F7 must open the appearance panel")
    assert(not presence.chat_panel.visible, "appearance and conversation panels must not overlap")
    assert(presence.visual_controller.agent_state not in ["ACTIVE", "STARTING", "STOPPING"], "appearance controls must not activate visual presence")
    assert(presence.voice_controller.agent_state not in ["ACTIVE", "LISTENING", "PAUSED", "STARTING", "RESUMING"], "appearance controls must not activate voice capture")
    var appearance_content := presence.appearance_panel.get_child(0) as Control
    assert(appearance_content.get_combined_minimum_size().y <= presence.appearance_panel.size.y,
            "appearance controls must fit inside their panel")
    var escape := InputEventKey.new()
    escape.pressed = true
    escape.keycode = KEY_ESCAPE
    presence._input(escape)
    assert(not presence.appearance_panel.visible, "Escape must close the appearance panel")

    presence._save_avatar_preferences()
    assert(FileAccess.file_exists(config_path), "Save must create a local user profile file")
    var restored := load("res://profiles/default_avatar_profile.tres").duplicate(true) as SovereignAvatarProfile
    presence._load_avatar_preferences(restored)
    assert(restored.body_color.is_equal_approx(Color("#663311")), "saved body color must reload")
    assert(restored.accent_color.is_equal_approx(Color("#33CCAA")), "saved accent color must reload")
    assert(restored.avatar_scale.is_equal_approx(Vector3.ONE * 1.2), "saved scale must reload")

    var model_root := Node3D.new()
    var animation_player := AnimationPlayer.new()
    animation_player.name = "AnimationPlayer"
    var library := AnimationLibrary.new()
    for clip_name in ["Idle", "Listening", "Thinking", "Responding", "Curious", "Offline"]:
        var animation := Animation.new()
        animation.length = 1.0
        library.add_animation(clip_name, animation)
    animation_player.add_animation_library("", library)
    model_root.add_child(animation_player)
    animation_player.owner = model_root
    var model_scene := PackedScene.new()
    assert(model_scene.pack(model_root) == OK, "animation model fixture must pack")
    model_root.free()
    var model_profile: SovereignAvatarProfile = presence.avatar.profile.duplicate(true)
    model_profile.model_scene = model_scene
    model_profile.animation_player_path = NodePath("AnimationPlayer")
    model_profile.state_animations["offline"] = "MissingDefaultClip"
    presence._replace_avatar_instance(model_profile)
    presence._sync_appearance_inputs()
    assert(presence.avatar.get_available_animations().has("Listening"), "replacement animation clips must be listed")
    assert(presence.appearance_animation_fields["listening"].editable, "animation map fields must be enabled for an animated model")
    assert(presence.appearance_animation_fields["offline"].text.is_empty(), "unavailable profile clips must be cleared from the editor until remapped")
    assert(not presence.appearance_body_input.editable, "replacement model materials must remain scene-owned")

    presence.appearance_animation_fields["listening"].text = "Listening"
    presence.appearance_animation_fields["responding"].text = "MissingClip"
    assert(not presence._apply_appearance_inputs(), "unknown animation clips must be rejected")
    assert(model_profile.state_animations["responding"] == "Responding", "invalid map input must not partially mutate the profile")
    presence.appearance_animation_fields["responding"].text = "Responding"
    assert(presence._apply_appearance_inputs(), "valid animation map must apply")
    assert(model_profile.state_animations["listening"] == "Listening", "listening state must map to the selected clip")
    assert(model_profile.state_animations["responding"] == "Responding", "responding state must map to the selected clip")
    assert(model_profile.state_animations["offline"].is_empty(), "blank mapping must disable that state animation")
    presence.avatar.set_presence_state("listening")
    assert(presence.avatar.model_animation_player.current_animation == "Listening", "mapped state must play its selected clip")
    presence.avatar.set_presence_state("offline")
    assert(presence.avatar.model_animation_player.current_animation.is_empty(), "blank state mapping must stop the previous clip")
    presence._save_avatar_preferences()
    var restored_map := load("res://profiles/default_avatar_profile.tres").duplicate(true) as SovereignAvatarProfile
    presence._load_avatar_preferences(restored_map)
    assert(restored_map.state_animations["listening"] == "Listening", "animation mapping must persist locally")
    assert(restored_map.state_animations["responding"] == "Responding", "animation mapping must reload")
    assert(restored_map.state_animations["offline"].is_empty(), "disabled state mapping must persist locally")

    presence._reset_avatar_preferences()
    assert(presence.avatar.profile.body_color.is_equal_approx(presence.DEFAULT_AVATAR_PROFILE.body_color), "Reset must restore the default palette")
    assert(presence.avatar.model_root == null, "Reset must restore the procedural avatar")
    var reset_profile := load("res://profiles/default_avatar_profile.tres").duplicate(true) as SovereignAvatarProfile
    presence._load_avatar_preferences(reset_profile)
    assert(reset_profile.body_color.is_equal_approx(presence.DEFAULT_AVATAR_PROFILE.body_color), "Reset must persist default preferences")
    assert(reset_profile.state_animations["listening"] == "Listening", "Reset must persist the default animation map")

    print("PASS: appearance editor, local persistence, replacement model animation-map editing, and reset")
    presence.queue_free()
    await process_frame
    if FileAccess.file_exists(config_path):
        DirAccess.remove_absolute(config_path)
    quit(0)
