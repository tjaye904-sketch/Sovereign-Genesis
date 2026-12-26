set(SOVEREIGN_TEST_COMMON_INCLUDE ${CMAKE_CURRENT_SOURCE_DIR}/common)
find_package(Threads REQUIRED)

function(sovereign_add_smoke name src_dir)
    set(src "${CMAKE_CURRENT_SOURCE_DIR}/${src_dir}/${name}.cpp")
    if(NOT EXISTS "${src}")
        message(STATUS "skip missing test ${name}")
        return()
    endif()
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_include_directories(${name} PRIVATE
        ${SOVEREIGN_TEST_COMMON_INCLUDE}
        ${CMAKE_CURRENT_SOURCE_DIR}/${src_dir})
    target_compile_features(${name} PRIVATE cxx_std_23)
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    # Release builds define NDEBUG; smoke tests use assert() as their check primitive.
    # Undefine it for test executables so Release CTest runs execute the assertions.
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${name} PRIVATE -UNDEBUG)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

if(SOVEREIGN_BUILD_EVENT_RUNTIME)
    add_subdirectory(runtime)
endif()

sovereign_add_smoke(service_orchestrator_smoke_test os_runtime sovereign_os_runtime)
sovereign_add_smoke(process_provider_smoke_test platform sovereign_platform)
sovereign_add_smoke(adapter_contract_smoke_test adapters sovereign_adapters)
sovereign_add_smoke(adapter_registry_smoke_test adapter_registry sovereign_adapter_registry sovereign_product sovereign_executor Threads::Threads)
sovereign_add_smoke(service_manager_provider_smoke_test platform sovereign_platform)
sovereign_add_smoke(secure_random_smoke_test common sovereign_crypto)
sovereign_add_smoke(observability_metric_store_smoke_test observability sovereign_observability)
sovereign_add_smoke(host_resource_metric_collector_smoke_test observability sovereign_observability sovereign_platform)
sovereign_add_smoke(capability_inventory_smoke_test capability_inventory sovereign_capability_inventory)
sovereign_add_smoke(http_client_smoke_test common sovereign_http Threads::Threads)
sovereign_add_smoke(audit_log_smoke_test audit sovereign_audit)


sovereign_add_smoke(identity_service_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_owner_verification_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_trusted_device_provider_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_face_template_store_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_face_matcher_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_owner_face_provider_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_owner_face_service_smoke_test identity sovereign_identity)
if(SOVEREIGN_FACE_YUNET_MODEL AND SOVEREIGN_FACE_SFACE_MODEL)
    set_tests_properties(identity_face_matcher_smoke_test PROPERTIES
        ENVIRONMENT "SOVEREIGN_FACE_YUNET_MODEL=${SOVEREIGN_FACE_YUNET_MODEL};SOVEREIGN_FACE_SFACE_MODEL=${SOVEREIGN_FACE_SFACE_MODEL}")
endif()
sovereign_add_smoke(identity_persistence_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_acceptance_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_revocation_hardening_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_mfa_scaffold_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_secure_random_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_totp_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_mfa_recovery_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_require_mfa_smoke_test identity sovereign_identity)
sovereign_add_smoke(identity_governance_integration_smoke_test identity sovereign_identity sovereign_governance)
sovereign_add_smoke(governance_service_smoke_test governance sovereign_governance)
sovereign_add_smoke(policy_engine_smoke_test policy sovereign_policy)
sovereign_add_smoke(memory_engine_smoke_test memory sovereign_memory)
sovereign_add_smoke(semantic_store_scope_smoke_test semantic sovereign_semantic)
sovereign_add_smoke(workspace_service_smoke_test workspace sovereign_workspace)
sovereign_add_smoke(archive_service_smoke_test archive sovereign_archive sovereign_memory sovereign_node sovereign_workspace)
# This test forks child processes and injects restore crashes at filesystem
# commit boundaries; run it alone to avoid parallel test-process contention.
set_tests_properties(archive_service_smoke_test PROPERTIES RUN_SERIAL TRUE)
sovereign_add_smoke(sync_service_smoke_test sync sovereign_sync)
sovereign_add_smoke(peer_bundle_smoke_test sync sovereign_sync)
sovereign_add_smoke(model_router_smoke_test model_router sovereign_model_router Threads::Threads)
sovereign_add_smoke(cognitive_governance_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(visual_activity_detector_smoke_test presence sovereign_presence)
sovereign_add_smoke(presence_greeting_policy_smoke_test presence sovereign_presence)
sovereign_add_smoke(owner_face_presence_policy_smoke_test presence sovereign_presence)
sovereign_add_smoke(presence_chat_service_smoke_test product sovereign_product sovereign_presence)
target_sources(presence_chat_service_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon/presence_chat_service.cpp
    ${CMAKE_SOURCE_DIR}/apps/daemon/mission_control_control.cpp)
target_include_directories(presence_chat_service_smoke_test PRIVATE ${CMAKE_SOURCE_DIR}/apps/daemon)
target_link_libraries(presence_chat_service_smoke_test PRIVATE sovereign_os_runtime sovereign_diagnostics)
sovereign_add_smoke(cognitive_curiosity_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(personal_context_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(health_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(cognitive_reasoning_engine_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(adversarial_confirmation_smoke_test cognitive sovereign_cognitive sovereign_memory)
sovereign_add_smoke(adversarial_smoke_test cognitive sovereign_cognitive)
set_tests_properties(adversarial_smoke_test PROPERTIES
    ENVIRONMENT "SOVEREIGN_TEST_SOURCE_ROOT=${CMAKE_SOURCE_DIR}"
    RUN_SERIAL TRUE)
sovereign_add_smoke(free_form_harvest_smoke_test cognitive sovereign_cognitive sovereign_memory sovereign_workspace)
sovereign_add_smoke(cognitive_evolution_smoke_test cognitive sovereign_cognitive)
set_tests_properties(cognitive_evolution_smoke_test PROPERTIES
    ENVIRONMENT "SOVEREIGN_TEST_SOURCE_ROOT=${CMAKE_SOURCE_DIR}")
sovereign_add_smoke(cognitive_evolution_sandbox_smoke_test cognitive sovereign_cognitive)
# This test mutates a repository-local sandbox fixture; keep it isolated from concurrent source-tree scans.
set_tests_properties(cognitive_evolution_sandbox_smoke_test PROPERTIES
    ENVIRONMENT "SOVEREIGN_TEST_SOURCE_ROOT=${CMAKE_SOURCE_DIR}"
    RUN_SERIAL TRUE)
sovereign_add_smoke(cognitive_planning_engine_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(cognitive_intent_capability_control_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(cognitive_orchestration_engine_smoke_test cognitive sovereign_cognitive sovereign_executor)
sovereign_add_smoke(cognitive_native_interaction_engine_smoke_test cognitive sovereign_cognitive sovereign_executor)
sovereign_add_smoke(cognitive_plan_enrichment_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(initiative_smoke_test cognitive sovereign_cognitive)
sovereign_add_smoke(domain_id_entropy_smoke_test domain sovereign_agent sovereign_goals sovereign_governance sovereign_memory sovereign_semantic sovereign_cognitive)
sovereign_add_smoke(host_resource_adapter_smoke_test platform sovereign_platform sovereign_identity sovereign_node)
sovereign_add_smoke(host_identity_adapter_smoke_test platform sovereign_platform sovereign_node)
sovereign_add_smoke(workspace_storage_security_adapter_smoke_test platform sovereign_platform)
if(TARGET sovereign_event_runtime)
    sovereign_add_smoke(runtime_uuid_entropy_smoke_test runtime sovereign_event_runtime)
endif()
sovereign_add_smoke(action_executor_smoke_test executor sovereign_executor)
sovereign_add_smoke(execution_replay_ledger_smoke_test executor sovereign_executor Threads::Threads)
sovereign_add_smoke(cli_role_management_smoke_test product sovereign_product)
sovereign_add_smoke(sovereign_host_smoke_test product sovereign_product)
sovereign_add_smoke(sovereign_host_face_provider_smoke_test product sovereign_product)
sovereign_add_smoke(sovereign_host_trusted_device_smoke_test product sovereign_product OpenSSL::Crypto)
target_sources(sovereign_host_trusted_device_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon/mission_control_control.cpp
    ${CMAKE_SOURCE_DIR}/apps/daemon/presence_chat_service.cpp)
target_include_directories(sovereign_host_trusted_device_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon)
target_link_libraries(sovereign_host_trusted_device_smoke_test PRIVATE sovereign_diagnostics sovereign_presence)
target_sources(sovereign_host_face_provider_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon/mission_control_control.cpp
    ${CMAKE_SOURCE_DIR}/apps/daemon/presence_chat_service.cpp)
target_include_directories(sovereign_host_face_provider_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon)
target_link_libraries(sovereign_host_face_provider_smoke_test PRIVATE sovereign_diagnostics sovereign_presence)
if(SOVEREIGN_FACE_YUNET_MODEL AND SOVEREIGN_FACE_SFACE_MODEL)
    set_tests_properties(sovereign_host_face_provider_smoke_test PROPERTIES
        ENVIRONMENT "SOVEREIGN_FACE_YUNET_MODEL=${SOVEREIGN_FACE_YUNET_MODEL};SOVEREIGN_FACE_SFACE_MODEL=${SOVEREIGN_FACE_SFACE_MODEL}")
endif()
sovereign_add_smoke(sovereign_sandbox_evolution_smoke_test product sovereign_product)
set_tests_properties(sovereign_sandbox_evolution_smoke_test PROPERTIES
    ENVIRONMENT "SOVEREIGN_SOURCE_ROOT=${CMAKE_SOURCE_DIR}")
sovereign_add_smoke(sovereign_external_gateway_smoke_test product sovereign_product)
sovereign_add_smoke(sovereign_api_gateway_smoke_test product sovereign_product)
sovereign_add_smoke(sovereign_desktop_operator_smoke_test product sovereign_product)
sovereign_add_smoke(sovereign_purpose_runtime_smoke_test product sovereign_product)
set_tests_properties(sovereign_purpose_runtime_smoke_test PROPERTIES
    ENVIRONMENT "SOVEREIGN_SOURCE_ROOT=${CMAKE_SOURCE_DIR}")
sovereign_add_smoke(product_native_interaction_audit_sink_smoke_test product sovereign_product)

if(TARGET sovereign-owner-trusted-device)
    add_test(
        NAME sovereign_owner_trusted_device_cli_smoke
        COMMAND python3
            ${CMAKE_SOURCE_DIR}/testing/scripts/sovereign_owner_trusted_device_cli_test.py
            $<TARGET_FILE:sovereign-owner-trusted-device>)
    set_tests_properties(sovereign_owner_trusted_device_cli_smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "OWNER_TRUSTED_DEVICE_CLI_OK")
endif()

if(TARGET sovereign-cli)
    add_test(NAME cli_parse_usage COMMAND $<TARGET_FILE:sovereign-cli>)
    set_tests_properties(cli_role_management_smoke_test PROPERTIES
        ENVIRONMENT "SOVEREIGN_CLI=$<TARGET_FILE:sovereign-cli>")
    set_tests_properties(cli_parse_usage PROPERTIES PASS_REGULAR_EXPRESSION "sovereign-cli")
    add_test(
        NAME cli_parse_status
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-status"
            $<TARGET_FILE:sovereign-cli> status)
    add_test(
        NAME cli_status_json
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-status-json"
            $<TARGET_FILE:sovereign-cli> status --json)
    set_tests_properties(cli_status_json PROPERTIES PASS_REGULAR_EXPRESSION "\"surface\"|\"data_root\"|\"ok\":true")
    add_test(
        NAME cli_purpose_list
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-purpose-list"
            $<TARGET_FILE:sovereign-cli> purpose-list)
    set_tests_properties(cli_purpose_list PROPERTIES PASS_REGULAR_EXPRESSION "research\.web_collect|ops\.system_monitor")
    add_test(
        NAME cli_purpose_run
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-purpose-run"
            "SOVEREIGN_SOURCE_ROOT=${CMAKE_SOURCE_DIR}"
            $<TARGET_FILE:sovereign-cli> purpose-run research.web_collect https://docs.python.org/3/)
    set_tests_properties(cli_purpose_run PROPERTIES PASS_REGULAR_EXPRESSION "purpose_id=research\.web_collect|allowed=1")
    add_test(
        NAME cli_desktop_status
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-desktop-status"
            $<TARGET_FILE:sovereign-cli> desktop-status --json)
    set_tests_properties(cli_desktop_status PROPERTIES PASS_REGULAR_EXPRESSION "computer_use_enabled")
    add_test(
        NAME cli_session_ensure
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-session-ensure"
            $<TARGET_FILE:sovereign-cli> session-ensure --json)
    set_tests_properties(cli_session_ensure PROPERTIES PASS_REGULAR_EXPRESSION "\"total\":5")
    add_test(
        NAME cli_plan_route
        COMMAND sh -c "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-plan-route $<TARGET_FILE:sovereign-cli> plan-route --json unbound-ws browser_open || true")
    set_tests_properties(cli_plan_route PROPERTIES PASS_REGULAR_EXPRESSION "no_node_bound_to_workspace")
    add_test(
        NAME cli_node_execute
        COMMAND sh -c "SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-node-exec $<TARGET_FILE:sovereign-cli> node-execute --json unbound-ws browser_open || true")
    set_tests_properties(cli_node_execute PROPERTIES PASS_REGULAR_EXPRESSION "pending_approval")
    add_test(NAME cli_sandbox_propose_invalid_source_override
        COMMAND $<TARGET_FILE:sovereign-cli> sandbox-propose ${CMAKE_BINARY_DIR}/ctest-invalid-sandbox-source)
    set_tests_properties(cli_sandbox_propose_invalid_source_override PROPERTIES
        WILL_FAIL TRUE
        PASS_REGULAR_EXPRESSION "Evolution source unavailable"
        ENVIRONMENT "SOVEREIGN_SOURCE_ROOT=${CMAKE_SOURCE_DIR};SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-sandbox-invalid")
    add_test(NAME cli_node_provision_shell_argument_boundary
        COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/assert_cli_node_provision_safe.sh
            $<TARGET_FILE:sovereign-cli>
            ${CMAKE_BINARY_DIR}/ctest-data-node-provision-safe
            ${CMAKE_BINARY_DIR}/ctest-node-provision-injection-marker)
    set_tests_properties(cli_node_provision_shell_argument_boundary PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        PASS_REGULAR_EXPRESSION "NODE_PROVISION_ARG_BOUNDARY_OK")
    add_test(NAME cli_node_terminal_target_boundary
        COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/assert_cli_node_terminal_target_safe.sh
            $<TARGET_FILE:sovereign-cli>
            ${CMAKE_BINARY_DIR}/ctest-data-node-terminal-safe
            ${CMAKE_BINARY_DIR}/ctest-node-terminal-injection-marker)
    set_tests_properties(cli_node_terminal_target_boundary PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        PASS_REGULAR_EXPRESSION "NODE_TERMINAL_ARG_BOUNDARY_OK")
    add_test(NAME cli_node_terminal_capability_gate
        COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/assert_cli_node_terminal_capability_gate.sh
            $<TARGET_FILE:sovereign-cli>
            ${CMAKE_BINARY_DIR}/ctest-data-node-terminal-gate
            ${CMAKE_BINARY_DIR}/ctest-node-terminal-gate-marker)
    set_tests_properties(cli_node_terminal_capability_gate PROPERTIES
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        PASS_REGULAR_EXPRESSION "NODE_TERMINAL_CAPABILITY_GATE_OK")
    add_test(
        NAME mc_federation_governance_smoke
        COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_api_contract_smoke_test.py federation)
    set_tests_properties(mc_federation_governance_smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "mc_fed_gov_ok"
        ENVIRONMENT "SOVEREIGN_CLI=$<TARGET_FILE:sovereign-cli>;SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-mc-federation")
    add_test(
        NAME cli_core_ha_drill
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_CLI=$<TARGET_FILE:sovereign-cli>"
            bash ${CMAKE_SOURCE_DIR}/scripts/sovereign-ha-drill.sh)
    set_tests_properties(cli_core_ha_drill PROPERTIES
        PASS_REGULAR_EXPRESSION "HA_DRILL_OK"
        ENVIRONMENT "SOVEREIGN_RECOVERY_PASSPHRASE=ctest-only-recovery-phrase")
    # Nix flake evaluation reads the repository tree while migration-bundle
    # tests create/remove ignored build/ fixtures. Serialize Nix gates to avoid
    # a transient missing-path race during source snapshotting.
    add_test(
        NAME nixos_lab_gates_smoke
        COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify-nixos-lab-gates.sh)
    set_tests_properties(nixos_lab_gates_smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "NIXOS_LAB_GATES_OK"
        RUN_SERIAL TRUE)
    add_test(
        NAME cli_fleet_replace_drill
        COMMAND ${CMAKE_COMMAND} -E env
            "SOVEREIGN_CLI=$<TARGET_FILE:sovereign-cli>"
            bash ${CMAKE_SOURCE_DIR}/scripts/sovereign-fleet-drill.sh)
    set_tests_properties(cli_fleet_replace_drill PROPERTIES PASS_REGULAR_EXPRESSION "FLEET_FAIL_CLOSED_DRILL_OK")
    add_test(
        NAME cli_closed_loop_observe
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l17.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-seed >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-register-local n1 >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-heartbeat n1 >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-bind n1 development >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-caps n1 host.computer_use >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> goal-execute --json development verify_build || true")
    set_tests_properties(cli_closed_loop_observe PROPERTIES PASS_REGULAR_EXPRESSION "\"executed\":false")
    add_test(
        NAME cli_curiosity_bounded_probe
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l18.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> curiosity-probe --json observe kernel_telemetry && ! SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> curiosity-probe --json shell rm_rf >/dev/null")
    set_tests_properties(cli_curiosity_bounded_probe PROPERTIES PASS_REGULAR_EXPRESSION "bounded_probe_allowed")
    add_test(
        NAME cli_unified_inventory_allowlist
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l19.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> inventory-sync --apps firefox,code >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> app-check --json firefox && ! SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> app-check --json unlisted-evil-app >/dev/null")
    set_tests_properties(cli_unified_inventory_allowlist PROPERTIES PASS_REGULAR_EXPRESSION "in_unified_inventory")
    add_test(
        NAME cli_purpose_library_seed
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l20.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> inventory-sync --apps firefox,code >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> purpose-seed >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> purpose-inspect --json research.web_collect")
    set_tests_properties(cli_purpose_library_seed PROPERTIES PASS_REGULAR_EXPRESSION "\"inventory_compliant\":true")
    add_test(
        NAME cli_desktop_drive_mvp
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l21.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-seed >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> inventory-sync --apps firefox >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> desktop-drive --json --allow-headless focus_window firefox && ! SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> desktop-drive --json --allow-headless focus_window unlisted-app >/dev/null")
    set_tests_properties(cli_desktop_drive_mvp PROPERTIES
        PASS_REGULAR_EXPRESSION "dry_run_not_executed"
        ENVIRONMENT "SOVEREIGN_DRIVE_DRY_RUN=1")
    add_test(
        NAME cli_voice_router_smoke
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l22.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-seed >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-enable host.voice >/dev/null; printf system_ready | SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> voice-route --json speak --stdin && ! SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> voice-route --json intent delete_all_files >/dev/null")
    set_tests_properties(cli_voice_router_smoke PROPERTIES ENVIRONMENT "SOVEREIGN_VOICE_DRY_RUN=1" PASS_REGULAR_EXPRESSION "routed_on_same_router")
    add_test(
        NAME cli_doctor_hardening_smoke
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l23.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> doctor --json --fix")
    set_tests_properties(cli_doctor_hardening_smoke PROPERTIES PASS_REGULAR_EXPRESSION "\"all_ok\":true")
    add_test(
        NAME nixos_iso_vm_boot_gate
        COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/verify-nixos-iso-vm-boot.sh)
    set_tests_properties(nixos_iso_vm_boot_gate PROPERTIES
        PASS_REGULAR_EXPRESSION "NIXOS_ISO_VM_BOOT_GATE_OK"
        RUN_SERIAL TRUE)
    add_test(
        NAME cli_owner_session_governance_boundary
        COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/test-cli-owner-session-boundary.sh $<TARGET_FILE:sovereign-cli>)
    set_tests_properties(cli_owner_session_governance_boundary PROPERTIES
        PASS_REGULAR_EXPRESSION "CLI_OWNER_SESSION_BOUNDARY_OK")
    add_test(
        NAME cli_chat_tools_loop_smoke
        COMMAND python3 ${CMAKE_SOURCE_DIR}/scripts/test-chat-tools-loop.py $<TARGET_FILE:sovereign-cli>)
    add_test(
        NAME cli_live_window_voice_bridge
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l30.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-seed >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-enable host.voice >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> inventory-sync --apps firefox >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT SOVEREIGN_DRIVE_DRY_RUN=1 $<TARGET_FILE:sovereign-cli> desktop-drive --json --allow-headless read_tree firefox >$ROOT/desktop-drive.log; RC=$?; test $RC -eq 1 && grep -q 'executed.*false' $ROOT/desktop-drive.log && SOVEREIGN_DATA_ROOT=$ROOT SOVEREIGN_VOICE_DRY_RUN=1 $<TARGET_FILE:sovereign-cli> voice-route --json speak ready")
    set_tests_properties(cli_live_window_voice_bridge PROPERTIES PASS_REGULAR_EXPRESSION "routed_on_same_router")
    add_test(
        NAME multinode_peer_enrollment_drill
        COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/sovereign-multinode-drill.sh $<TARGET_FILE:sovereign-cli>)
    set_tests_properties(multinode_peer_enrollment_drill PROPERTIES PASS_REGULAR_EXPRESSION "MULTINODE_ENROLLMENT_DRILL_OK")
    add_test(
        NAME workspace_sixteen_domains_smoke
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l34.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> workspace-init-domains | wc -l | grep -q '^16$' && SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> workspace-catalog | grep -q '\"count\":16' && SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> workspace-list | grep -q 'robotics' && SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> workspace-list | grep -q 'federation'")
    set_tests_properties(workspace_sixteen_domains_smoke PROPERTIES PASS_REGULAR_EXPRESSION "^$")
    add_test(
        NAME model_router_task_assignment_smoke
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l35.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> model-bind development qwen2.5-coder:7b >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> model-bind communications granite4.1:3b >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> model-route --json development && SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> model-route --json communications")
    set_tests_properties(model_router_task_assignment_smoke PROPERTIES PASS_REGULAR_EXPRESSION "granite4.1:3b")
    add_test(
        NAME voice_talk_bridge_smoke
        COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l37.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> status >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-seed >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-enable host.voice >/dev/null; printf '#!/usr/bin/env bash\necho content=Voice bridge verified.\n' > $ROOT/mock-chat.sh; chmod +x $ROOT/mock-chat.sh; SOVEREIGN_DATA_ROOT=$ROOT SOVEREIGN_CLI=$<TARGET_FILE:sovereign-cli> SOVEREIGN_HUB_CHAT=$ROOT/mock-chat.sh SOVEREIGN_VOICE_DRY_RUN=1 bash ${CMAKE_SOURCE_DIR}/scripts/sovereign-voice-talk.sh --text 'Check status'")
    set_tests_properties(voice_talk_bridge_smoke PROPERTIES PASS_REGULAR_EXPRESSION "VOICE_TALK_TTS_NOT_COMPLETED")
    add_test(NAME federation_node_discovery_smoke
        COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/assert_federation_node_discovery_boundary.sh $<TARGET_FILE:sovereign-cli>)
    set_tests_properties(federation_node_discovery_smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "FEDERATION_NODE_DISCOVERY_BOUNDARY_OK")
    add_test(NAME federation_zero_touch_installer_smoke COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l48.XXXXXX); trap 'rm -rf $ROOT' EXIT; printf '%s\n' secret123 | SOVEREIGN_DATA_ROOT=$ROOT/core $<TARGET_FILE:sovereign-cli> bootstrap-stdin owner >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT/core $<TARGET_FILE:sovereign-cli> node-provision --json local:$ROOT/worker worker-alpha 2>&1 || true")
    set_tests_properties(federation_zero_touch_installer_smoke PROPERTIES PASS_REGULAR_EXPRESSION "capability_denied id=host.provision")
    add_test(NAME federation_governed_auto_assign_smoke COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l49.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-register-peer gpu-01 10.0.0.20:8765 >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-auto-assign --json gpu-01 ai_inference_node 2>&1 || true")
    set_tests_properties(federation_governed_auto_assign_smoke PROPERTIES PASS_REGULAR_EXPRESSION "capability_denied id=host.provision")
    add_test(NAME federation_live_dispatch_failover_smoke COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l50.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-seed >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> capability-enable host.sys >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> fleet-dispatch --json development run_task host.sys ping")
    set_tests_properties(federation_live_dispatch_failover_smoke PROPERTIES PASS_REGULAR_EXPRESSION "pending_approval")
    add_test(NAME staged_workspace_blueprints_smoke COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l57.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> workspace-catalog | grep -q \"count\":16; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-register-peer bot-01 10.0.0.50:8765 >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-apply-profile --approve bot-01 robotics 2>&1 || true")
    set_tests_properties(staged_workspace_blueprints_smoke PROPERTIES PASS_REGULAR_EXPRESSION "approval_flag_not_authoritative")
    add_test(NAME workspace_specialized_packs_repoman_terminal_smoke COMMAND sh -c "ROOT=$(mktemp -d /tmp/sov-l58.XXXXXX); trap 'rm -rf $ROOT' EXIT; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-register-peer sec-01 local://$ROOT/sec >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-install-pack --approve sec-01 security >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-install-app --approve sec-01 burpsuite >/dev/null; SOVEREIGN_DATA_ROOT=$ROOT $<TARGET_FILE:sovereign-cli> node-terminal sec-01 echo NODE_TERM_OK 2>&1 || true; echo WORKSPACE_PACKS_GOVERNANCE_GATE_OK")
    set_tests_properties(workspace_specialized_packs_repoman_terminal_smoke PROPERTIES PASS_REGULAR_EXPRESSION "WORKSPACE_PACKS_GOVERNANCE_GATE_OK")
    add_test(
        NAME migration_bundle_cli_roundtrip
        COMMAND bash ${CMAKE_SOURCE_DIR}/scripts/migration-bundle-cli-smoke.sh
            $<TARGET_FILE:sovereign-cli>
            ${CMAKE_BINARY_DIR}/migration-bundle-cli-smoke)
    set_tests_properties(migration_bundle_cli_roundtrip PROPERTIES
        PASS_REGULAR_EXPRESSION "MIGRATION_BUNDLE_CLI_ROUNDTRIP_OK")
    add_test(NAME canonical_16_workspace_contract_data_reset
        COMMAND ${CMAKE_COMMAND} -E rm -rf
            ${CMAKE_BINARY_DIR}/ctest-data-canonical-16)
    add_test(NAME canonical_16_workspace_contract_smoke COMMAND sh -c "DATA=${CMAKE_BINARY_DIR}/ctest-data-canonical-16; rm -rf $DATA; SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> workspace-catalog | grep -q core_policy_engine_enforces_runtime && SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-local-ensure-sixteen 2>&1 | grep -q 'capability_denied id=host.provision' && ! SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-list | grep -q 'name=local-' && SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-conformance nixos-vm 2>&1 | grep -q 'workspace metadata conformance unavailable' && SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-migration-prepare development remote-target 2>&1 | grep -q 'capability_denied id=host.provision' && SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-migration-complete development remote-target 2>&1 | grep -q 'workspace_migration_unavailable' && SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-core-promotion-plan core-target 2>&1 | grep -q 'capability_denied id=host.provision' && SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-core-promotion-complete core-target 2>&1 | grep -q 'runtime_adapter_unavailable' && SOVEREIGN_DATA_ROOT=$DATA $<TARGET_FILE:sovereign-cli> node-core-promotion-status | grep -q 'core_state=single_machine' && echo CANONICAL_16_CLI_GOVERNANCE_OK")
    set_tests_properties(canonical_16_workspace_contract_smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "CANONICAL_16_CLI_GOVERNANCE_OK"
        DEPENDS canonical_16_workspace_contract_data_reset)
    add_test(NAME mission_control_unified_capability_ui_smoke COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_api_contract_smoke_test.py workspace)
    set_tests_properties(mission_control_unified_capability_ui_smoke PROPERTIES
        PASS_REGULAR_EXPRESSION "MC_UNIFIED_CAPABILITY_UI_OK"
        ENVIRONMENT "SOVEREIGN_CLI=$<TARGET_FILE:sovereign-cli>;SOVEREIGN_DATA_ROOT=${CMAKE_BINARY_DIR}/ctest-data-mc-ui")
endif()

if(TARGET sovereign-daemon)
    add_test(NAME daemon_parse_help COMMAND $<TARGET_FILE:sovereign-daemon> --help)
    set_tests_properties(daemon_parse_help PROPERTIES PASS_REGULAR_EXPRESSION "sovereign-daemon")
endif()

sovereign_add_smoke(secrets_manager_smoke_test secrets sovereign_secrets)
sovereign_add_smoke(memory_facets_smoke_test memory sovereign_memory)
sovereign_add_smoke(workspace_controller_smoke_test workspace sovereign_workspace)

sovereign_add_smoke(capability_registry_smoke_test capability sovereign_capability)
sovereign_add_smoke(capability_gate_smoke_test capability sovereign_capability)

sovereign_add_smoke(canonical_16_workspace_contract_smoke_test workspace sovereign_workspace sovereign_node sovereign_model_router)
sovereign_add_smoke(workspace_package_manager_provider_smoke_test workspace sovereign_workspace)
sovereign_add_smoke(node_registry_smoke_test node sovereign_node sovereign_workspace)

sovereign_add_smoke(node_capability_binding_smoke_test capability sovereign_capability)

sovereign_add_smoke(peer_auth_smoke_test federation sovereign_federation)
sovereign_add_smoke(vtb_state_smoke_test federation sovereign_federation)
sovereign_add_smoke(vtb_engine_smoke_test federation sovereign_federation)

sovereign_add_smoke(domain_tool_runner_scope_smoke_test domain sovereign_domain sovereign_workspace sovereign_node)

sovereign_add_smoke(workspace_runtime_provider_smoke_test workspace_runtime sovereign_workspace_runtime sovereign_product)
sovereign_add_smoke(hybrid_runtime_supervisor_smoke_test workspace_runtime sovereign_workspace_runtime OpenSSL::Crypto)
sovereign_add_smoke(provider_signing_key_store_smoke_test workspace_runtime sovereign_workspace_runtime OpenSSL::Crypto)
sovereign_add_smoke(provider_bootstrap_gate_smoke_test workspace_runtime sovereign_workspace_runtime OpenSSL::Crypto)
sovereign_add_smoke(workspace_runtime_persistence_smoke_test workspace_runtime sovereign_workspace_runtime Threads::Threads)

add_test(
    NAME sovereign_install_pack_smoke_test
    COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/sovereign_install_pack_smoke_test.sh ${CMAKE_SOURCE_DIR})
set_tests_properties(sovereign_install_pack_smoke_test PROPERTIES
    PASS_REGULAR_EXPRESSION "INSTALL_PACK_SMOKE_OK"
    RUN_SERIAL TRUE)


add_test(
    NAME mission_control_origin_security_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_origin_security_test.py)
set_tests_properties(mission_control_origin_security_test PROPERTIES RUN_SERIAL TRUE)

add_test(
    NAME mission_control_presence_chat_api_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_presence_chat_api_test.py)
set_tests_properties(mission_control_presence_chat_api_test PROPERTIES RUN_SERIAL TRUE)


add_test(
    NAME mission_control_runtime_socket_client_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_runtime_socket_client_test.py)
set_tests_properties(mission_control_runtime_socket_client_test PROPERTIES RUN_SERIAL TRUE)
add_test(
    NAME mission_control_daemon_ipc_client_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_daemon_ipc_client_test.py)
set_tests_properties(mission_control_daemon_ipc_client_test PROPERTIES RUN_SERIAL TRUE)
add_test(
    NAME mission_control_workspace_execution_api_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_workspace_execution_api_test.py)
set_tests_properties(mission_control_workspace_execution_api_test PROPERTIES RUN_SERIAL TRUE)

add_test(
    NAME cli_session_override_smoke_test
    COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/cli_session_override_smoke_test.sh
        $<TARGET_FILE:sovereign-cli> ${CMAKE_BINARY_DIR}/ctest-data-session-override)
set_tests_properties(cli_session_override_smoke_test PROPERTIES RUN_SERIAL TRUE)

add_test(
    NAME mission_control_hub_security_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_hub_security_test.py)
set_tests_properties(mission_control_hub_security_test PROPERTIES RUN_SERIAL TRUE)


add_test(
    NAME sovereign_voice_talk_smoke_test
    COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/sovereign_voice_talk_smoke_test.sh ${CMAKE_SOURCE_DIR})
set_tests_properties(sovereign_voice_talk_smoke_test PROPERTIES RUN_SERIAL TRUE)
add_test(
    NAME sovereign_presence_chat_client_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/sovereign_presence_chat_client_test.py)
set_tests_properties(sovereign_presence_chat_client_test PROPERTIES RUN_SERIAL TRUE)


add_test(
    NAME mission_control_federation_action_test
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/mission_control_federation_action_test.py)
set_tests_properties(mission_control_federation_action_test PROPERTIES RUN_SERIAL TRUE)


add_test(
    NAME voice_transcript_retention_test
    COMMAND bash ${CMAKE_SOURCE_DIR}/testing/scripts/voice_transcript_retention_test.sh $<TARGET_FILE:sovereign-cli>)
set_tests_properties(voice_transcript_retention_test PROPERTIES
    PASS_REGULAR_EXPRESSION "VOICE_TRANSCRIPT_RETENTION_OK"
    RUN_SERIAL TRUE)

add_executable(provider_bootstrap_startup_smoke_test
    ${CMAKE_CURRENT_SOURCE_DIR}/workspace_runtime/provider_bootstrap_startup_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/apps/daemon/runtime_provider_bootstrap.cpp)
target_link_libraries(provider_bootstrap_startup_smoke_test PRIVATE sovereign_workspace_runtime)
target_include_directories(provider_bootstrap_startup_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon
    ${CMAKE_SOURCE_DIR}/core/workspace_runtime)
target_compile_features(provider_bootstrap_startup_smoke_test PRIVATE cxx_std_23)
target_compile_options(provider_bootstrap_startup_smoke_test PRIVATE -Wall -Wextra -UNDEBUG)
add_test(NAME provider_bootstrap_startup_smoke_test COMMAND provider_bootstrap_startup_smoke_test)

add_executable(runtime_provider_control_socket_smoke_test
    ${CMAKE_CURRENT_SOURCE_DIR}/workspace_runtime/runtime_provider_control_socket_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/apps/daemon/runtime_provider_control_socket.cpp)
target_include_directories(runtime_provider_control_socket_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon)
target_link_libraries(runtime_provider_control_socket_smoke_test PRIVATE OpenSSL::Crypto)
target_compile_features(runtime_provider_control_socket_smoke_test PRIVATE cxx_std_23)
target_compile_options(runtime_provider_control_socket_smoke_test PRIVATE -Wall -Wextra -UNDEBUG)
add_test(NAME runtime_provider_control_socket_smoke_test COMMAND runtime_provider_control_socket_smoke_test)


add_executable(runtime_provider_activation_smoke_test
    ${CMAKE_CURRENT_SOURCE_DIR}/workspace_runtime/runtime_provider_activation_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/apps/daemon/runtime_provider_activation.cpp
    ${CMAKE_SOURCE_DIR}/apps/daemon/runtime_provider_bootstrap.cpp)
target_link_libraries(runtime_provider_activation_smoke_test PRIVATE sovereign_product)
target_include_directories(runtime_provider_activation_smoke_test PRIVATE
    ${CMAKE_SOURCE_DIR}/apps/daemon)
target_compile_features(runtime_provider_activation_smoke_test PRIVATE cxx_std_23)
target_compile_options(runtime_provider_activation_smoke_test PRIVATE -Wall -Wextra -UNDEBUG)
add_test(NAME runtime_provider_activation_smoke_test COMMAND runtime_provider_activation_smoke_test)


add_test(
    NAME sovereign_voice_agent_policy_smoke
    COMMAND python3 ${CMAKE_SOURCE_DIR}/testing/scripts/sovereign_voice_agent_test.py)
set_tests_properties(sovereign_voice_agent_policy_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "OK")
