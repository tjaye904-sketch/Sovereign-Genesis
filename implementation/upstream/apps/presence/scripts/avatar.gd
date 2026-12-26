extends Node3D
class_name SovereignAvatar

const DEFAULT_PROFILE: SovereignAvatarProfile = preload("res://profiles/default_avatar_profile.tres")

@export var profile: SovereignAvatarProfile
var presence_state := "idle"
var model_root: Node3D
var model_animation_player: AnimationPlayer
var elapsed := 0.0
var torso: Node3D
var head: Node3D
var left_arm: Node3D
var right_arm: Node3D
var left_eye: Node3D
var right_eye: Node3D
var halo: Node3D
var mouth: MeshInstance3D
var body_material: StandardMaterial3D
var accent_material: StandardMaterial3D
var face_material: StandardMaterial3D
var joint_material: StandardMaterial3D

func _ready() -> void:
    if profile == null:
        profile = DEFAULT_PROFILE
    scale = profile.avatar_scale
    if profile.model_scene != null:
        _build_replacement_model()
    else:
        _build_avatar()

func set_presence_state(next_state: String) -> void:
    if next_state not in ["idle", "listening", "thinking", "responding", "curious", "offline"]:
        return
    if presence_state == next_state:
        return
    presence_state = next_state
    if model_animation_player != null:
        _play_replacement_animation(next_state)

func _build_replacement_model() -> void:
    var instance := profile.model_scene.instantiate()
    if not (instance is Node3D):
        push_warning("Avatar profile model_scene must instantiate a Node3D root; using the procedural fallback")
        instance.free()
        profile.model_scene = null
        _build_avatar()
        return
    model_root = instance as Node3D
    model_root.name = "ReplacementAvatarModel"
    add_child(model_root)
    model_animation_player = model_root.get_node_or_null(profile.animation_player_path) as AnimationPlayer
    if model_animation_player == null:
        var animation_players := model_root.find_children("*", "AnimationPlayer", true, false)
        if not animation_players.is_empty():
            model_animation_player = animation_players[0] as AnimationPlayer
    if model_animation_player != null:
        _play_replacement_animation(presence_state)

func get_available_animations() -> PackedStringArray:
    if model_animation_player == null:
        return PackedStringArray()
    return model_animation_player.get_animation_list()

func _play_replacement_animation(state: String) -> void:
    if model_animation_player == null:
        return
    var animation_name := str(profile.state_animations.get(state, ""))
    if animation_name.is_empty() or not model_animation_player.has_animation(animation_name):
        model_animation_player.stop()
        return
    model_animation_player.play(animation_name, profile.animation_crossfade)

func apply_profile(next_profile: SovereignAvatarProfile) -> void:
    if next_profile == null:
        return
    profile = next_profile
    scale = profile.avatar_scale
    if model_root != null:
        _play_replacement_animation(presence_state)
        return
    if body_material != null:
        body_material.albedo_color = profile.body_color
        body_material.metallic = profile.body_metallic
        body_material.roughness = profile.body_roughness
    if accent_material != null:
        accent_material.albedo_color = profile.accent_color
        accent_material.emission = profile.accent_color
        accent_material.metallic = profile.accent_metallic
        accent_material.roughness = profile.accent_roughness
    if face_material != null:
        face_material.albedo_color = profile.face_color
    if joint_material != null:
        joint_material.albedo_color = profile.joint_color

func _make_material(color: Color, metallic_value: float, roughness_value: float, emissive: bool = false) -> StandardMaterial3D:
    var material := StandardMaterial3D.new()
    material.albedo_color = color
    material.metallic = metallic_value
    material.roughness = roughness_value
    if emissive:
        material.emission_enabled = true
        material.emission = color
        material.emission_energy_multiplier = 1.4
    return material

func _add_capsule(parent: Node3D, radius: float, height: float, position: Vector3, material: Material) -> MeshInstance3D:
    var mesh := CapsuleMesh.new()
    mesh.radius = radius
    mesh.height = height
    var instance := MeshInstance3D.new()
    instance.mesh = mesh
    instance.position = position
    instance.material_override = material
    parent.add_child(instance)
    return instance

func _add_sphere(parent: Node3D, radius: float, position: Vector3, scale_value: Vector3, material: Material) -> MeshInstance3D:
    var mesh := SphereMesh.new()
    mesh.radius = radius
    mesh.height = radius * 2.0
    var instance := MeshInstance3D.new()
    instance.mesh = mesh
    instance.position = position
    instance.scale = scale_value
    instance.material_override = material
    parent.add_child(instance)
    return instance

func _build_avatar() -> void:
    body_material = _make_material(profile.body_color, profile.body_metallic, profile.body_roughness)
    accent_material = _make_material(profile.accent_color, profile.accent_metallic, profile.accent_roughness, true)
    face_material = _make_material(profile.face_color, 0.5, 0.3)
    joint_material = _make_material(profile.joint_color, 0.68, 0.3)

    torso = Node3D.new()
    torso.position.y = 1.12
    add_child(torso)
    _add_capsule(torso, 0.29, 0.88, Vector3(0, 0, 0), body_material)
    _add_sphere(torso, 0.24, Vector3(0, -0.42, 0), Vector3(1.0, 0.72, 0.8), body_material)

    _add_capsule(self, 0.105, 0.22, Vector3(0, 1.66, 0), joint_material)

    head = Node3D.new()
    head.position = Vector3(0, 1.96, 0)
    add_child(head)
    _add_sphere(head, 0.255, Vector3.ZERO, Vector3(0.94, 1.08, 0.86), face_material)
    _add_sphere(head, 0.265, Vector3(0, 0.055, -0.045), Vector3(0.98, 1.08, 0.88), body_material)
    left_eye = Node3D.new()
    left_eye.position = Vector3(-0.088, 0.02, 0.218)
    head.add_child(left_eye)
    _add_sphere(left_eye, 0.033, Vector3.ZERO, Vector3(1.0, 1.0, 0.55), accent_material)
    right_eye = Node3D.new()
    right_eye.position = Vector3(0.088, 0.02, 0.218)
    head.add_child(right_eye)
    _add_sphere(right_eye, 0.033, Vector3.ZERO, Vector3(1.0, 1.0, 0.55), accent_material)

    var mouth_mesh := BoxMesh.new()
    mouth_mesh.size = Vector3(0.105, 0.014, 0.018)
    mouth = MeshInstance3D.new()
    mouth.mesh = mouth_mesh
    mouth.position = Vector3(0, -0.105, 0.235)
    mouth.material_override = accent_material
    head.add_child(mouth)

    left_arm = Node3D.new()
    left_arm.position = Vector3(-0.34, 1.38, 0)
    add_child(left_arm)
    _add_sphere(left_arm, 0.15, Vector3.ZERO, Vector3.ONE, joint_material)
    var left_upper := _add_capsule(left_arm, 0.09, 0.48, Vector3(-0.035, -0.28, 0), body_material)
    left_upper.rotation.z = -0.12
    _add_capsule(left_arm, 0.075, 0.38, Vector3(-0.08, -0.66, 0.015), joint_material)
    _add_sphere(left_arm, 0.085, Vector3(-0.08, -0.88, 0.025), Vector3.ONE, body_material)

    right_arm = Node3D.new()
    right_arm.position = Vector3(0.34, 1.38, 0)
    add_child(right_arm)
    _add_sphere(right_arm, 0.15, Vector3.ZERO, Vector3.ONE, joint_material)
    var right_upper := _add_capsule(right_arm, 0.09, 0.48, Vector3(0.035, -0.28, 0), body_material)
    right_upper.rotation.z = 0.12
    _add_capsule(right_arm, 0.075, 0.38, Vector3(0.08, -0.66, 0.015), joint_material)
    _add_sphere(right_arm, 0.085, Vector3(0.08, -0.88, 0.025), Vector3.ONE, body_material)

    _add_capsule(self, 0.125, 0.78, Vector3(-0.145, 0.25, 0), body_material)
    _add_capsule(self, 0.125, 0.78, Vector3(0.145, 0.25, 0), body_material)
    _add_sphere(self, 0.12, Vector3(-0.145, -0.17, 0.055), Vector3(1.2, 0.45, 1.8), joint_material)
    _add_sphere(self, 0.12, Vector3(0.145, -0.17, 0.055), Vector3(1.2, 0.45, 1.8), joint_material)

    halo = Node3D.new()
    halo.position = Vector3(0, 2.36, 0)
    add_child(halo)
    var ring_mesh := TorusMesh.new()
    ring_mesh.inner_radius = 0.31
    ring_mesh.outer_radius = 0.34
    var ring := MeshInstance3D.new()
    ring.mesh = ring_mesh
    ring.rotation_degrees.x = 90
    ring.material_override = accent_material
    halo.add_child(ring)

func _process(delta: float) -> void:
    elapsed += delta
    if model_root != null or torso == null:
        return

    var breath := sin(elapsed * 1.45) * 0.014
    torso.scale.y = 1.0 + breath
    head.rotation.z = sin(elapsed * 0.42) * 0.018
    left_arm.rotation.z = sin(elapsed * 0.8) * 0.025
    right_arm.rotation.z = -sin(elapsed * 0.8) * 0.025
    halo.scale = Vector3.ONE * (1.0 + sin(elapsed * 1.1) * 0.025)

    # Re-establish the neutral presentation baseline before applying the
    # current state. Without this reset, transient effects from a prior state
    # (offline dimming or speaking mouth motion) leaked into later states.
    head.rotation.x = lerp(head.rotation.x, 0.0, delta * 2.0)
    mouth.scale.x = lerp(mouth.scale.x, 1.0, delta * 4.0)
    body_material.albedo_color = profile.body_color
    accent_material.emission_energy_multiplier = 1.4

    match presence_state:
        "listening":
            head.rotation.z += 0.045
            head.rotation.x = lerp(head.rotation.x, -0.025, delta * 2.0)
        "thinking":
            head.rotation.x = lerp(head.rotation.x, -0.11, delta * 2.0)
            halo.scale = Vector3.ONE * (1.0 + sin(elapsed * 2.4) * 0.07)
        "responding":
            head.rotation.x = lerp(head.rotation.x, 0.015, delta * 2.0)
            mouth.scale.x = 0.85 + abs(sin(elapsed * 8.0)) * 0.45
        "curious":
            head.rotation.z += sin(elapsed * 1.8) * 0.09
            halo.scale = Vector3.ONE * (1.0 + sin(elapsed * 3.0) * 0.1)
        "offline":
            body_material.albedo_color = Color(0.07, 0.085, 0.1, 1.0)
            accent_material.emission_energy_multiplier = 0.18

    var blink := fposmod(elapsed, 5.1) > 4.98
    left_eye.scale.y = 0.12 if blink else 1.0
    right_eye.scale.y = 0.12 if blink else 1.0
