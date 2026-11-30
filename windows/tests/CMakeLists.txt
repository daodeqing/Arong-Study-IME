cmake_minimum_required(VERSION 3.25)

# Also usable without the TSF DLL, the Windows SDK or the engine.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(MsimeTsfLocalPolicyTests LANGUAGES CXX)
    enable_testing()
    # windows/CMakeLists.txt sets this for the in-tree build; the sources and headers are UTF-8.
    if(MSVC)
        add_compile_options(/utf-8)
    endif()
endif()

add_executable(test_vim_mode vim_mode.cpp ../src/Key/VimMode.cpp)
target_include_directories(test_vim_mode PRIVATE ../src)
target_compile_features(test_vim_mode PRIVATE cxx_std_17)
add_test(NAME vim_mode COMMAND test_vim_mode)

add_executable(test_client_fallback client_fallback.cpp)
target_include_directories(test_client_fallback PRIVATE ../src)
target_compile_features(test_client_fallback PRIVATE cxx_std_17)
add_test(NAME client_fallback COMMAND test_client_fallback)

add_executable(test_key_repeat_guard key_repeat_guard.cpp)
target_include_directories(test_key_repeat_guard PRIVATE ../src)
target_compile_features(test_key_repeat_guard PRIVATE cxx_std_17)
add_test(NAME key_repeat_guard COMMAND test_key_repeat_guard)

add_executable(test_caps_lock_punctuation_policy caps_lock_punctuation_policy.cpp)
target_include_directories(test_caps_lock_punctuation_policy PRIVATE ../src)
target_compile_features(test_caps_lock_punctuation_policy PRIVATE cxx_std_17)
add_test(NAME caps_lock_punctuation_policy COMMAND test_caps_lock_punctuation_policy)

add_executable(test_caps_lock_input_policy caps_lock_input_policy.cpp)
target_include_directories(test_caps_lock_input_policy PRIVATE ../src)
target_compile_features(test_caps_lock_input_policy PRIVATE cxx_std_17)
add_test(NAME caps_lock_input_policy COMMAND test_caps_lock_input_policy)

add_executable(test_commit_candidate_and_continue_payload commit_candidate_and_continue_payload.cpp)
target_include_directories(test_commit_candidate_and_continue_payload PRIVATE ../src)
target_compile_features(test_commit_candidate_and_continue_payload PRIVATE cxx_std_17)
add_test(NAME commit_candidate_and_continue_payload COMMAND test_commit_candidate_and_continue_payload)

add_executable(test_punctuation_commit_text punctuation_commit_text.cpp)
target_include_directories(test_punctuation_commit_text PRIVATE ../src)
target_compile_features(test_punctuation_commit_text PRIVATE cxx_std_17)
add_test(NAME punctuation_commit_text COMMAND test_punctuation_commit_text)

add_executable(test_input_state_shortcuts input_state_shortcuts.cpp)
target_compile_features(test_input_state_shortcuts PRIVATE cxx_std_17)
target_compile_definitions(test_input_state_shortcuts PRIVATE MSIME_SHORTCUT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../engine/contracts/tests/input_state_shortcuts.json")
add_test(NAME input_state_shortcuts COMMAND test_input_state_shortcuts)

# The classifier and the event queue are compiled into this target directly:
# they must stay free of TSF and DLL lifecycle dependencies.
add_executable(test_statistics statistics.cpp ../src/Statistics/char_classify.cpp)
target_include_directories(test_statistics PRIVATE ../src)
target_compile_features(test_statistics PRIVATE cxx_std_17)
add_test(NAME statistics COMMAND test_statistics)

add_executable(test_key_focus_recovery key_focus_recovery.cpp)
target_include_directories(test_key_focus_recovery PRIVATE ../src)
target_compile_features(test_key_focus_recovery PRIVATE cxx_std_17)
add_test(NAME key_focus_recovery COMMAND test_key_focus_recovery)

add_executable(test_deferred_key_failure_policy deferred_key_failure_policy.cpp)
target_include_directories(test_deferred_key_failure_policy PRIVATE ../src)
target_compile_features(test_deferred_key_failure_policy PRIVATE cxx_std_17)
add_test(NAME deferred_key_failure_policy COMMAND test_deferred_key_failure_policy)

add_executable(test_caret_anchor_policy caret_anchor_policy.cpp)
target_include_directories(test_caret_anchor_policy PRIVATE ../src)
target_compile_features(test_caret_anchor_policy PRIVATE cxx_std_17)
add_test(NAME caret_anchor_policy COMMAND test_caret_anchor_policy)

add_executable(test_focus_announcement_policy focus_announcement_policy.cpp)
target_include_directories(test_focus_announcement_policy PRIVATE ../src)
target_compile_features(test_focus_announcement_policy PRIVATE cxx_std_17)
add_test(NAME focus_announcement_policy COMMAND test_focus_announcement_policy)

# Exercise the production reconnect sequencing without loading a TIP into a host.
# Regenerate the fixture when either handler changes, so a missing recovery step
# cannot be hidden by a copied implementation in the test.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(reconnect_window_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_WindowProc.cpp")
set(reconnect_key_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyEventSink_DeferredKeys.cpp")
set(reconnect_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_reconnect_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${reconnect_window_source}" "${reconnect_key_source}" "${reconnect_fixture_generator}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${reconnect_fixture_generator}"
        "${reconnect_window_source}" "${reconnect_key_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/reconnect_recovery_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_reconnect_recovery reconnect_recovery.cpp)
target_include_directories(test_reconnect_recovery PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_reconnect_recovery PRIVATE cxx_std_17)
add_test(NAME reconnect_recovery COMMAND test_reconnect_recovery)

# Healthy but delayed focus echoes must not reset the unsent first-key FIFO.
set(focus_activation_ipc_header "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.h")
set(focus_activation_ipc_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.cpp")
set(focus_activation_worker_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_IpcWorker.cpp")
set(focus_activation_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_focus_activation_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${focus_activation_ipc_header}" "${focus_activation_ipc_source}"
    "${focus_activation_worker_source}" "${focus_activation_fixture_generator}"
    "${CMAKE_CURRENT_SOURCE_DIR}/generate_commit_reply_fixture.py")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${focus_activation_fixture_generator}"
        "${focus_activation_ipc_header}" "${focus_activation_ipc_source}" "${focus_activation_worker_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/focus_activation_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_focus_activation_pending focus_activation_pending.cpp)
target_include_directories(test_focus_activation_pending PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_focus_activation_pending PRIVATE cxx_std_17)
add_test(NAME focus_activation_pending COMMAND test_focus_activation_pending)

# Compile the actual worker snapshot branches and owner-thread apply case.
set(input_state_worker_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_IpcWorker.cpp")
set(input_state_window_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_WindowProc.cpp")
set(input_state_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_input_state_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${input_state_worker_source}" "${input_state_window_source}" "${input_state_fixture_generator}"
    "${CMAKE_CURRENT_SOURCE_DIR}/generate_commit_reply_fixture.py")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${input_state_fixture_generator}"
        "${input_state_worker_source}" "${input_state_window_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/input_state_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_input_state_idempotency input_state_idempotency.cpp)
target_include_directories(test_input_state_idempotency PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_input_state_idempotency PRIVATE cxx_std_17)
add_test(NAME input_state_idempotency COMMAND test_input_state_idempotency)

# Link the same inline key classifier used by normal and queued TSF paths.
if(WIN32)
    add_executable(test_temporary_japanese_input temporary_japanese_input.cpp)
    target_include_directories(test_temporary_japanese_input PRIVATE ../src/Header)
    target_compile_features(test_temporary_japanese_input PRIVATE cxx_std_17)
    add_test(NAME temporary_japanese_input COMMAND test_temporary_japanese_input)
endif()

# Exercise the session-side commit-reply contract without loading a TIP into a host. The paths
# that decide what an unready committing reply costs are compiled from the production sources
# (see generate_commit_reply_fixture.py); only the pipe probe, the message window and the clock
# are doubles. Regenerate whenever one of those paths changes, so a removed step cannot hide
# behind a copy in the test.
set(commit_reply_ipc_header "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.h")
set(commit_reply_ipc_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.cpp")
set(commit_reply_ime_header "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME.h")
set(commit_reply_async_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_AsyncRequests.cpp")
set(commit_reply_session_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyHandlerEditSession.cpp")
set(commit_reply_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_commit_reply_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${commit_reply_ipc_header}" "${commit_reply_ipc_source}" "${commit_reply_ime_header}"
    "${commit_reply_async_source}" "${commit_reply_session_source}" "${commit_reply_fixture_generator}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${commit_reply_fixture_generator}"
        "${commit_reply_ipc_header}" "${commit_reply_ipc_source}" "${commit_reply_ime_header}"
        "${commit_reply_async_source}" "${commit_reply_session_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/commit_reply_types_source.h"
        "${CMAKE_CURRENT_BINARY_DIR}/commit_reply_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_commit_reply_not_ready commit_reply_not_ready.cpp)
target_include_directories(test_commit_reply_not_ready PRIVATE ../src "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_commit_reply_not_ready PRIVATE cxx_std_17)
add_test(NAME commit_reply_not_ready COMMAND test_commit_reply_not_ready)

add_executable(test_sentence_translation_keys sentence_translation_keys.cpp)
target_compile_features(test_sentence_translation_keys PRIVATE cxx_std_17)
add_test(NAME sentence_translation_keys COMMAND test_sentence_translation_keys)

add_executable(test_long_sentence_commit long_commit.cpp)
target_compile_features(test_long_sentence_commit PRIVATE cxx_std_17)
add_test(NAME long_sentence_commit COMMAND test_long_sentence_commit)
add_executable(test_sentence_auto_commit sentence_auto_commit.cpp)
target_compile_features(test_sentence_auto_commit PRIVATE cxx_std_17)
add_test(NAME sentence_auto_commit COMMAND test_sentence_auto_commit)

if(WIN32)
    add_executable(test_windows_core_hardening
        windows_core_hardening.cpp
        ../src/Candidate/EnumTfCandidates.cpp
        ../src/Compartment/Compartment.cpp
        ../src/IME/MetasequoiaIMEBaseStructure.cpp)
    target_include_directories(test_windows_core_hardening PRIVATE
        ../src
        ../src/Candidate
        ../src/Compartment
        ../src/Global
        ../src/Header
        ../src/IME
        ../src/Key)
    target_compile_features(test_windows_core_hardening PRIVATE cxx_std_17)
    target_link_libraries(test_windows_core_hardening PRIVATE ole32 oleaut32)
    add_test(NAME windows_core_hardening COMMAND test_windows_core_hardening)

    add_executable(test_windows_ipc_and_policy_hardening windows_ipc_and_policy_hardening.cpp)
    target_include_directories(test_windows_ipc_and_policy_hardening PRIVATE ../src)
    target_compile_features(test_windows_ipc_and_policy_hardening PRIVATE cxx_std_17)
    add_test(NAME windows_ipc_and_policy_hardening COMMAND test_windows_ipc_and_policy_hardening)
endif()
