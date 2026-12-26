extends SceneTree

func _initialize() -> void:
    call_deferred("_run")

func _run() -> void:
    var avatar_script = load("res://scripts/avatar.gd")
    var avatar = avatar_script.new()
    root.add_child(avatar)
    await process_frame

    avatar.set_presence_state("offline")
    avatar._process(0.1)
    assert(avatar.body_material.albedo_color.is_equal_approx(Color(0.07, 0.085, 0.1, 1.0)), "offline state must dim the body")
    assert(is_equal_approx(avatar.accent_material.emission_energy_multiplier, 0.18), "offline state must dim the accent")

    avatar.set_presence_state("listening")
    avatar._process(0.1)
    assert(avatar.body_material.albedo_color.is_equal_approx(Color(0.075, 0.12, 0.18, 1.0)), "listening must restore the neutral body palette")
    assert(is_equal_approx(avatar.accent_material.emission_energy_multiplier, 1.4), "listening must restore accent emission")

    avatar.set_presence_state("responding")
    avatar._process(0.2)
    assert(not is_equal_approx(avatar.mouth.scale.x, 1.0), "responding state must animate the mouth")

    avatar.set_presence_state("thinking")
    for _step in range(12):
        avatar._process(0.1)
    assert(absf(avatar.mouth.scale.x - 1.0) < 0.01, "thinking must clear the speaking mouth animation")

    avatar.set_presence_state("offline")
    avatar._process(0.1)
    avatar.set_presence_state("curious")
    avatar._process(0.1)
    assert(avatar.body_material.albedo_color.is_equal_approx(Color(0.075, 0.12, 0.18, 1.0)), "curious must restore the neutral body palette")
    assert(is_equal_approx(avatar.accent_material.emission_energy_multiplier, 1.4), "curious must restore accent emission")

    var custom_profile = load("res://profiles/default_avatar_profile.tres").duplicate(true)
    custom_profile.body_color = Color(0.35, 0.12, 0.08, 1.0)
    custom_profile.accent_color = Color(0.95, 0.45, 0.12, 1.0)
    custom_profile.avatar_scale = Vector3(0.9, 1.1, 0.9)
    var profiled_avatar = avatar_script.new()
    profiled_avatar.profile = custom_profile
    root.add_child(profiled_avatar)
    await process_frame
    assert(profiled_avatar.body_material.albedo_color.is_equal_approx(custom_profile.body_color),
            "procedural avatar must use the selected profile body color")
    assert(profiled_avatar.accent_material.albedo_color.is_equal_approx(custom_profile.accent_color),
            "procedural avatar must use the selected profile accent color")
    assert(profiled_avatar.scale.is_equal_approx(custom_profile.avatar_scale),
            "profile scale must be applied to the avatar root")

    var replacement_root := Node3D.new()
    var animation_player := AnimationPlayer.new()
    animation_player.name = "AnimationPlayer"
    var library := AnimationLibrary.new()
    for animation_name in ["Idle", "Listening", "Thinking", "Responding", "Curious", "Offline"]:
        var animation := Animation.new()
        animation.length = 1.0
        library.add_animation(animation_name, animation)
    animation_player.add_animation_library("", library)
    var rig := Node3D.new()
    rig.name = "Rig"
    replacement_root.add_child(rig)
    rig.owner = replacement_root
    rig.add_child(animation_player)
    animation_player.owner = replacement_root
    var replacement_scene := PackedScene.new()
    assert(replacement_scene.pack(replacement_root) == OK,
            "replacement avatar test scene must pack")
    custom_profile.model_scene = replacement_scene
    custom_profile.animation_player_path = NodePath("MissingAnimationPlayer")
    var replacement_avatar = avatar_script.new()
    replacement_avatar.profile = custom_profile
    root.add_child(replacement_avatar)
    await process_frame
    assert(replacement_avatar.model_root != null,
            "profile must instantiate a replaceable 3D model scene")
    assert(replacement_avatar.model_animation_player != null,
            "replacement model animation player must be discovered")
    replacement_avatar.set_presence_state("listening")
    assert(replacement_avatar.model_animation_player.current_animation == "Listening",
            "replacement model must map Presence state to its animation library")
    replacement_avatar.set_presence_state("offline")
    assert(replacement_avatar.model_animation_player.current_animation == "Offline",
            "replacement model must map offline state to its animation library")

    avatar.queue_free()
    profiled_avatar.queue_free()
    replacement_avatar.queue_free()
    replacement_root.free()

    var invalid_root := Node.new()
    var invalid_scene := PackedScene.new()
    assert(invalid_scene.pack(invalid_root) == OK, "invalid model fixture must pack")
    var invalid_profile = load("res://profiles/default_avatar_profile.tres").duplicate(true)
    invalid_profile.model_scene = invalid_scene
    var fallback_avatar = avatar_script.new()
    fallback_avatar.profile = invalid_profile
    root.add_child(fallback_avatar)
    await process_frame
    assert(fallback_avatar.torso != null, "invalid replacement model must fall back to the procedural avatar")
    assert(fallback_avatar.profile.model_scene == null, "invalid model reference must be cleared from the runtime profile")
    fallback_avatar.queue_free()
    invalid_root.free()
    await process_frame
    print("PASS: avatar states, appearance profiles, replaceable models, and safe fallback")
    quit(0)
