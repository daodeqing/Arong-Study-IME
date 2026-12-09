add_executable(test_openai_url test_openai_url.cpp)
target_link_libraries(test_openai_url PRIVATE arong_study_core)
target_compile_options(test_openai_url PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
add_test(NAME omarchy_openai_url COMMAND test_openai_url)

add_executable(test_paths test_paths.cpp)
target_link_libraries(test_paths PRIVATE arong_study_core)
target_compile_options(test_paths PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
add_test(NAME omarchy_paths COMMAND test_paths)

add_executable(test_config test_config.cpp)
target_link_libraries(test_config PRIVATE arong_study_core)
target_compile_options(test_config PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
add_test(NAME omarchy_config COMMAND test_config)

add_executable(test_cet_dictionary test_cet_dictionary.cpp)
target_link_libraries(test_cet_dictionary PRIVATE arong_study_core)
target_compile_options(test_cet_dictionary PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
target_compile_definitions(test_cet_dictionary PRIVATE
    ARONG_TEST_CET_BIN="${CMAKE_BINARY_DIR}/cet.bin"
    ARONG_TEST_BUILD_CET_SCRIPT="${CMAKE_SOURCE_DIR}/scripts/build_cet_bin.py"
)
add_test(NAME omarchy_cet_dictionary COMMAND test_cet_dictionary)

add_executable(test_sentence_state test_sentence_state.cpp)
target_link_libraries(test_sentence_state PRIVATE arong_study_core)
target_compile_options(test_sentence_state PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
add_test(NAME omarchy_sentence_state COMMAND test_sentence_state)

add_executable(test_translator test_translator.cpp)
target_link_libraries(test_translator PRIVATE arong_study_translator)
target_compile_options(test_translator PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
target_compile_definitions(test_translator PRIVATE ARONG_TEST_CET_BIN="${CMAKE_BINARY_DIR}/cet.bin")
add_test(NAME omarchy_translator COMMAND test_translator)

add_executable(test_api_client test_api_client.cpp)
target_link_libraries(test_api_client PRIVATE arong_study_core)
target_compile_options(test_api_client PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
if(ARONG_ENABLE_SANITIZERS)
    target_link_options(test_api_client PRIVATE ${ARONG_SANITIZER_FLAGS})
endif()
add_test(NAME omarchy_api_client COMMAND test_api_client)

if(ARONG_BUILD_APP)
    add_executable(test_settings_app test_settings_app.cpp ../src/app/resources.qrc)
    set_target_properties(test_settings_app PROPERTIES AUTOMOC ON AUTORCC ON)
    target_link_libraries(test_settings_app PRIVATE arong_study_app_lib Qt6::Test)
    target_compile_options(test_settings_app PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
    if(ARONG_ENABLE_SANITIZERS)
        target_link_options(test_settings_app PRIVATE ${ARONG_SANITIZER_FLAGS})
    endif()
    add_test(NAME omarchy_settings_app COMMAND test_settings_app)
    set_tests_properties(omarchy_settings_app PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
