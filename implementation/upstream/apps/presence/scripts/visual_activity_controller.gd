extends Node

signal state_changed(state: String, message: String)

const STATUS_FILE := "sovereign-visual-activity.status"
const VALID_STATES := [
    "STARTING",
    "CAMERA_PERMISSION_REQUESTED",
    "OWNER_FACE_VERIFICATION_ACTIVE",
    "OWNER_VERIFIED",
    "PERMISSION_GRANTED",
    "ACTIVE",
    "STOPPING",
    "STOPPED",
    "OWNER_PRESENCE_EXPIRED",
    "ERROR",
]
const PROMPT_MESSAGES := {
    0: "Follow the on-screen Owner face-verification prompt.",
    1: "Look straight at the camera.",
    2: "Turn your head to the left.",
    3: "Turn your head to the right.",
    4: "Tilt your head up.",
    5: "Tilt your head down.",
    6: "Return your head to the center.",
}

var executable_path := ""
var runtime_directory := ""
var status_path := ""
var owner_face_credential_id := ""
var face_threshold_qualified := false
var agent_pid := -1
var agent_state := "OFF"
var agent_message := "Owner visual presence is off · camera is not active."
var pending_action := ""
var disable_request: HTTPRequest


func _ready() -> void:
    disable_request = HTTPRequest.new()
    disable_request.timeout = 3.0
    disable_request.request_completed.connect(_on_disable_completed)
    add_child(disable_request)
    configure_from_environment()
    refresh_status()


func configure_from_environment() -> void:
    executable_path = OS.get_environment("SOVEREIGN_VISUAL_ACTIVITY_AGENT_BIN").strip_edges()
    owner_face_credential_id = OS.get_environment("SOVEREIGN_OWNER_FACE_CREDENTIAL_ID").strip_edges()
    face_threshold_qualified = OS.get_environment("SOVEREIGN_FACE_THRESHOLD_QUALIFIED").strip_edges() == "1"
    runtime_directory = OS.get_environment("XDG_RUNTIME_DIR").strip_edges()
    status_path = runtime_directory.path_join(STATUS_FILE) if not runtime_directory.is_empty() else ""

    if executable_path.is_empty():
        _set_state("UNAVAILABLE", "Visual activity helper package is not installed or available on PATH.")
    elif owner_face_credential_id.is_empty():
        _set_state("UNAVAILABLE", "Owner visual presence requires an enrolled face credential ID configured in NixOS.")
    elif not face_threshold_qualified:
        _set_state("UNAVAILABLE", "Owner face threshold qualification is not enabled. Camera access remains unavailable until the threshold is qualified.")
    elif runtime_directory.is_empty() or not DirAccess.dir_exists_absolute(runtime_directory):
        _set_state("UNAVAILABLE", "The private desktop runtime directory is unavailable.")
    else:
        _set_state("OFF", "Owner visual presence is off · camera is not active.")


func configure_for_test(agent_path: String, runtime_dir: String, credential_id: String = "owner-face-primary") -> void:
    executable_path = agent_path
    runtime_directory = runtime_dir
    status_path = runtime_directory.path_join(STATUS_FILE)
    owner_face_credential_id = credential_id
    face_threshold_qualified = true
    _set_state("OFF", "Owner visual presence is off · camera is not active.")


func is_available() -> bool:
    return not executable_path.is_empty() \
        and FileAccess.file_exists(executable_path) \
        and not owner_face_credential_id.is_empty() \
        and face_threshold_qualified \
        and not runtime_directory.is_empty() \
        and DirAccess.dir_exists_absolute(runtime_directory)


func is_running() -> bool:
    return agent_pid > 1 and agent_state not in ["OFF", "ERROR", "UNAVAILABLE"]


func is_active() -> bool:
    return agent_state == "ACTIVE"


func refresh_status() -> void:
    if not is_available():
        if agent_state != "UNAVAILABLE":
            _set_state("UNAVAILABLE", "Owner face credential, qualified threshold, visual helper, or private runtime directory is unavailable.")
        return

    if not FileAccess.file_exists(status_path):
        # The child PID is returned directly by OS.create_process. Retain that
        # process reference while its first private status record is being
        # published; the helper's control endpoint deliberately refuses to
        # signal any PID until its PID/start-time record exists.
        if agent_pid > 1 and OS.is_process_running(agent_pid):
            if pending_action == "stop":
                _set_state("STOPPING", "Waiting for the camera helper to publish its private identity before stopping.")
            else:
                _set_state("STARTING", "Starting Owner verification · Core checks camera capability and face-credential readiness before portal permission.")
            return
        agent_pid = -1
        pending_action = ""
        _set_state("OFF", "Owner visual presence is off · camera is not active.")
        return

    var file := FileAccess.open(status_path, FileAccess.READ)
    if file == null:
        _set_state("ERROR", "Visual activity status is unreadable; camera state cannot be confirmed.")
        return
    if file.get_length() < 4 or file.get_length() > 128:
        file.close()
        _set_state("ERROR", "Visual activity status record is invalid.")
        return
    var record := file.get_as_text().strip_edges()
    file.close()

    var fields := record.split(":")
    if fields.size() < 3 or fields.size() > 4:
        _set_state("ERROR", "Visual activity status record is invalid.")
        return
    if not fields[0].is_valid_int() or not fields[1].is_valid_int():
        _set_state("ERROR", "Visual activity status record is invalid.")
        return

    var candidate_pid := int(fields[0])
    var start_ticks := int(fields[1])
    var candidate_state := fields[2]
    var prompt_code := 0
    if fields.size() == 4:
        if not fields[3].is_valid_int():
            _set_state("ERROR", "Visual activity prompt status is invalid.")
            return
        prompt_code = int(fields[3])

    if candidate_pid <= 1 or start_ticks <= 0 \
        or candidate_state not in VALID_STATES \
        or prompt_code < 0 or prompt_code > 6 \
        or (candidate_state != "OWNER_FACE_VERIFICATION_ACTIVE" and prompt_code != 0):
        _set_state("ERROR", "Visual activity status record is invalid.")
        return

    if not _control("check", candidate_pid):
        agent_pid = -1
        pending_action = ""
        match candidate_state:
            "STOPPED":
                _set_state("OFF", "Owner visual presence is off · camera capture is stopped.")
            "OWNER_PRESENCE_EXPIRED":
                _disable_service()
                _set_state("OFF", "Owner face verification expired or was revoked. Camera capture is stopped; verify again to resume.")
            "ERROR":
                _disable_service()
                _set_state("ERROR", "Owner visual-presence helper exited with an error; Core disable was requested.")
            _:
                _disable_service()
                _set_state("ERROR", "Owner visual-presence helper exited unexpectedly; Core disable was requested.")
        return

    agent_pid = candidate_pid
    if pending_action == "stop" and candidate_state != "STOPPED":
        if _control("stop", candidate_pid):
            pending_action = "stop_sent"
            _set_state("STOPPING", "Stopping Owner visual presence and closing camera capture.")
        else:
            _set_state("STOPPING", "Waiting for the camera helper to accept the stop request.")
        return
    if pending_action == "stop_sent" and candidate_state != "STOPPED":
        _set_state("STOPPING", "Stopping Owner visual presence and closing camera capture.")
        return
    pending_action = ""

    match candidate_state:
        "STARTING":
            _set_state("STARTING", "Starting Owner verification · Core checks camera capability and face-credential readiness before portal permission.")
        "CAMERA_PERMISSION_REQUESTED":
            _set_state("CAMERA_PERMISSION_REQUESTED", "Waiting for your OS camera permission · no capture begins without the portal grant.")
        "OWNER_FACE_VERIFICATION_ACTIVE":
            _set_state("OWNER_FACE_VERIFICATION_ACTIVE", PROMPT_MESSAGES.get(prompt_code, PROMPT_MESSAGES[0]))
        "OWNER_VERIFIED":
            _set_state("OWNER_VERIFIED", "Owner face verified and bound to Core. Motion-only sampling is active; the current person is not identified. Verification expires automatically.")
        "PERMISSION_GRANTED":
            _set_state("PERMISSION_GRANTED", "OS camera permission granted · preparing the governed visual-presence session.")
        "ACTIVE":
            _set_state("ACTIVE", "OWNER SESSION ACTIVE · motion-only sampling; no images are sent to Core or saved.")
        "STOPPING":
            _set_state("STOPPING", "Stopping Owner visual presence and closing camera capture.")
        "STOPPED":
            _set_state("STOPPING", "Owner visual presence stopped · confirming camera helper exit.")
        "OWNER_PRESENCE_EXPIRED":
            _set_state("OWNER_PRESENCE_EXPIRED", "Owner face verification expired or was revoked · stopping camera capture.")
        "ERROR":
            _set_state("ERROR", "Owner visual-presence helper reported an initialization or runtime error.")


func start_agent() -> bool:
    if not is_available():
        _set_state("UNAVAILABLE", "Owner face credential, qualified threshold, visual helper, or private runtime directory is unavailable.")
        return false

    refresh_status()
    if agent_pid > 1:
        return false

    if FileAccess.file_exists(status_path):
        var remove_error := DirAccess.remove_absolute(status_path)
        if remove_error != OK:
            _set_state("ERROR", "Presence could not clear a stale visual-activity status record safely.")
            return false

    var pid := OS.create_process(
        executable_path,
        PackedStringArray(["--owner-face-presence", owner_face_credential_id]),
        false
    )
    if pid <= 1:
        _set_state("ERROR", "Presence could not start the Owner face-presence helper.")
        return false

    agent_pid = pid
    pending_action = "start"
    _set_state("STARTING", "Starting Owner verification · Core preflight runs before camera permission.")
    return true


func stop_agent() -> bool:
    if agent_pid <= 1:
        _disable_service()
        _set_state("OFF", "Owner visual presence is off · camera is not active.")
        return true
    if not FileAccess.file_exists(status_path):
        if OS.is_process_running(agent_pid):
            pending_action = "stop"
            _set_state("STOPPING", "Waiting for the camera helper to publish its private identity before stopping.")
            return true
        agent_pid = -1
        pending_action = ""
        _disable_service()
        _set_state("OFF", "Owner visual presence is off · camera is not active.")
        return true
    if not _control("stop", agent_pid):
        refresh_status()
        return false
    pending_action = "stop_sent"
    _set_state("STOPPING", "Stopping Owner visual presence and closing camera capture.")
    return true


func _control(action: String, pid: int) -> bool:
    if executable_path.is_empty() or pid <= 1:
        return false
    var output: Array[String] = []
    var result := OS.execute(
        executable_path,
        PackedStringArray(["--control", action, str(pid)]),
        output,
        true,
        false
    )
    return result == 0


func _disable_service() -> void:
    if disable_request == null:
        return
    if disable_request.get_http_client_status() != HTTPClient.STATUS_DISCONNECTED:
        return
    var host := OS.get_environment("SOVEREIGN_CAPS_HOST").strip_edges()
    if host.is_empty():
        host = "127.0.0.1"
    if host != "127.0.0.1":
        return
    var port := OS.get_environment("SOVEREIGN_CAPS_PORT").strip_edges()
    if port.is_empty():
        port = "8769"
    if not port.is_valid_int() or int(port) < 1 or int(port) > 65535:
        return
    var origin := "http://" + host + ":" + port
    var headers := PackedStringArray([
        "Content-Type: application/json",
        "Origin: " + origin,
    ])
    var body := JSON.stringify({
        "enabled": false,
        "portal_permission_confirmed": false,
    })
    var error := disable_request.request(
        origin + "/api/presence/visual/enable",
        headers,
        HTTPClient.METHOD_POST,
        body
    )
    if error != OK:
        push_warning("Presence could not request Core visual-presence disable after helper exit.")


func _on_disable_completed(_result: int, _code: int, _headers: PackedStringArray, _body: PackedByteArray) -> void:
    pass


func _set_state(next_state: String, message: String) -> void:
    if agent_state == next_state and agent_message == message:
        return
    agent_state = next_state
    agent_message = message
    state_changed.emit(agent_state, agent_message)
