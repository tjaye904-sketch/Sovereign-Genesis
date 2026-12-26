extends Node

signal state_changed(state: String, message: String)

const STATUS_FILE := "sovereign-voice-agent.status"
const VALID_STATES := [
    "STARTING",
    "LISTENING",
    "CAPTURING",
    "TRANSCRIBING",
    "ROUTING",
    "PAUSED",
    "STOPPED",
    "ERROR",
]
const ACTIVE_STATES := ["LISTENING", "CAPTURING", "TRANSCRIBING", "ROUTING"]

var executable_path := ""
var runtime_directory := ""
var status_path := ""
var agent_pid := -1
var agent_state := "OFF"
var agent_message := "Voice capture is off."
var last_error := ""
var pending_action := ""


func _ready() -> void:
    configure_from_environment()
    refresh_status()


func configure_from_environment() -> void:
    executable_path = OS.get_environment("SOVEREIGN_VOICE_AGENT_BIN").strip_edges()
    runtime_directory = OS.get_environment("XDG_RUNTIME_DIR").strip_edges()
    status_path = runtime_directory.path_join(STATUS_FILE) if not runtime_directory.is_empty() else ""
    if executable_path.is_empty():
        _set_state("UNAVAILABLE", "Voice agent package is not installed or available on PATH.")
    elif runtime_directory.is_empty() or not DirAccess.dir_exists_absolute(runtime_directory):
        _set_state("UNAVAILABLE", "The private desktop runtime directory is unavailable.")
    else:
        _set_state("OFF", "Microphone off · voice capture is stopped.")


func configure_for_test(agent_path: String, runtime_dir: String) -> void:
    executable_path = agent_path
    runtime_directory = runtime_dir
    status_path = runtime_directory.path_join(STATUS_FILE)
    _set_state("OFF", "Microphone off · voice capture is stopped.")


func is_available() -> bool:
    return not executable_path.is_empty()         and FileAccess.file_exists(executable_path)         and not runtime_directory.is_empty()         and DirAccess.dir_exists_absolute(runtime_directory)


func is_running() -> bool:
    return agent_pid > 1 and agent_state != "OFF" and agent_state != "ERROR"


func is_active() -> bool:
    return agent_state in ACTIVE_STATES


func refresh_status() -> void:
    if not is_available():
        if agent_state != "UNAVAILABLE":
            _set_state("UNAVAILABLE", "Voice agent or private runtime directory is unavailable.")
        return

    if not FileAccess.file_exists(status_path):
        if agent_pid > 1 and _control("check", agent_pid):
            if agent_state not in ["STOPPING", "STOPPED", "PAUSED"]:
                _set_state("STARTING", "Voice agent starting · Core authorization is checked before capture.")
            return
        agent_pid = -1
        _set_state("OFF", "Microphone off · voice capture is stopped.")
        return

    var file := FileAccess.open(status_path, FileAccess.READ)
    if file == null:
        _set_state("ERROR", "Voice status is not readable; capture state cannot be confirmed.")
        return
    if file.get_length() < 4 or file.get_length() > 128:
        file.close()
        _set_state("ERROR", "Voice status record is invalid; capture state cannot be confirmed.")
        return
    var record := file.get_as_text().strip_edges()
    file.close()

    var fields := record.split(":")
    if fields.size() != 2 or not fields[0].is_valid_int() or fields[1] not in VALID_STATES:
        _set_state("ERROR", "Voice status record is invalid; capture state cannot be confirmed.")
        return

    var candidate_pid := int(fields[0])
    if candidate_pid <= 1:
        _set_state("ERROR", "Voice status contains an invalid process identifier.")
        return

    if not _control("check", candidate_pid):
        if fields[1] == "ERROR":
            agent_pid = -1
            pending_action = ""
            _set_state("ERROR", "Voice agent could not initialize. Check Core microphone authorization and local model configuration.")
        else:
            agent_pid = -1
            pending_action = ""
            _set_state("OFF", "Microphone off · voice capture is stopped.")
        return

    agent_pid = candidate_pid
    if pending_action == "pause" and fields[1] != "PAUSED":
        _set_state("PAUSING", "Pausing microphone · waiting for PipeWire to stop.")
        return
    if pending_action == "resume" and fields[1] not in ACTIVE_STATES:
        _set_state("RESUMING", "Resuming voice agent · rechecking Core microphone authorization.")
        return
    if pending_action == "stop" and fields[1] != "STOPPED":
        _set_state("STOPPING", "Stopping microphone and voice agent.")
        return
    pending_action = ""
    match fields[1]:
        "STARTING":
            _set_state("STARTING", "Starting voice agent · microphone authorization is checked before capture.")
        "LISTENING":
            _set_state("LISTENING", "MICROPHONE ACTIVE · local wake-word listening.")
        "CAPTURING":
            _set_state("CAPTURING", "MICROPHONE ACTIVE · capturing a local voice command.")
        "TRANSCRIBING":
            _set_state("TRANSCRIBING", "MICROPHONE ACTIVE · processing the local command.")
        "ROUTING":
            _set_state("ROUTING", "MICROPHONE ACTIVE · routing the local command to Sovereign.")
        "PAUSED":
            _set_state("PAUSED", "MICROPHONE OFF · PipeWire recorder stopped and reaped.")
        "STOPPED":
            _set_state("STOPPED", "Stopping voice agent · confirming process exit.")
        "ERROR":
            _set_state("ERROR", "Voice agent reported an initialization or runtime error.")


func start_agent() -> bool:
    if not is_available():
        _set_state("UNAVAILABLE", "Voice agent or private runtime directory is unavailable.")
        return false

    refresh_status()
    if agent_pid > 1:
        return false

    # Remove only the fixed stale status entry after proving no agent owns it.
    if FileAccess.file_exists(status_path):
        var remove_error := DirAccess.remove_absolute(status_path)
        if remove_error != OK:
            _set_state("ERROR", "Presence could not clear a stale voice status record safely.")
            return false

    var pid := OS.create_process(executable_path, PackedStringArray(), false)
    if pid <= 1:
        _set_state("ERROR", "Presence could not start the local voice agent.")
        return false

    agent_pid = pid
    last_error = ""
    pending_action = "start"
    _set_state("STARTING", "Starting voice agent · Core authorization is checked before capture.")
    return true


func pause_agent() -> bool:
    return _send_control("pause", "PAUSING", "Pausing microphone · waiting for PipeWire to stop.")


func resume_agent() -> bool:
    return _send_control("resume", "RESUMING", "Resuming voice agent · Core microphone authorization will be checked again.")


func stop_agent() -> bool:
    return _send_control("stop", "STOPPING", "Stopping microphone and voice agent.")


func _send_control(action: String, transition: String, message: String) -> bool:
    if agent_pid <= 1 or not _control(action, agent_pid):
        refresh_status()
        return false
    pending_action = action
    _set_state(transition, message)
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


func _set_state(next_state: String, message: String) -> void:
    if agent_state == next_state and agent_message == message:
        return
    agent_state = next_state
    agent_message = message
    state_changed.emit(agent_state, agent_message)
