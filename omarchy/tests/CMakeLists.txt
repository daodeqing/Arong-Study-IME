add_executable(test_openai_url test_openai_url.cpp)
target_link_libraries(test_openai_url PRIVATE arong_study_core)
target_compile_options(test_openai_url PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
add_test(NAME omarchy_openai_url COMMAND test_openai_url)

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
target_link_libraries(test_translator PRIVATE arong_study_core)
target_compile_options(test_translator PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
target_compile_definitions(test_translator PRIVATE ARONG_TEST_CET_BIN="${CMAKE_BINARY_DIR}/cet.bin")
add_test(NAME omarchy_translator COMMAND test_translator)
