extends Node3D

const API_BASE := "http://127.0.0.1:8769"
const MAX_TURNS := 8

const SovereignAvatarScript = preload("res://scripts/avatar.gd")
const VoiceAgentControllerScript = preload("res://scripts/voice_agent_controller.gd")
const VisualActivityControllerScript = preload("res://scripts/visual_activity_controller.gd")
const DEFAULT_AVATAR_PROFILE: SovereignAvatarProfile = preload("res://profiles/default_avatar_profile.tres")
const AVATAR_PROFILE_CONFIG_PATH := "user://avatar_profile.cfg"
const AVATAR_MODEL_DIRECTORY := "user://avatar_models"
const MAX_AVATAR_GLB_BYTES := 50 * 1024 * 1024
const MAX_AVATAR_GLB_JSON_BYTES := 2 * 1024 * 1024
@export var avatar_profile: SovereignAvatarProfile = preload("res://profiles/default_avatar_profile.tres")
var avatar: Variant
var voice_controller: Node
var voice_panel: PanelContainer
var voice_status_label: Label
var voice_primary_button: Button
var voice_stop_button: Button
var voice_poll_timer: Timer
var visual_controller: Node
var visual_panel: PanelContainer
var visual_status_label: Label
var visual_primary_button: Button
var visual_stop_button: Button
var visual_poll_timer: Timer
var appearance_panel: PanelContainer
var appearance_body_input: LineEdit
var appearance_accent_input: LineEdit
var appearance_face_input: LineEdit
var appearance_joint_input: LineEdit
var appearance_scale_slider: HSlider
var appearance_scale_label: Label
var appearance_status_label: Label
var appearance_model_label: Label
var appearance_animation_list_label: Label
var appearance_animation_fields: Dictionary = {}
var avatar_model_file_dialog: FileDialog
var avatar_model_path := ""
var close_requested := false
var close_stop_sent := false
var api_request: HTTPRequest
var poll_timer: Timer
var response_timer: Timer
var chat_panel: PanelContainer
var output: RichTextLabel
var message_input: LineEdit
var status_label: Label
var avatar_hit: Button
var current_job_id := ""
var pending_kind := ""
var conversation: Array[Dictionary] = []
var drag_active := false
var window_ready := false
var passthrough_refresh_pending := false

func _ready() -> void:
    _configure_window()
    _build_world()
    _build_interface()
    if DisplayServer.get_name().to_lower().contains("wayland"):
        status_label.text = "Wayland-native mode: click-through is unavailable; use XWayland for full overlay behavior."
        push_warning("Godot 4.7.2 native Wayland does not implement mouse passthrough; the packaged launcher prefers XWayland when available.")
    await get_tree().process_frame
    # Headless tests do not emit frame_post_draw. They never sample the
    # viewport texture, so a bounded timer is sufficient for their layout.
    # Interactive X11/XWayland must wait for a completed GPU draw before
    # reading alpha; otherwise the first readback can be fully transparent.
    if DisplayServer.get_name().to_lower() == "headless":
        await get_tree().create_timer(0.05).timeout
    else:
        await RenderingServer.frame_post_draw
        await get_tree().create_timer(0.05).timeout
        await RenderingServer.frame_post_draw
    # Reapply viewport-relative geometry before computing the click-through
    # silhouette so interactive controls stay inside the avatar hit region.
    _layout_interface()
    # X11/XWayland alpha readback is not reliable until the first frame has
    # completed rendering. Headless and native Wayland do not use this XShape
    # path, and headless has no frame_post_draw signal to await.
    if DisplayServer.get_name().to_lower() == "x11":
        await RenderingServer.frame_post_draw
    window_ready = true
    _update_mouse_passthrough()

func _configure_window() -> void:
    var window := get_window()
    var wayland := DisplayServer.get_name().to_lower().contains("wayland")
    window.borderless = not wayland
    window.transparent = true
    window.always_on_top = true
    window.unfocusable = false
    window.size = Vector2i(720, 960)

    var screen_count := DisplayServer.get_screen_count()
    var target_screen := -1
    if not wayland and screen_count > 0:
        target_screen = 1 if screen_count > 1 else 0
        window.current_screen = target_screen
        var usable := DisplayServer.screen_get_usable_rect(target_screen)
        window.position = Vector2i(
            usable.position.x + usable.size.x - window.size.x - 20,
            usable.position.y + usable.size.y - window.size.y - 20
        )
    print("Sovereign Presence display backend: ", DisplayServer.get_name(),
        " | screens: ", screen_count,
        " | placement: ", "compositor-managed" if wayland else str(target_screen))

func _build_world() -> void:
    get_viewport().transparent_bg = true

    var environment := Environment.new()
    environment.background_mode = Environment.BG_COLOR
    environment.background_color = Color(0.0, 0.0, 0.0, 0.0)
    environment.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
    environment.ambient_light_color = Color(0.52, 0.69, 0.82, 1.0)
    environment.ambient_light_energy = 0.72
    var world := WorldEnvironment.new()
    world.environment = environment
    add_child(world)

    var camera := Camera3D.new()
    camera.position = Vector3(0.0, 1.28, 4.45)
    camera.fov = 34.0
    add_child(camera)
    camera.current = true
    camera.look_at(Vector3(0.0, 1.1, 0.0), Vector3.UP)

    var key_light := DirectionalLight3D.new()
    key_light.rotation_degrees = Vector3(-27.0, -22.0, 0.0)
    key_light.light_energy = 1.25
    add_child(key_light)

    var fill_light := OmniLight3D.new()
    fill_light.position = Vector3(-2.0, 2.6, 2.0)
    fill_light.light_energy = 0.42
    fill_light.omni_range = 5.0
    add_child(fill_light)

    avatar = SovereignAvatarScript.new()
    var selected_profile := (avatar_profile if avatar_profile != null else DEFAULT_AVATAR_PROFILE).duplicate(true) as SovereignAvatarProfile
    _load_avatar_preferences(selected_profile)
    avatar.profile = selected_profile
    avatar.name = "SovereignAvatar"
    add_child(avatar)

func _build_interface() -> void:
    var layer := CanvasLayer.new()
    add_child(layer)

    var root := Control.new()
    root.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
    layer.add_child(root)

    avatar_hit = Button.new()
    avatar_hit.flat = true
    avatar_hit.focus_mode = Control.FOCUS_NONE
    avatar_hit.mouse_filter = Control.MOUSE_FILTER_STOP
    avatar_hit.modulate = Color(1, 1, 1, 0)
    avatar_hit.position = Vector2(120, 235)
    avatar_hit.size = Vector2(480, 700)
    avatar_hit.add_theme_stylebox_override("normal", StyleBoxEmpty.new())
    avatar_hit.add_theme_stylebox_override("hover", StyleBoxEmpty.new())
    avatar_hit.add_theme_stylebox_override("pressed", StyleBoxEmpty.new())
    avatar_hit.pressed.connect(_toggle_chat)
    root.add_child(avatar_hit)

    chat_panel = PanelContainer.new()
    chat_panel.position = Vector2(12, 12)
    chat_panel.size = Vector2(696, 310)
    chat_panel.custom_minimum_size = Vector2(0, 330)
    chat_panel.visible = false
    var panel_style := StyleBoxFlat.new()
    panel_style.bg_color = Color(0.025, 0.045, 0.07, 0.94)
    panel_style.border_color = Color(0.12, 0.78, 0.73, 0.82)
    panel_style.set_border_width_all(1)
    panel_style.corner_radius_top_left = 14
    panel_style.corner_radius_top_right = 14
    panel_style.corner_radius_bottom_left = 14
    panel_style.corner_radius_bottom_right = 14
    panel_style.content_margin_left = 14
    panel_style.content_margin_right = 14
    panel_style.content_margin_top = 10
    panel_style.content_margin_bottom = 10
    chat_panel.add_theme_stylebox_override("panel", panel_style)
    root.add_child(chat_panel)

    var column := VBoxContainer.new()
    column.add_theme_constant_override("separation", 8)
    chat_panel.add_child(column)

    var header := HBoxContainer.new()
    column.add_child(header)
    var heading := Label.new()
    heading.text = "SOVEREIGN"
    heading.add_theme_color_override("font_color", Color(0.52, 0.94, 0.88))
    heading.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    header.add_child(heading)
    var appearance_button := Button.new()
    appearance_button.text = "Appearance"
    appearance_button.pressed.connect(_toggle_appearance)
    header.add_child(appearance_button)
    var close_button := Button.new()
    close_button.text = "×"
    close_button.custom_minimum_size = Vector2(36, 30)
    close_button.pressed.connect(_hide_chat)
    header.add_child(close_button)

    output = RichTextLabel.new()
    output.bbcode_enabled = false
    output.scroll_active = true
    output.fit_content = false
    output.size_flags_vertical = Control.SIZE_EXPAND_FILL
    output.custom_minimum_size = Vector2(0, 190)
    output.text = "I am here. Click the avatar or press F6 to open this conversation."
    output.add_theme_color_override("default_color", Color(0.88, 0.93, 0.97))
    column.add_child(output)

    var composer := HBoxContainer.new()
    column.add_child(composer)
    message_input = LineEdit.new()
    message_input.placeholder_text = "Talk to Sovereign…"
    message_input.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    message_input.text_submitted.connect(_on_message_submitted)
    message_input.focus_entered.connect(func() -> void: avatar.set_presence_state("listening"))
    message_input.focus_exited.connect(func() -> void:
        if pending_kind.is_empty():
            avatar.set_presence_state("idle")
    )
    composer.add_child(message_input)
    var send_button := Button.new()
    send_button.text = "Send"
    send_button.pressed.connect(_send_message)
    composer.add_child(send_button)

    status_label = Label.new()
    status_label.text = "Local Presence · conversation is not saved"
    status_label.add_theme_color_override("font_color", Color(0.58, 0.72, 0.78))
    column.add_child(status_label)

    _build_voice_controls(root)
    _build_visual_controls(root)
    _build_appearance_controls(root)

    api_request = HTTPRequest.new()
    api_request.timeout = 8.0
    api_request.request_completed.connect(_on_api_request_completed)
    add_child(api_request)

    poll_timer = Timer.new()
    poll_timer.wait_time = 0.45
    poll_timer.timeout.connect(_poll_job)
    add_child(poll_timer)

    response_timer = Timer.new()
    response_timer.one_shot = true
    response_timer.wait_time = 3.5
    response_timer.timeout.connect(func() -> void:
        if avatar != null and avatar.presence_state == "responding":
            avatar.set_presence_state("listening" if message_input.has_focus() else "idle")
    )
    add_child(response_timer)
    get_viewport().size_changed.connect(_layout_interface)
    _layout_interface()

func _layout_interface() -> void:
    var size := get_viewport().get_visible_rect().size
    if avatar_hit != null:
        avatar_hit.position = Vector2(size.x * 0.16, size.y * 0.23)
        avatar_hit.size = Vector2(size.x * 0.68, size.y * 0.73)
    if chat_panel != null:
        chat_panel.position = Vector2(12, 12)
        chat_panel.size = Vector2(maxf(0.0, size.x - 24.0), 330.0)
    if voice_panel != null:
        voice_panel.position = Vector2(size.x * 0.18, size.y * 0.64)
        voice_panel.size = Vector2(size.x * 0.64, 104.0)
    if visual_panel != null:
        visual_panel.position = Vector2(size.x * 0.18, size.y * 0.76)
        visual_panel.size = Vector2(size.x * 0.64, 132.0)
    if appearance_panel != null:
        appearance_panel.position = Vector2(12, 12)
        appearance_panel.size = Vector2(maxf(0.0, size.x - 24.0), 370.0)
    if window_ready:
        _schedule_mouse_passthrough_refresh()

func _build_voice_controls(root: Control) -> void:
    voice_controller = VoiceAgentControllerScript.new()
    voice_controller.name = "VoiceAgentController"
    voice_controller.state_changed.connect(_on_voice_state_changed)
    add_child(voice_controller)

    voice_panel = PanelContainer.new()
    voice_panel.name = "VoiceControls"
    voice_panel.position = Vector2(130, 682)
    voice_panel.size = Vector2(460, 104)
    voice_panel.custom_minimum_size = Vector2(320, 104)
    voice_panel.mouse_filter = Control.MOUSE_FILTER_STOP

    var panel_style := StyleBoxFlat.new()
    panel_style.bg_color = Color(0.018, 0.035, 0.055, 0.91)
    panel_style.border_color = Color(0.12, 0.78, 0.73, 0.92)
    panel_style.set_border_width_all(1)
    panel_style.corner_radius_top_left = 12
    panel_style.corner_radius_top_right = 12
    panel_style.corner_radius_bottom_left = 12
    panel_style.corner_radius_bottom_right = 12
    panel_style.content_margin_left = 10
    panel_style.content_margin_right = 10
    panel_style.content_margin_top = 7
    panel_style.content_margin_bottom = 7
    voice_panel.add_theme_stylebox_override("panel", panel_style)
    root.add_child(voice_panel)

    var column := VBoxContainer.new()
    column.add_theme_constant_override("separation", 5)
    voice_panel.add_child(column)

    voice_status_label = Label.new()
    voice_status_label.text = voice_controller.agent_message
    voice_status_label.clip_text = true
    voice_status_label.add_theme_font_size_override("font_size", 13)
    voice_status_label.add_theme_color_override("font_color", Color(0.70, 0.94, 0.91))
    column.add_child(voice_status_label)

    var buttons := HBoxContainer.new()
    buttons.add_theme_constant_override("separation", 8)
    column.add_child(buttons)

    voice_primary_button = Button.new()
    voice_primary_button.text = "Start Voice"
    voice_primary_button.custom_minimum_size = Vector2(150, 34)
    voice_primary_button.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    voice_primary_button.pressed.connect(_on_voice_primary_pressed)
    buttons.add_child(voice_primary_button)

    voice_stop_button = Button.new()
    voice_stop_button.text = "Stop"
    voice_stop_button.custom_minimum_size = Vector2(84, 34)
    voice_stop_button.pressed.connect(_on_voice_stop_pressed)
    buttons.add_child(voice_stop_button)

    voice_poll_timer = Timer.new()
    voice_poll_timer.wait_time = 0.25
    voice_poll_timer.timeout.connect(_on_voice_poll_timeout)
    add_child(voice_poll_timer)
    voice_poll_timer.start()

    voice_controller.refresh_status()
    _refresh_voice_controls()


func _build_visual_controls(root: Control) -> void:
    visual_controller = VisualActivityControllerScript.new()
    visual_controller.name = "VisualActivityController"
    visual_controller.state_changed.connect(_on_visual_state_changed)
    add_child(visual_controller)

    visual_panel = PanelContainer.new()
    visual_panel.name = "VisualPresenceControls"
    visual_panel.position = Vector2(130, 730)
    visual_panel.size = Vector2(460, 132)
    visual_panel.custom_minimum_size = Vector2(320, 132)
    visual_panel.mouse_filter = Control.MOUSE_FILTER_STOP

    var panel_style := StyleBoxFlat.new()
    panel_style.bg_color = Color(0.018, 0.035, 0.055, 0.91)
    panel_style.border_color = Color(0.48, 0.68, 0.94, 0.88)
    panel_style.set_border_width_all(1)
    panel_style.corner_radius_top_left = 12
    panel_style.corner_radius_top_right = 12
    panel_style.corner_radius_bottom_left = 12
    panel_style.corner_radius_bottom_right = 12
    panel_style.content_margin_left = 10
    panel_style.content_margin_right = 10
    panel_style.content_margin_top = 7
    panel_style.content_margin_bottom = 7
    visual_panel.add_theme_stylebox_override("panel", panel_style)
    root.add_child(visual_panel)

    var column := VBoxContainer.new()
    column.add_theme_constant_override("separation", 5)
    visual_panel.add_child(column)

    visual_status_label = Label.new()
    visual_status_label.text = visual_controller.agent_message
    visual_status_label.clip_text = false
    visual_status_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
    visual_status_label.custom_minimum_size.y = 42
    visual_status_label.add_theme_font_size_override("font_size", 13)
    visual_status_label.add_theme_color_override("font_color", Color(0.76, 0.84, 0.98))
    column.add_child(visual_status_label)

    var buttons := HBoxContainer.new()
    buttons.add_theme_constant_override("separation", 8)
    column.add_child(buttons)

    visual_primary_button = Button.new()
    visual_primary_button.text = "Verify Owner & Start"
    visual_primary_button.custom_minimum_size = Vector2(190, 34)
    visual_primary_button.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    visual_primary_button.pressed.connect(_on_visual_primary_pressed)
    buttons.add_child(visual_primary_button)

    visual_stop_button = Button.new()
    visual_stop_button.text = "Stop Presence"
    visual_stop_button.custom_minimum_size = Vector2(110, 34)
    visual_stop_button.disabled = true
    visual_stop_button.pressed.connect(_on_visual_stop_pressed)
    buttons.add_child(visual_stop_button)

    visual_poll_timer = Timer.new()
    visual_poll_timer.wait_time = 0.25
    visual_poll_timer.timeout.connect(_on_visual_poll_timeout)
    add_child(visual_poll_timer)
    visual_poll_timer.start()

    visual_controller.refresh_status()
    _refresh_visual_controls()


func _is_allowed_avatar_model_path(path: String) -> bool:
    var prefix := AVATAR_MODEL_DIRECTORY + "/avatar-"
    if not path.begins_with(prefix) or not path.ends_with(".glb"):
        return false
    var digest := path.get_file().trim_prefix("avatar-").trim_suffix(".glb")
    if digest.length() != 64:
        return false
    for index in range(digest.length()):
        if not "0123456789abcdef".contains(digest.substr(index, 1)):
            return false
    return true

func _validate_glb_bytes(bytes: PackedByteArray) -> bool:
    if bytes.size() < 20 or bytes.size() > MAX_AVATAR_GLB_BYTES:
        return false
    if bytes.decode_u32(0) != 0x46546C67 or bytes.decode_u32(4) != 2:
        return false
    if bytes.decode_u32(8) != bytes.size() or bytes.decode_u32(16) != 0x4E4F534A:
        return false
    var json_length := int(bytes.decode_u32(12))
    if json_length <= 0 or json_length > MAX_AVATAR_GLB_JSON_BYTES or json_length > bytes.size() - 20:
        return false
    var json_text := bytes.slice(20, 20 + json_length).get_string_from_utf8().strip_edges()
    var document: Variant = JSON.parse_string(json_text)
    if not (document is Dictionary):
        return false
    var asset: Variant = document.get("asset", {})
    if not (asset is Dictionary) or asset.get("version", "") != "2.0":
        return false
    for section in ["buffers", "images"]:
        var resources: Variant = document.get(section, [])
        if not (resources is Array):
            return false
        for resource in resources:
            if not (resource is Dictionary) or resource.has("uri"):
                return false
    for extension_key in ["extensionsUsed", "extensionsRequired"]:
        var extensions: Variant = document.get(extension_key, [])
        if not (extensions is Array) or not extensions.is_empty():
            return false
    return true

func _set_scene_owner_recursive(node: Node, scene_root: Node) -> void:
    for child in node.get_children():
        child.owner = scene_root
        _set_scene_owner_recursive(child, scene_root)

func _load_glb_model_from_bytes(bytes: PackedByteArray) -> PackedScene:
    if not _validate_glb_bytes(bytes):
        return null
    var document := GLTFDocument.new()
    var state := GLTFState.new()
    var error := document.append_from_buffer(bytes, "", state)
    if error != OK:
        return null
    var generated_scene := document.generate_scene(state)
    if not (generated_scene is Node3D):
        if generated_scene != null:
            generated_scene.free()
        return null
    _set_scene_owner_recursive(generated_scene, generated_scene)
    var packed_scene := PackedScene.new()
    var pack_error := packed_scene.pack(generated_scene)
    generated_scene.free()
    if pack_error != OK:
        return null
    return packed_scene

func _load_glb_model_from_file(path: String) -> PackedScene:
    var file := FileAccess.open(path, FileAccess.READ)
    if file == null:
        return null
    var length := file.get_length()
    if length < 20 or length > MAX_AVATAR_GLB_BYTES:
        file.close()
        return null
    var bytes := file.get_buffer(length)
    var read_error := file.get_error()
    file.close()
    if read_error != OK and read_error != ERR_FILE_EOF:
        return null
    var expected_digest := path.get_file().trim_prefix("avatar-").trim_suffix(".glb")
    if _avatar_model_digest(bytes) != expected_digest:
        return null
    return _load_glb_model_from_bytes(bytes)

func _avatar_model_digest(bytes: PackedByteArray) -> String:
    var hashing := HashingContext.new()
    if hashing.start(HashingContext.HASH_SHA256) != OK or hashing.update(bytes) != OK:
        return ""
    return hashing.finish().hex_encode()

func _store_user_avatar_model(bytes: PackedByteArray) -> String:
    var digest := _avatar_model_digest(bytes)
    if digest.is_empty():
        return ""
    var directory := ProjectSettings.globalize_path(AVATAR_MODEL_DIRECTORY)
    var directory_error := DirAccess.make_dir_recursive_absolute(directory)
    if directory_error != OK and directory_error != ERR_ALREADY_EXISTS:
        return ""
    var destination := AVATAR_MODEL_DIRECTORY + "/avatar-" + digest + ".glb"
    if FileAccess.file_exists(destination):
        var existing_file := FileAccess.get_file_as_bytes(destination)
        return destination if existing_file == bytes else ""
    var output := FileAccess.open(destination, FileAccess.WRITE)
    if output == null:
        return ""
    output.store_buffer(bytes)
    output.flush()
    var write_error := output.get_error()
    output.close()
    if write_error != OK:
        DirAccess.remove_absolute(ProjectSettings.globalize_path(destination))
        return ""
    return destination

func _replace_avatar_instance(profile: SovereignAvatarProfile) -> void:
    if avatar == null or not is_instance_valid(avatar):
        return
    var parent: Node = avatar.get_parent()
    var child_index: int = avatar.get_index()
    var previous_state: String = avatar.presence_state
    parent.remove_child(avatar)
    avatar.free()
    var replacement = SovereignAvatarScript.new()
    replacement.profile = profile
    replacement.name = "SovereignAvatar"
    parent.add_child(replacement)
    parent.move_child(replacement, mini(child_index, parent.get_child_count() - 1))
    avatar = replacement
    if previous_state != "idle":
        replacement.set_presence_state(previous_state)

func _install_avatar_model_bytes(bytes: PackedByteArray) -> bool:
    var packed_model := _load_glb_model_from_bytes(bytes)
    if packed_model == null:
        return false
    var stored_path := _store_user_avatar_model(bytes)
    if stored_path.is_empty():
        return false
    var profile: SovereignAvatarProfile = avatar.profile.duplicate(true)
    profile.model_scene = packed_model
    avatar_model_path = stored_path
    _replace_avatar_instance(profile)
    _sync_appearance_inputs()
    if _persist_avatar_profile():
        appearance_status_label.text = "GLB model loaded and stored locally."
    else:
        appearance_status_label.text = "Model loaded for this session; preference save failed."
    return true

func _open_avatar_model_dialog() -> void:
    avatar_model_file_dialog.popup_centered_ratio(0.78)

func _on_avatar_model_selected(path: String) -> void:
    if path.get_extension().to_lower() != "glb":
        appearance_status_label.text = "Only binary glTF (.glb) models are accepted."
        return
    var file := FileAccess.open(path, FileAccess.READ)
    if file == null:
        appearance_status_label.text = "Could not read the selected model."
        return
    var length := file.get_length()
    if length < 20 or length > MAX_AVATAR_GLB_BYTES:
        file.close()
        appearance_status_label.text = "Model must be a valid GLB no larger than 50 MiB."
        return
    var bytes := file.get_buffer(length)
    var read_error := file.get_error()
    file.close()
    if (read_error != OK and read_error != ERR_FILE_EOF) or not _install_avatar_model_bytes(bytes):
        appearance_status_label.text = "Model rejected. Use a self-contained glTF 2.0 GLB without external URIs or extensions."

func _clear_avatar_model_selection() -> void:
    var profile: SovereignAvatarProfile = avatar.profile.duplicate(true)
    var base_profile: SovereignAvatarProfile = (avatar_profile if avatar_profile != null else DEFAULT_AVATAR_PROFILE)
    profile.model_scene = base_profile.model_scene
    profile.animation_player_path = base_profile.animation_player_path
    profile.state_animations = base_profile.state_animations.duplicate(true)
    avatar_model_path = ""
    _replace_avatar_instance(profile)
    _sync_appearance_inputs()
    if _persist_avatar_profile():
        appearance_status_label.text = "Using the editor-configured base avatar."

func _load_avatar_preferences(profile: SovereignAvatarProfile) -> void:
    var config := ConfigFile.new()
    if config.load(AVATAR_PROFILE_CONFIG_PATH) != OK:
        return
    var body: Variant = config.get_value("avatar", "body_color", profile.body_color)
    var accent: Variant = config.get_value("avatar", "accent_color", profile.accent_color)
    var face: Variant = config.get_value("avatar", "face_color", profile.face_color)
    var joint: Variant = config.get_value("avatar", "joint_color", profile.joint_color)
    if body is Color:
        profile.body_color = body
    if accent is Color:
        profile.accent_color = accent
    if face is Color:
        profile.face_color = face
    if joint is Color:
        profile.joint_color = joint
    var saved_scale: Variant = config.get_value("avatar", "scale", 1.0)
    if typeof(saved_scale) in [TYPE_FLOAT, TYPE_INT]:
        var uniform_scale := clampf(float(saved_scale), 0.5, 1.6)
        profile.avatar_scale = Vector3.ONE * uniform_scale
    var saved_animation_map: Variant = config.get_value("avatar", "animation_map", profile.state_animations)
    if saved_animation_map is Dictionary:
        for state in ["idle", "listening", "thinking", "responding", "curious", "offline"]:
            var clip: Variant = saved_animation_map.get(state, profile.state_animations.get(state, ""))
            if clip is String and clip.length() <= 128:
                profile.state_animations[state] = clip
    var saved_model_path: Variant = config.get_value("avatar", "model_path", "")
    if saved_model_path is String and _is_allowed_avatar_model_path(saved_model_path):
        var loaded_model := _load_glb_model_from_file(saved_model_path)
        if loaded_model != null:
            profile.model_scene = loaded_model
            avatar_model_path = saved_model_path

func _make_appearance_color_field(parent: HBoxContainer, field_name: String) -> LineEdit:
    var field_column := VBoxContainer.new()
    field_column.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    parent.add_child(field_column)
    var field_label := Label.new()
    field_label.text = field_name
    field_column.add_child(field_label)
    var field := LineEdit.new()
    field.placeholder_text = "RRGGBB"
    field.max_length = 7
    field.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    field_column.add_child(field)
    return field

func _build_appearance_controls(root: Control) -> void:
    appearance_panel = PanelContainer.new()
    appearance_panel.name = "AvatarAppearance"
    appearance_panel.position = Vector2(12, 12)
    appearance_panel.size = Vector2(696, 320)
    appearance_panel.visible = false
    appearance_panel.mouse_filter = Control.MOUSE_FILTER_STOP
    var panel_style := StyleBoxFlat.new()
    panel_style.bg_color = Color(0.025, 0.045, 0.07, 0.97)
    panel_style.border_color = Color(0.12, 0.78, 0.73, 0.92)
    panel_style.set_border_width_all(1)
    panel_style.corner_radius_top_left = 14
    panel_style.corner_radius_top_right = 14
    panel_style.corner_radius_bottom_left = 14
    panel_style.corner_radius_bottom_right = 14
    panel_style.content_margin_left = 12
    panel_style.content_margin_right = 12
    panel_style.content_margin_top = 8
    panel_style.content_margin_bottom = 8
    appearance_panel.add_theme_stylebox_override("panel", panel_style)
    root.add_child(appearance_panel)

    var scroll := ScrollContainer.new()
    scroll.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    scroll.size_flags_vertical = Control.SIZE_EXPAND_FILL
    scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
    appearance_panel.add_child(scroll)
    var column := VBoxContainer.new()
    column.add_theme_constant_override("separation", 6)
    scroll.add_child(column)
    var header := HBoxContainer.new()
    column.add_child(header)
    var heading := Label.new()
    heading.text = "AVATAR APPEARANCE"
    heading.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    heading.add_theme_color_override("font_color", Color(0.52, 0.94, 0.88))
    header.add_child(heading)
    var close_button := Button.new()
    close_button.text = "×"
    close_button.custom_minimum_size = Vector2(36, 30)
    close_button.pressed.connect(_hide_appearance)
    header.add_child(close_button)

    var colors_top := HBoxContainer.new()
    colors_top.add_theme_constant_override("separation", 10)
    column.add_child(colors_top)
    appearance_body_input = _make_appearance_color_field(colors_top, "Body · hex")
    appearance_accent_input = _make_appearance_color_field(colors_top, "Accent · hex")

    var colors_bottom := HBoxContainer.new()
    colors_bottom.add_theme_constant_override("separation", 10)
    column.add_child(colors_bottom)
    appearance_face_input = _make_appearance_color_field(colors_bottom, "Face · hex")
    appearance_joint_input = _make_appearance_color_field(colors_bottom, "Joint · hex")

    var scale_row := HBoxContainer.new()
    scale_row.add_theme_constant_override("separation", 10)
    column.add_child(scale_row)
    appearance_scale_label = Label.new()
    appearance_scale_label.custom_minimum_size.x = 112
    scale_row.add_child(appearance_scale_label)
    appearance_scale_slider = HSlider.new()
    appearance_scale_slider.min_value = 0.5
    appearance_scale_slider.max_value = 1.6
    appearance_scale_slider.step = 0.05
    appearance_scale_slider.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    appearance_scale_slider.value_changed.connect(_on_appearance_scale_changed)
    scale_row.add_child(appearance_scale_slider)

    var model_row := HBoxContainer.new()
    model_row.add_theme_constant_override("separation", 8)
    column.add_child(model_row)
    var load_model_button := Button.new()
    load_model_button.text = "Load local GLB model"
    load_model_button.pressed.connect(_open_avatar_model_dialog)
    model_row.add_child(load_model_button)
    var base_model_button := Button.new()
    base_model_button.text = "Use base model"
    base_model_button.pressed.connect(_clear_avatar_model_selection)
    model_row.add_child(base_model_button)
    appearance_model_label = Label.new()
    appearance_model_label.size_flags_horizontal = Control.SIZE_EXPAND_FILL
    model_row.add_child(appearance_model_label)

    avatar_model_file_dialog = FileDialog.new()
    avatar_model_file_dialog.file_mode = FileDialog.FILE_MODE_OPEN_FILE
    avatar_model_file_dialog.access = FileDialog.ACCESS_FILESYSTEM
    avatar_model_file_dialog.filters = PackedStringArray(["*.glb ; Binary glTF 2.0 avatar model"])
    avatar_model_file_dialog.file_selected.connect(_on_avatar_model_selected)
    root.add_child(avatar_model_file_dialog)

    var animation_heading := Label.new()
    animation_heading.text = "PRESENCE ANIMATION MAP"
    animation_heading.add_theme_color_override("font_color", Color(0.52, 0.94, 0.88))
    column.add_child(animation_heading)
    appearance_animation_list_label = Label.new()
    appearance_animation_list_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
    column.add_child(appearance_animation_list_label)
    var animation_grid := GridContainer.new()
    animation_grid.columns = 3
    animation_grid.add_theme_constant_override("h_separation", 10)
    animation_grid.add_theme_constant_override("v_separation", 6)
    column.add_child(animation_grid)
    for state in ["idle", "listening", "thinking", "responding", "curious", "offline"]:
        var animation_field_column := VBoxContainer.new()
        animation_field_column.size_flags_horizontal = Control.SIZE_EXPAND_FILL
        animation_grid.add_child(animation_field_column)
        var animation_field_label := Label.new()
        animation_field_label.text = state.capitalize()
        animation_field_column.add_child(animation_field_label)
        var animation_field := LineEdit.new()
        animation_field.placeholder_text = "clip name"
        animation_field.max_length = 128
        animation_field.size_flags_horizontal = Control.SIZE_EXPAND_FILL
        animation_field_column.add_child(animation_field)
        appearance_animation_fields[state] = animation_field

    var buttons := HBoxContainer.new()
    buttons.add_theme_constant_override("separation", 8)
    column.add_child(buttons)
    var apply_button := Button.new()
    apply_button.text = "Apply"
    apply_button.pressed.connect(_apply_appearance_inputs)
    buttons.add_child(apply_button)
    var save_button := Button.new()
    save_button.text = "Save on this device"
    save_button.pressed.connect(_save_avatar_preferences)
    buttons.add_child(save_button)
    var reset_button := Button.new()
    reset_button.text = "Reset default"
    reset_button.pressed.connect(_reset_avatar_preferences)
    buttons.add_child(reset_button)

    appearance_status_label = Label.new()
    appearance_status_label.text = "Changes stay local to this device."
    appearance_status_label.add_theme_color_override("font_color", Color(0.58, 0.72, 0.78))
    column.add_child(appearance_status_label)
    _sync_appearance_inputs()

func _normalize_hex_color(value: String) -> String:
    var normalized := value.strip_edges()
    if normalized.begins_with("#"):
        normalized = normalized.substr(1)
    if normalized.length() != 6:
        return ""
    for index in range(normalized.length()):
        if not "0123456789abcdefABCDEF".contains(normalized.substr(index, 1)):
            return ""
    return normalized

func _sync_appearance_inputs() -> void:
    if avatar == null or appearance_body_input == null:
        return
    var profile: SovereignAvatarProfile = avatar.profile
    var custom_model := profile.model_scene != null
    appearance_model_label.text = "Model · " + (avatar_model_path.get_file() if not avatar_model_path.is_empty() else "editor default / procedural")
    appearance_body_input.editable = not custom_model
    appearance_accent_input.editable = not custom_model
    appearance_face_input.editable = not custom_model
    appearance_joint_input.editable = not custom_model
    appearance_body_input.text = profile.body_color.to_html(false)
    appearance_accent_input.text = profile.accent_color.to_html(false)
    appearance_face_input.text = profile.face_color.to_html(false)
    appearance_joint_input.text = profile.joint_color.to_html(false)
    appearance_scale_slider.value = profile.avatar_scale.x
    _on_appearance_scale_changed(appearance_scale_slider.value)
    var available_animations: PackedStringArray = avatar.get_available_animations()
    if custom_model:
        appearance_animation_list_label.text = "Available clips: " + ", ".join(available_animations) if not available_animations.is_empty() else "Replacement model has no AnimationPlayer clips."
    else:
        appearance_animation_list_label.text = "Procedural avatar uses built-in animation states."
    for state in ["idle", "listening", "thinking", "responding", "curious", "offline"]:
        var animation_field: LineEdit = appearance_animation_fields[state]
        var mapped_clip := str(profile.state_animations.get(state, ""))
        if custom_model and not available_animations.is_empty() and not mapped_clip.is_empty() and not available_animations.has(mapped_clip):
            mapped_clip = ""
        animation_field.text = mapped_clip
        animation_field.editable = custom_model and not available_animations.is_empty()
    if custom_model:
        appearance_status_label.text = "Replacement-model colors are scene-owned; scale and animation mapping are adjustable."
    else:
        appearance_status_label.text = "Changes stay local to this device. Procedural animation is built in."

func _on_appearance_scale_changed(value: float) -> void:
    if appearance_scale_label != null:
        appearance_scale_label.text = "Scale · %.2f" % value

func _apply_appearance_inputs() -> bool:
    if avatar == null:
        return false
    var profile: SovereignAvatarProfile = avatar.profile
    if profile.model_scene == null:
        var body_hex := _normalize_hex_color(appearance_body_input.text)
        var accent_hex := _normalize_hex_color(appearance_accent_input.text)
        var face_hex := _normalize_hex_color(appearance_face_input.text)
        var joint_hex := _normalize_hex_color(appearance_joint_input.text)
        if body_hex.is_empty() or accent_hex.is_empty() or face_hex.is_empty() or joint_hex.is_empty():
            appearance_status_label.text = "Enter six hexadecimal digits for each color."
            return false
        profile.body_color = Color.from_string("#" + body_hex, profile.body_color)
        profile.accent_color = Color.from_string("#" + accent_hex, profile.accent_color)
        profile.face_color = Color.from_string("#" + face_hex, profile.face_color)
        profile.joint_color = Color.from_string("#" + joint_hex, profile.joint_color)
    else:
        var available_animations: PackedStringArray = avatar.get_available_animations()
        if not available_animations.is_empty():
            var next_animation_map := profile.state_animations.duplicate(true)
            for state in ["idle", "listening", "thinking", "responding", "curious", "offline"]:
                var clip: String = appearance_animation_fields[state].text.strip_edges()
                if not clip.is_empty() and not available_animations.has(clip):
                    appearance_status_label.text = "Unknown animation clip for " + state + ": " + clip
                    return false
                next_animation_map[state] = clip
            profile.state_animations = next_animation_map
    profile.avatar_scale = Vector3.ONE * appearance_scale_slider.value
    avatar.apply_profile(profile)
    appearance_status_label.text = "Scale applied · not saved yet" if profile.model_scene != null else "Appearance applied · not saved yet"
    return true

func _persist_avatar_profile() -> bool:
    var profile: SovereignAvatarProfile = avatar.profile
    var config := ConfigFile.new()
    config.set_value("avatar", "body_color", profile.body_color)
    config.set_value("avatar", "accent_color", profile.accent_color)
    config.set_value("avatar", "face_color", profile.face_color)
    config.set_value("avatar", "joint_color", profile.joint_color)
    config.set_value("avatar", "scale", profile.avatar_scale.x)
    config.set_value("avatar", "model_path", avatar_model_path)
    config.set_value("avatar", "animation_map", profile.state_animations)
    var error := config.save(AVATAR_PROFILE_CONFIG_PATH)
    appearance_status_label.text = "Saved locally." if error == OK else "Could not save local appearance settings."
    return error == OK

func _save_avatar_preferences() -> void:
    if not _apply_appearance_inputs():
        return
    _persist_avatar_profile()

func _reset_avatar_preferences() -> void:
    var base_profile: SovereignAvatarProfile = (avatar_profile if avatar_profile != null else DEFAULT_AVATAR_PROFILE)
    avatar_model_path = ""
    var profile := base_profile.duplicate(true) as SovereignAvatarProfile
    _replace_avatar_instance(profile)
    _sync_appearance_inputs()
    _persist_avatar_profile()

func _toggle_appearance() -> void:
    appearance_panel.visible = not appearance_panel.visible
    if appearance_panel.visible:
        chat_panel.visible = false
        message_input.release_focus()
        _sync_appearance_inputs()
    _schedule_mouse_passthrough_refresh()

func _hide_appearance() -> void:
    appearance_panel.visible = false
    _schedule_mouse_passthrough_refresh()

func _on_visual_primary_pressed() -> void:
    if visual_controller.agent_state in ["OFF", "STOPPED", "ERROR", "UNAVAILABLE"]:
        visual_controller.start_agent()
    _refresh_visual_controls()


func _on_visual_stop_pressed() -> void:
    visual_controller.stop_agent()
    _refresh_visual_controls()


func _on_visual_state_changed(_state: String, _message: String) -> void:
    _refresh_visual_controls()


func _on_visual_poll_timeout() -> void:
    if visual_controller == null:
        return
    visual_controller.refresh_status()
    _refresh_visual_controls()


func _refresh_visual_controls() -> void:
    if visual_controller == null or visual_status_label == null:
        return
    visual_status_label.text = visual_controller.agent_message
    var state: String = visual_controller.agent_state
    visual_primary_button.disabled = false
    visual_stop_button.disabled = true
    match state:
        "UNAVAILABLE":
            visual_primary_button.text = "Owner Presence Unavailable"
            visual_primary_button.disabled = true
        "OFF", "STOPPED", "ERROR":
            if visual_controller.agent_pid > 1:
                visual_primary_button.text = "Stopping…"
                visual_primary_button.disabled = true
            else:
                visual_primary_button.text = "Verify Owner & Start"
                visual_primary_button.disabled = not visual_controller.is_available()
        "STARTING", "CAMERA_PERMISSION_REQUESTED", "OWNER_FACE_VERIFICATION_ACTIVE", "OWNER_VERIFIED", "PERMISSION_GRANTED":
            visual_primary_button.text = "Starting…"
            visual_primary_button.disabled = true
            visual_stop_button.disabled = visual_controller.agent_pid <= 1
        "ACTIVE":
            visual_primary_button.text = "Owner Session Active"
            visual_primary_button.disabled = true
            visual_stop_button.disabled = false
        "OWNER_PRESENCE_EXPIRED":
            visual_primary_button.text = "Verification Expired"
            visual_primary_button.disabled = true
            visual_stop_button.disabled = true
        "STOPPING":
            visual_primary_button.text = "Stopping…"
            visual_primary_button.disabled = true
            visual_stop_button.disabled = true
    if close_requested:
        visual_primary_button.disabled = true
        visual_stop_button.disabled = true


func _on_voice_primary_pressed() -> void:
    match voice_controller.agent_state:
        "OFF", "STOPPED", "ERROR":
            voice_controller.start_agent()
        "PAUSED":
            voice_controller.resume_agent()
        "LISTENING", "CAPTURING", "TRANSCRIBING", "ROUTING":
            voice_controller.pause_agent()
    _refresh_voice_controls()


func _on_voice_stop_pressed() -> void:
    voice_controller.stop_agent()
    _refresh_voice_controls()


func _on_voice_state_changed(_state: String, _message: String) -> void:
    _refresh_voice_controls()


func _refresh_voice_controls() -> void:
    if voice_controller == null or voice_status_label == null:
        return
    voice_status_label.text = voice_controller.agent_message
    var state: String = voice_controller.agent_state
    voice_primary_button.disabled = false
    voice_stop_button.disabled = true
    match state:
        "UNAVAILABLE":
            voice_primary_button.text = "Voice Unavailable"
            voice_primary_button.disabled = true
        "OFF", "STOPPED", "ERROR":
            if voice_controller.agent_pid > 1:
                voice_primary_button.text = "Stopping…"
                voice_primary_button.disabled = true
            else:
                voice_primary_button.text = "Start Voice"
                voice_primary_button.disabled = not voice_controller.is_available()
        "STARTING", "RESUMING":
            voice_primary_button.text = "Starting…"
            voice_primary_button.disabled = true
            voice_stop_button.disabled = voice_controller.agent_pid <= 1
        "PAUSING", "STOPPING":
            voice_primary_button.text = "Please wait…"
            voice_primary_button.disabled = true
            voice_stop_button.disabled = state == "STOPPING" or voice_controller.agent_pid <= 1
        "PAUSED":
            voice_primary_button.text = "Resume Voice"
            voice_stop_button.disabled = false
        "LISTENING", "CAPTURING", "TRANSCRIBING", "ROUTING":
            voice_primary_button.text = "Pause Microphone"
            voice_stop_button.disabled = false
    if close_requested:
        voice_primary_button.disabled = true
        voice_stop_button.disabled = true


func _on_voice_poll_timeout() -> void:
    if voice_controller != null:
        voice_controller.refresh_status()
        _refresh_voice_controls()
    if visual_controller != null:
        visual_controller.refresh_status()
        _refresh_visual_controls()
    if not close_requested:
        return

    if voice_controller != null and voice_controller.agent_pid > 1:
        if voice_controller.agent_state not in ["STOPPING", "STOPPED"] and not close_stop_sent:
            close_stop_sent = voice_controller.stop_agent()
            _refresh_voice_controls()
    if visual_controller != null and visual_controller.agent_pid > 1:
        if visual_controller.agent_state != "STOPPING":
            visual_controller.stop_agent()
            _refresh_visual_controls()
    var voice_done: bool = voice_controller == null or (
        voice_controller.agent_pid <= 1
        and voice_controller.agent_state in ["OFF", "STOPPED", "ERROR", "UNAVAILABLE"]
    )
    var visual_done: bool = visual_controller == null or (
        visual_controller.agent_pid <= 1
        and visual_controller.agent_state in ["OFF", "STOPPED", "ERROR", "UNAVAILABLE"]
    )
    if voice_done and visual_done:
        get_tree().quit()


func _notification(what: int) -> void:
    if what == NOTIFICATION_WM_CLOSE_REQUEST:
        if close_requested:
            return
        var voice_running: bool = voice_controller != null and voice_controller.agent_pid > 1
        var visual_running: bool = visual_controller != null and visual_controller.agent_pid > 1
        if voice_running or visual_running:
            close_requested = true
            if voice_status_label != null:
                voice_status_label.text = "Closing Presence · waiting for voice and camera helpers to stop…"
            _refresh_voice_controls()
            _refresh_visual_controls()
            _on_voice_poll_timeout()
        else:
            get_tree().quit()


func _schedule_mouse_passthrough_refresh() -> void:
    if DisplayServer.get_name().to_lower() != "x11":
        return
    if passthrough_refresh_pending:
        return
    passthrough_refresh_pending = true
    _refresh_mouse_passthrough_after_draw.call_deferred()

func _refresh_mouse_passthrough_after_draw() -> void:
    await RenderingServer.frame_post_draw
    passthrough_refresh_pending = false
    _update_mouse_passthrough()

func _update_mouse_passthrough() -> void:
    if DisplayServer.get_name().to_lower() != "x11":
        return
    var size := Vector2(get_window().size)
    var polygon := PackedVector2Array()
    if (chat_panel != null and chat_panel.visible) or (appearance_panel != null and appearance_panel.visible):
        polygon = PackedVector2Array([
            Vector2(0, 0), Vector2(size.x, 0),
            Vector2(size.x, size.y), Vector2(0, size.y)
        ])
    else:
        var image := get_viewport().get_texture().get_image()
        var hit_rect := Rect2i(Vector2i(avatar_hit.position), Vector2i(avatar_hit.size))
        var interactive_rects: Array[Rect2] = []
        if voice_panel != null:
            interactive_rects.append(Rect2(voice_panel.position, voice_panel.size))
        if visual_panel != null:
            interactive_rects.append(Rect2(visual_panel.position, visual_panel.size))
        polygon = build_alpha_passthrough_polygon(image, hit_rect, 2, 2, 0.08, interactive_rects)
        if polygon.size() < 8:
            push_warning("Presence alpha silhouette unavailable after a rendered frame; click-through is not qualified. Use F6 to open chat while this is unresolved.")
            # Never substitute a torso rectangle: it captures clicks outside
            # the visible avatar and breaks the transparent-gap contract.
            polygon = PackedVector2Array([
                Vector2.ZERO, Vector2(size.x, 0),
                Vector2(size.x, size.y), Vector2(0, size.y)
            ])
        else:
            print("Sovereign Presence alpha click-through silhouette: ", polygon.size(), " vertices")
    DisplayServer.window_set_mouse_passthrough(polygon)

static func _append_alpha_boundary_edge(
    starts: PackedInt32Array,
    ends: PackedInt32Array,
    directions: PackedInt32Array,
    outgoing: Dictionary,
    start_vertex: int,
    end_vertex: int,
    direction: int
) -> void:
    var edge_index := starts.size()
    starts.append(start_vertex)
    ends.append(end_vertex)
    directions.append(direction)
    var vertex_edges: PackedInt32Array = outgoing.get(start_vertex, PackedInt32Array())
    vertex_edges.append(edge_index)
    outgoing[start_vertex] = vertex_edges


static func _alpha_boundary_point(
    vertex: int,
    rect: Rect2i,
    mask_width: int,
    step_x: int,
    step_y: int
) -> Vector2:
    var stride := mask_width + 1
    var x := vertex % stride
    var y := int(vertex / stride)
    return Vector2(
        rect.position.x + mini(x * step_x, rect.size.x),
        rect.position.y + mini(y * step_y, rect.size.y)
    )


static func build_alpha_passthrough_polygon(
    image: Image,
    scan_rect: Rect2i,
    step_x: int = 2,
    step_y: int = 2,
    alpha_threshold: float = 0.08,
    interactive_rects: Array[Rect2] = []
) -> PackedVector2Array:
    if image == null or image.is_empty() or step_x < 1 or step_y < 1:
        return PackedVector2Array()
    var rect := scan_rect.intersection(Rect2i(Vector2i.ZERO, image.get_size()))
    if rect.size.x <= 0 or rect.size.y <= 0:
        return PackedVector2Array()

    var mask_width := int(ceil(float(rect.size.x) / float(step_x)))
    var mask_height := int(ceil(float(rect.size.y) / float(step_y)))
    var mask := PackedByteArray()
    mask.resize(mask_width * mask_height)
    for y in range(mask_height):
        var sample_y := rect.position.y + mini(y * step_y + step_y / 2, rect.size.y - 1)
        for x in range(mask_width):
            var sample_x := rect.position.x + mini(x * step_x + step_x / 2, rect.size.x - 1)
            if image.get_pixel(sample_x, sample_y).a >= alpha_threshold:
                mask[y * mask_width + x] = 1

    # Keep the largest 4-connected opaque component. This avoids detached
    # antialiasing/noise pixels creating unrelated input islands.
    var largest_component := PackedInt32Array()
    for index in range(mask.size()):
        if mask[index] != 1:
            continue
        var component := PackedInt32Array()
        var pending := PackedInt32Array([index])
        mask[index] = 2
        while not pending.is_empty():
            var current := pending[pending.size() - 1]
            pending.resize(pending.size() - 1)
            component.append(current)
            var cell_x := current % mask_width
            var cell_y := int(current / mask_width)
            if cell_x > 0:
                var left := current - 1
                if mask[left] == 1:
                    mask[left] = 2
                    pending.append(left)
            if cell_x + 1 < mask_width:
                var right := current + 1
                if mask[right] == 1:
                    mask[right] = 2
                    pending.append(right)
            if cell_y > 0:
                var above := current - mask_width
                if mask[above] == 1:
                    mask[above] = 2
                    pending.append(above)
            if cell_y + 1 < mask_height:
                var below := current + mask_width
                if mask[below] == 1:
                    mask[below] = 2
                    pending.append(below)
        if component.size() > largest_component.size():
            largest_component = component

    if largest_component.is_empty():
        return PackedVector2Array()

    # Keep every Presence control panel inside the X11 input region. The
    # viewport alpha contour can contain disconnected UI islands; connect each
    # explicit control rectangle to the avatar contour with a narrow 4-way path.
    var avatar_component := largest_component.duplicate()
    var included := PackedByteArray()
    included.resize(mask.size())
    for index in avatar_component:
        included[index] = 1

    for interactive_rect in interactive_rects:
        var ui_pixel_rect := Rect2i(
            Vector2i(interactive_rect.position),
            Vector2i(interactive_rect.size)
        ).intersection(rect)
        if ui_pixel_rect.size.x <= 0 or ui_pixel_rect.size.y <= 0:
            continue

        var center := ui_pixel_rect.get_center()
        var start_x := clampi(
            int(floor((center.x - rect.position.x) / float(step_x))),
            0, mask_width - 1)
        var start_y := clampi(
            int(floor((center.y - rect.position.y) / float(step_y))),
            0, mask_height - 1)

        var nearest_index := avatar_component[0]
        var nearest_distance := INF
        for candidate in avatar_component:
            var candidate_x := candidate % mask_width
            var candidate_y := int(candidate / mask_width)
            var distance := pow(float(candidate_x - start_x), 2.0) + pow(float(candidate_y - start_y), 2.0)
            if distance < nearest_distance:
                nearest_distance = distance
                nearest_index = candidate

        var target_x := nearest_index % mask_width
        var target_y := int(nearest_index / mask_width)
        var line_x := start_x
        var line_y := start_y
        while line_x != target_x:
            var line_index := line_y * mask_width + line_x
            if included[line_index] == 0:
                included[line_index] = 1
                largest_component.append(line_index)
            line_x += 1 if line_x < target_x else -1
        while line_y != target_y:
            var line_index := line_y * mask_width + line_x
            if included[line_index] == 0:
                included[line_index] = 1
                largest_component.append(line_index)
            line_y += 1 if line_y < target_y else -1
        var target_index := target_y * mask_width + target_x
        if included[target_index] == 0:
            included[target_index] = 1
            largest_component.append(target_index)

        var cell_min_x := clampi(
            int(floor(float(ui_pixel_rect.position.x - rect.position.x) / float(step_x))),
            0, mask_width - 1)
        var cell_min_y := clampi(
            int(floor(float(ui_pixel_rect.position.y - rect.position.y) / float(step_y))),
            0, mask_height - 1)
        var cell_max_x := clampi(
            int(ceil(float(ui_pixel_rect.position.x + ui_pixel_rect.size.x - rect.position.x) / float(step_x))) - 1,
            0, mask_width - 1)
        var cell_max_y := clampi(
            int(ceil(float(ui_pixel_rect.position.y + ui_pixel_rect.size.y - rect.position.y) / float(step_y))) - 1,
            0, mask_height - 1)
        for y in range(cell_min_y, cell_max_y + 1):
            for x in range(cell_min_x, cell_max_x + 1):
                var ui_index := y * mask_width + x
                if included[ui_index] == 0:
                    included[ui_index] = 1
                    largest_component.append(ui_index)

    var component_mask := PackedByteArray()
    component_mask.resize(mask.size())
    for index in largest_component:
        component_mask[index] = 1

    # Build the directed boundary of the component. Unlike min/max scanlines,
    # this contour follows concave gaps between arms, torso, and legs.
    var edge_starts := PackedInt32Array()
    var edge_ends := PackedInt32Array()
    var edge_directions := PackedInt32Array()
    var outgoing: Dictionary = {}
    for index in largest_component:
        var x := index % mask_width
        var y := int(index / mask_width)
        var top_vertex := y * (mask_width + 1) + x
        var top_right_vertex := top_vertex + 1
        var bottom_left_vertex := (y + 1) * (mask_width + 1) + x
        var bottom_right_vertex := bottom_left_vertex + 1

        if y == 0 or component_mask[index - mask_width] == 0:
            _append_alpha_boundary_edge(edge_starts, edge_ends, edge_directions, outgoing,
                top_vertex, top_right_vertex, 0)
        if x + 1 == mask_width or component_mask[index + 1] == 0:
            _append_alpha_boundary_edge(edge_starts, edge_ends, edge_directions, outgoing,
                top_right_vertex, bottom_right_vertex, 1)
        if y + 1 == mask_height or component_mask[index + mask_width] == 0:
            _append_alpha_boundary_edge(edge_starts, edge_ends, edge_directions, outgoing,
                bottom_right_vertex, bottom_left_vertex, 2)
        if x == 0 or component_mask[index - 1] == 0:
            _append_alpha_boundary_edge(edge_starts, edge_ends, edge_directions, outgoing,
                bottom_left_vertex, top_vertex, 3)

    var used := PackedByteArray()
    used.resize(edge_starts.size())
    var best_polygon := PackedVector2Array()
    var best_area := 0.0
    for first_edge in range(edge_starts.size()):
        if used[first_edge] != 0:
            continue
        var start_vertex := edge_starts[first_edge]
        var current_edge := first_edge
        var previous_direction := edge_directions[current_edge]
        var contour := PackedVector2Array([
            _alpha_boundary_point(start_vertex, rect, mask_width, step_x, step_y)
        ])
        var closed := false

        for _iteration in range(edge_starts.size() + 1):
            if used[current_edge] != 0:
                break
            used[current_edge] = 1
            var end_vertex := edge_ends[current_edge]
            if end_vertex == start_vertex:
                closed = true
                break

            var candidates: PackedInt32Array = outgoing.get(end_vertex, PackedInt32Array())
            var next_edge := -1
            var preferred_directions := PackedInt32Array([
                (previous_direction + 1) % 4,
                previous_direction,
                (previous_direction + 3) % 4,
                (previous_direction + 2) % 4
            ])
            for preferred in preferred_directions:
                for candidate in candidates:
                    if used[candidate] == 0 and edge_directions[candidate] == preferred:
                        next_edge = candidate
                        break
                if next_edge >= 0:
                    break
            if next_edge < 0:
                break

            var next_direction := edge_directions[next_edge]
            if next_direction != previous_direction:
                contour.append(_alpha_boundary_point(end_vertex, rect, mask_width, step_x, step_y))
            current_edge = next_edge
            previous_direction = next_direction

        if not closed or contour.size() < 3:
            continue

        var twice_area := 0.0
        for point_index in range(contour.size()):
            var point := contour[point_index]
            var next_point := contour[(point_index + 1) % contour.size()]
            twice_area += point.x * next_point.y - next_point.x * point.y
        var area := absf(twice_area) * 0.5
        if area > best_area:
            best_area = area
            best_polygon = contour

    return best_polygon

func _toggle_chat() -> void:
    chat_panel.visible = not chat_panel.visible
    if chat_panel.visible:
        appearance_panel.visible = false
        message_input.grab_focus()
    else:
        message_input.release_focus()
    _schedule_mouse_passthrough_refresh()

func _hide_chat() -> void:
    chat_panel.visible = false
    message_input.release_focus()
    _schedule_mouse_passthrough_refresh()

func _on_message_submitted(_value: String) -> void:
    _send_message()

func _send_message() -> void:
    if pending_kind != "":
        status_label.text = "One conversation turn is already in progress."
        return
    var message := message_input.text.strip_edges()
    if message.is_empty():
        return

    var context := _build_context()
    conversation.append({"role": "Owner", "text": message})
    _trim_conversation()
    output.text += "\n\nYou: " + message
    message_input.clear()
    avatar.set_presence_state("thinking")
    status_label.text = "Thinking · transient session"

    var body := JSON.stringify({"context": context, "prompt": message})
    var headers := PackedStringArray([
        "Content-Type: application/json",
        "Origin: " + API_BASE
    ])
    pending_kind = "submit"
    var error := api_request.request(
        API_BASE + "/api/presence/chat",
        headers,
        HTTPClient.METHOD_POST,
        body
    )
    if error != OK:
        pending_kind = ""
        _set_offline("Could not reach the local Sovereign Core.")

func _build_context() -> String:
    var lines: Array[String] = []
    var start := maxi(0, conversation.size() - 6)
    for index in range(start, conversation.size()):
        var item := conversation[index]
        lines.append(str(item.get("role", "Participant")) + ": " + str(item.get("text", "")))
    var context := "\n".join(lines)
    return context.right(900) if context.length() > 900 else context

func _trim_conversation() -> void:
    while conversation.size() > MAX_TURNS:
        conversation.pop_front()

func _poll_job() -> void:
    if current_job_id.is_empty() or pending_kind != "":
        return
    pending_kind = "poll"
    var error := api_request.request(
        API_BASE + "/api/presence/chat/" + current_job_id,
        PackedStringArray(),
        HTTPClient.METHOD_GET
    )
    if error != OK:
        pending_kind = ""
        _set_offline("The local Core connection was interrupted.")

func _on_api_request_completed(result: int, response_code: int, _headers: PackedStringArray, body: PackedByteArray) -> void:
    var request_kind := pending_kind
    pending_kind = ""
    if result != HTTPRequest.RESULT_SUCCESS or response_code < 200 or response_code >= 300:
        _set_offline("The local Sovereign Core did not accept the request.")
        return

    var parsed: Variant = JSON.parse_string(body.get_string_from_utf8())
    if not (parsed is Dictionary):
        _set_offline("The local Core returned an unreadable response.")
        return

    if request_kind == "submit":
        if not bool(parsed.get("ok", false)):
            _set_offline("Conversation unavailable: " + str(parsed.get("error", "unknown error")))
            return
        current_job_id = str(parsed.get("job_id", ""))
        if current_job_id.is_empty():
            _set_offline("The Core did not return a conversation job.")
            return
        status_label.text = "Thinking…"
        poll_timer.start()
        return

    if request_kind == "poll":
        if not bool(parsed.get("ok", false)):
            poll_timer.stop()
            current_job_id = ""
            _set_offline("Conversation failed: " + str(parsed.get("error", "unknown error")))
            return
        var state := str(parsed.get("state", ""))
        if state == "queued" or state == "running":
            return
        poll_timer.stop()
        current_job_id = ""
        if state == "completed":
            var answer := str(parsed.get("content", ""))
            conversation.append({"role": "Sovereign", "text": answer})
            _trim_conversation()
            output.text += "\n\nSovereign: " + answer
            avatar.set_presence_state("responding")
            status_label.text = "Responded · this conversation is not saved"
            response_timer.start()
        else:
            _set_offline("Sovereign could not complete this turn.")

func _set_offline(message: String) -> void:
    poll_timer.stop()
    current_job_id = ""
    pending_kind = ""
    avatar.set_presence_state("offline")
    status_label.text = message

func _cycle_screen() -> void:
    if DisplayServer.get_name().to_lower().contains("wayland"):
        status_label.text = "KDE manages display placement on Wayland. Use Alt+F3 → More Actions → Move to Screen."
        return
    var count := DisplayServer.get_screen_count()
    if count < 2:
        status_label.text = "Only one display is currently connected."
        return
    var window := get_window()
    var target := (window.current_screen + 1) % count
    window.current_screen = target
    var usable := DisplayServer.screen_get_usable_rect(target)
    window.position = Vector2i(
        usable.position.x + usable.size.x - window.size.x - 20,
        usable.position.y + usable.size.y - window.size.y - 20
    )
    status_label.text = "Presence moved to display " + str(target + 1)
    _update_mouse_passthrough()

func _scale_window(factor: float) -> void:
    var window := get_window()
    var next_size := Vector2i(Vector2(window.size) * factor)
    next_size.x = clampi(next_size.x, 480, 1100)
    next_size.y = clampi(next_size.y, 640, 1400)
    window.size = next_size
    _update_mouse_passthrough()

func _input(event: InputEvent) -> void:
    if event is InputEventKey and event.pressed and not event.echo:
        match event.keycode:
            KEY_F6:
                _toggle_chat()
                get_viewport().set_input_as_handled()
            KEY_F7:
                _toggle_appearance()
                get_viewport().set_input_as_handled()
            KEY_F8:
                _cycle_screen()
                get_viewport().set_input_as_handled()
            KEY_EQUAL:
                if event.ctrl_pressed:
                    _scale_window(1.08)
                    get_viewport().set_input_as_handled()
            KEY_MINUS:
                if event.ctrl_pressed:
                    _scale_window(0.92)
                    get_viewport().set_input_as_handled()
            KEY_ESCAPE:
                if chat_panel.visible:
                    _hide_chat()
                    get_viewport().set_input_as_handled()
                elif appearance_panel.visible:
                    _hide_appearance()
                    get_viewport().set_input_as_handled()

    if event is InputEventMouseButton and event.button_index == MOUSE_BUTTON_RIGHT:
        drag_active = event.pressed and not DisplayServer.get_name().to_lower().contains("wayland")
        if event.pressed and DisplayServer.get_name().to_lower().contains("wayland"):
            status_label.text = "Use Alt+F3 or Alt+left-drag to move Sovereign on KDE Wayland."
        get_viewport().set_input_as_handled()
    elif event is InputEventMouseMotion and drag_active:
        get_window().position += Vector2i(event.relative)
