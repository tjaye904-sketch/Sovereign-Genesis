extends Resource
class_name SovereignAvatarProfile

@export_group("Procedural appearance")
@export var body_color := Color(0.075, 0.12, 0.18, 1.0)
@export var accent_color := Color(0.12, 0.88, 0.82, 1.0)
@export var face_color := Color(0.16, 0.23, 0.31, 1.0)
@export var joint_color := Color(0.19, 0.27, 0.34, 1.0)
@export_range(0.0, 1.0, 0.01) var body_metallic := 0.72
@export_range(0.0, 1.0, 0.01) var body_roughness := 0.28
@export_range(0.0, 1.0, 0.01) var accent_metallic := 0.35
@export_range(0.0, 1.0, 0.01) var accent_roughness := 0.22
@export var avatar_scale := Vector3.ONE

@export_group("Replaceable model")
@export var model_scene: PackedScene
@export var animation_player_path := NodePath("AnimationPlayer")
@export_range(0.0, 1.0, 0.01) var animation_crossfade := 0.15
@export var state_animations: Dictionary = {
    "idle": "Idle",
    "listening": "Listening",
    "thinking": "Thinking",
    "responding": "Responding",
    "curious": "Curious",
    "offline": "Offline",
}
