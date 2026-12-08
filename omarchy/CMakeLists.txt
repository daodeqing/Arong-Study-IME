cmake_minimum_required(VERSION 3.25)

set(ARONG_VERSION "0.9.2")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../version.txt")
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../version.txt" ARONG_VERSION_LINES LIMIT_COUNT 1)
    list(GET ARONG_VERSION_LINES 0 ARONG_VERSION_RAW)
    string(STRIP "${ARONG_VERSION_RAW}" ARONG_VERSION_CLEAN)
    if(ARONG_VERSION_CLEAN MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+")
        set(ARONG_VERSION "${ARONG_VERSION_CLEAN}")
    endif()
endif()

project(fcitx5-arong-study VERSION ${ARONG_VERSION} LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

option(ARONG_BUILD_ADDON "Build the native Fcitx5 C++20 addon (requires Fcitx5Core and LibIMEPinyin)" ON)
option(ARONG_BUILD_CTL "Build the native arong-studyctl CLI (requires libsystemd and libcurl)" ON)
option(ARONG_BUILD_APP "Build the native Qt6 desktop settings application (requires Qt6 Widgets)" ON)
option(ARONG_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
set(ARONG_CET_JSON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../server/assets/vocabulary/cet.json"
    CACHE FILEPATH "Path to cet.json source dictionary")
set(ARONG_DEV_SPOKEN_TXT_PATH "${CMAKE_CURRENT_SOURCE_DIR}/data/arong_dev_spoken.txt"
    CACHE FILEPATH "Path to arong_dev_spoken.txt source dictionary")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json 3.2 REQUIRED)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)

set(ARONG_STRICT_WARNINGS -Wall -Wextra -Wpedantic -Werror)
set(ARONG_SANITIZER_FLAGS "")
if(ARONG_ENABLE_SANITIZERS)
    set(ARONG_SANITIZER_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all -g)
endif()

# Shared portable C++20 core library (linked by addon, ctl, app, and unit tests)
add_library(arong_study_core STATIC
    src/core/api_client.cpp
    src/core/config.cpp
    src/core/cet_dictionary.cpp
    src/core/sentence_state.cpp
    src/core/translator.cpp
)
set_target_properties(arong_study_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(arong_study_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(arong_study_core PUBLIC ARONG_STUDY_VERSION="${PROJECT_VERSION}")
target_link_libraries(arong_study_core
    PUBLIC
        nlohmann_json::nlohmann_json
        PkgConfig::CURL
        Threads::Threads
)
target_compile_options(arong_study_core PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
if(ARONG_ENABLE_SANITIZERS)
    target_link_options(arong_study_core PUBLIC ${ARONG_SANITIZER_FLAGS})
endif()

# Compile zero-copy mmap ACET v1 CET-4/6 binary dictionary at build time
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(ARONG_CET_BIN_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/cet.bin")
if(EXISTS "${ARONG_CET_JSON_PATH}")
    add_custom_command(
        OUTPUT "${ARONG_CET_BIN_OUTPUT}"
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_cet_bin.py"
            --input "${ARONG_CET_JSON_PATH}"
            --output "${ARONG_CET_BIN_OUTPUT}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_cet_bin.py"
            "${ARONG_CET_JSON_PATH}"
        COMMENT "Building zero-copy mmap CET-4/6 binary dictionary (cet.bin)"
        VERBATIM
    )
    add_custom_target(arong_cet_bin ALL DEPENDS "${ARONG_CET_BIN_OUTPUT}")
    install(FILES "${ARONG_CET_BIN_OUTPUT}" DESTINATION "${CMAKE_INSTALL_DATADIR}/arong-study-ime")
else()
    message(WARNING "ARONG_CET_JSON_PATH not found at ${ARONG_CET_JSON_PATH}; skipping cet.bin generation")
endif()

# Native C++20 CLI & zero-polling D-Bus watcher
if(ARONG_BUILD_CTL)
    if(NOT TARGET PkgConfig::LIBSYSTEMD)
        pkg_check_modules(LIBSYSTEMD REQUIRED IMPORTED_TARGET libsystemd)
    endif()
    add_executable(arong-studyctl src/ctl/main.cpp)
    target_link_libraries(arong-studyctl
        PRIVATE
            arong_study_core
            PkgConfig::LIBSYSTEMD
            PkgConfig::CURL
    )
    target_compile_options(arong-studyctl PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
    if(ARONG_ENABLE_SANITIZERS)
        target_link_options(arong-studyctl PRIVATE ${ARONG_SANITIZER_FLAGS})
    endif()
    install(TARGETS arong-studyctl RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()

# Native Qt6 Widgets desktop settings application
if(ARONG_BUILD_APP)
    if(NOT TARGET PkgConfig::LIBSYSTEMD)
        pkg_check_modules(LIBSYSTEMD REQUIRED IMPORTED_TARGET libsystemd)
    endif()
    find_package(Qt6 REQUIRED COMPONENTS Widgets)

    add_library(arong_study_app_lib STATIC
        src/app/settings_window.cpp
        src/app/settings_window.h
    )
    set_target_properties(arong_study_app_lib PROPERTIES AUTOMOC ON)
    target_include_directories(arong_study_app_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(arong_study_app_lib
        PUBLIC
            arong_study_core
            Qt6::Widgets
            PkgConfig::LIBSYSTEMD
    )
    target_compile_options(arong_study_app_lib PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
    if(ARONG_ENABLE_SANITIZERS)
        target_link_options(arong_study_app_lib PUBLIC ${ARONG_SANITIZER_FLAGS})
    endif()

    add_executable(arong-study-app src/app/main.cpp)
    target_link_libraries(arong-study-app PRIVATE arong_study_app_lib)
    target_compile_options(arong-study-app PRIVATE ${ARONG_STRICT_WARNINGS} ${ARONG_SANITIZER_FLAGS})
    if(ARONG_ENABLE_SANITIZERS)
        target_link_options(arong-study-app PRIVATE ${ARONG_SANITIZER_FLAGS})
    endif()
    install(TARGETS arong-study-app RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(FILES desktop/arong-study-ime.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    install(FILES desktop/arong-study-ime.svg DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
endif()

# Native Fcitx5 C++20 InputMethodEngineV3 addon
if(ARONG_BUILD_ADDON)
    find_package(ECM REQUIRED)
    set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH} ${CMAKE_MODULE_PATH})
    find_package(Fcitx5Core 5.1 REQUIRED)
    find_package(Fcitx5Module REQUIRED COMPONENTS DBus)
    find_package(LibIMEPinyin 1.1 REQUIRED)

    include("${FCITX_INSTALL_CMAKECONFIG_DIR}/Fcitx5Utils/Fcitx5CompilerSettings.cmake")

    add_library(arongstudy MODULE src/addon/arong_study_engine.cpp)
    set_target_properties(arongstudy PROPERTIES PREFIX "lib")
    target_link_libraries(arongstudy
        PRIVATE
            arong_study_core
            Fcitx5::Core
            Fcitx5::Config
            LibIME::Pinyin
            Fcitx5::Module::DBus
            PkgConfig::CURL
            nlohmann_json::nlohmann_json
    )
    target_compile_options(arongstudy PRIVATE -Wall -Wextra)
    if(DEFINED LIBIME_INSTALL_PKGDATADIR AND NOT LIBIME_INSTALL_PKGDATADIR STREQUAL "")
        target_compile_definitions(arongstudy PRIVATE LIBIME_INSTALL_PKGDATADIR="${LIBIME_INSTALL_PKGDATADIR}")
    else()
        target_compile_definitions(arongstudy PRIVATE LIBIME_INSTALL_PKGDATADIR="/usr/share/libime")
    endif()

    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/addon/arongstudy.conf.in"
        "${CMAKE_CURRENT_BINARY_DIR}/arongstudy-im.conf"
        @ONLY
    )
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/src/addon/arongstudy-addon.conf.in"
        "${CMAKE_CURRENT_BINARY_DIR}/arongstudy-addon.conf"
        @ONLY
    )

    install(TARGETS arongstudy DESTINATION "${FCITX_INSTALL_ADDONDIR}")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/arongstudy-im.conf"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/fcitx5/inputmethod"
            RENAME "arongstudy.conf")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/arongstudy-addon.conf"
            DESTINATION "${FCITX_INSTALL_PKGDATADIR}/addon"
            RENAME "arongstudy.conf")

    set(ARONG_DEV_SPOKEN_DICT_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/arong_dev_spoken.dict")
    set(ARONG_PINYINDICT_CMD "")
    if(TARGET LibIME::pinyindict)
        set(ARONG_PINYINDICT_CMD "$<TARGET_FILE:LibIME::pinyindict>")
    else()
        find_program(LIBIME_PINYINDICT_EXECUTABLE libime_pinyindict)
        if(LIBIME_PINYINDICT_EXECUTABLE)
            set(ARONG_PINYINDICT_CMD "${LIBIME_PINYINDICT_EXECUTABLE}")
        endif()
    endif()
    if(EXISTS "${ARONG_DEV_SPOKEN_TXT_PATH}" AND NOT ARONG_PINYINDICT_CMD STREQUAL "")
        add_custom_command(
            OUTPUT "${ARONG_DEV_SPOKEN_DICT_OUTPUT}"
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_libime_dict.py"
                --input "${ARONG_DEV_SPOKEN_TXT_PATH}"
                --output "${ARONG_DEV_SPOKEN_DICT_OUTPUT}"
                --pinyindict "${ARONG_PINYINDICT_CMD}"
            DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_libime_dict.py"
                "${ARONG_DEV_SPOKEN_TXT_PATH}"
            COMMENT "Building compiled LibIME supplementary dictionary (arong_dev_spoken.dict)"
            VERBATIM
        )
        add_custom_target(arong_dev_spoken_dict ALL DEPENDS "${ARONG_DEV_SPOKEN_DICT_OUTPUT}")
        install(FILES "${ARONG_DEV_SPOKEN_DICT_OUTPUT}" DESTINATION "${CMAKE_INSTALL_DATADIR}/arong-study-ime")
    else()
        message(WARNING "Skipping arong_dev_spoken.dict generation (txt=${ARONG_DEV_SPOKEN_TXT_PATH}, pinyindict=${ARONG_PINYINDICT_CMD})")
    endif()
endif()

# Install Omarchy 4 Quattro bar plugin files (non-symlink copy target for `omarchy plugin add --enable`)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/plugin/manifest.json")
    install(FILES
            plugin/manifest.json
            plugin/BarWidget.qml
            plugin/Panel.qml
            DESTINATION "${CMAKE_INSTALL_DATADIR}/arong-study-ime/omarchy-plugin")
    install(PROGRAMS
            plugin/scripts/setup
            DESTINATION "${CMAKE_INSTALL_DATADIR}/arong-study-ime/omarchy-plugin/scripts")
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
