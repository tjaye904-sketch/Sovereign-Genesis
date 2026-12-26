extends SceneTree

var presence: Node3D
var config_path := ""
var imported_model_path := ""

func _initialize() -> void:
    call_deferred("_run")

func _make_glb(document: Dictionary) -> PackedByteArray:
    var json_bytes := JSON.stringify(document).to_utf8_buffer()
    while json_bytes.size() % 4 != 0:
        json_bytes.append(0x20)
    var binary := PackedByteArray()
    binary.resize(44)
    var vertices := [
        Vector3(-0.5, 0.0, 0.0),
        Vector3(0.5, 0.0, 0.0),
        Vector3(0.0, 1.0, 0.0),
    ]
    for index in range(vertices.size()):
        var vertex: Vector3 = vertices[index]
        binary.encode_float(index * 12, vertex.x)
        binary.encode_float(index * 12 + 4, vertex.y)
        binary.encode_float(index * 12 + 8, vertex.z)
    binary.encode_u16(36, 0)
    binary.encode_u16(38, 1)
    binary.encode_u16(40, 2)
    var bytes := PackedByteArray()
    bytes.resize(20)
    bytes.encode_u32(0, 0x46546C67)
    bytes.encode_u32(4, 2)
    bytes.encode_u32(8, 28 + json_bytes.size() + binary.size())
    bytes.encode_u32(12, json_bytes.size())
    bytes.encode_u32(16, 0x4E4F534A)
    bytes.append_array(json_bytes)
    var binary_chunk_header := PackedByteArray()
    binary_chunk_header.resize(8)
    binary_chunk_header.encode_u32(0, binary.size())
    binary_chunk_header.encode_u32(4, 0x004E4942)
    bytes.append_array(binary_chunk_header)
    bytes.append_array(binary)
    return bytes

func _run() -> void:
    config_path = ProjectSettings.globalize_path("user://avatar_profile.cfg")
    if FileAccess.file_exists(config_path):
        DirAccess.remove_absolute(config_path)

    presence = load("res://scenes/presence.tscn").instantiate()
    root.add_child(presence)
    await process_frame
    while not presence.window_ready:
        await process_frame

    var document := {
        "asset": {"version": "2.0", "generator": "Sovereign model import test"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": "AvatarRoot", "mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
        "buffers": [{"byteLength": 44}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962},
            {"buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
                "min": [-0.5, 0.0, 0.0], "max": [0.5, 1.0, 0.0]},
            {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        ],
    }
    var bytes := _make_glb(document)
    assert(presence._validate_glb_bytes(bytes), "valid self-contained GLB must pass the format gate")
    var packed: PackedScene = presence._load_glb_model_from_bytes(bytes)
    assert(packed != null, "valid GLB must load into a PackedScene")
    var instance: Node = packed.instantiate()
    assert(instance is Node3D, "imported avatar scene must have a Node3D root")
    assert(not instance.find_children("*", "MeshInstance3D", true, false).is_empty(), "imported GLB geometry must survive scene packing")
    instance.free()

    var external_uri_document := {
        "asset": {"version": "2.0"},
        "buffers": [{"byteLength": 4, "uri": "file:///etc/passwd"}],
    }
    assert(not presence._validate_glb_bytes(_make_glb(external_uri_document)),
            "GLB external file URIs must be rejected before import")
    var extension_document := {
        "asset": {"version": "2.0"},
        "extensionsRequired": ["KHR_draco_mesh_compression"],
    }
    assert(not presence._validate_glb_bytes(_make_glb(extension_document)),
            "GLB extensions must be rejected by the restricted import profile")
    var malformed := PackedByteArray([0, 1, 2, 3, 4])
    assert(not presence._validate_glb_bytes(malformed), "malformed GLB headers must be rejected")
    assert(presence._is_allowed_avatar_model_path("user://avatar_models/avatar-" + "a".repeat(64) + ".glb"),
            "only the content-addressed local avatar model path is accepted")
    assert(not presence._is_allowed_avatar_model_path("user://avatar_models/../../outside.glb"),
            "model preference paths must reject traversal")

    assert(presence._install_avatar_model_bytes(bytes), "valid GLB must install through the explicit local model path")
    assert(presence.avatar.model_root != null, "install must replace the procedural avatar")
    imported_model_path = presence.avatar_model_path
    assert(presence._is_allowed_avatar_model_path(imported_model_path), "installed model must use a content-addressed user path")
    assert(FileAccess.file_exists(ProjectSettings.globalize_path(imported_model_path)),
            "selected GLB must be stored locally for persistence")
    var stored_bytes := FileAccess.get_file_as_bytes(imported_model_path)
    var tampered_bytes := stored_bytes.duplicate()
    tampered_bytes[20] = tampered_bytes[20] ^ 1
    var tampered_file := FileAccess.open(imported_model_path, FileAccess.WRITE)
    tampered_file.store_buffer(tampered_bytes)
    tampered_file.close()
    assert(presence._load_glb_model_from_file(imported_model_path) == null,
            "content-addressed model files must reject tampering")
    var restored_file := FileAccess.open(imported_model_path, FileAccess.WRITE)
    restored_file.store_buffer(stored_bytes)
    restored_file.close()

    var restored_profile := load("res://profiles/default_avatar_profile.tres").duplicate(true) as SovereignAvatarProfile
    presence._load_avatar_preferences(restored_profile)
    assert(restored_profile.model_scene != null, "startup preference loading must restore the local GLB")
    assert(presence.avatar_model_path == imported_model_path, "startup must restore the same selected model path")

    presence._clear_avatar_model_selection()
    assert(presence.avatar.model_root == null, "Use base model must restore the procedural avatar")
    assert(presence.avatar_model_path.is_empty(), "clearing the model must clear the persisted selection")
    presence.queue_free()
    await process_frame
    if not imported_model_path.is_empty():
        DirAccess.remove_absolute(ProjectSettings.globalize_path(imported_model_path))
    if FileAccess.file_exists(config_path):
        DirAccess.remove_absolute(config_path)
    print("PASS: GLB import validation, external-resource rejection, local persistence, and model reset")
    quit(0)
