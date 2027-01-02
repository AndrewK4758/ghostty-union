cmake_minimum_required(VERSION 3.24)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ghostty-union-mobile-core VERSION 1.0.0 LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    enable_testing()
endif()

set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

if(MSVC)
    set(MOBILE_CORE_WARN_FLAGS /W4 /permissive- /Zc:__cplusplus)
else()
    set(MOBILE_CORE_WARN_FLAGS -Wall -Wextra -Wpedantic)
endif()

if(NOT TARGET ghostty-union-proto)
    set(GHOSTTY_UNION_PROTO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../proto" "${CMAKE_CURRENT_BINARY_DIR}/proto_build")
endif()

add_library(ghostty-union-mobile-core STATIC
    src/ProtoBridge.cpp
    src/TerminalBridge.cpp
    src/TerminalMouseEncoder.cpp
    src/TerminalRenderPacker.cpp
    src/FileTransferBridge.cpp
    src/MobileSessionCore.cpp
    src/MobileCoreC.cpp
)
set_target_properties(ghostty-union-mobile-core PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
target_compile_features(ghostty-union-mobile-core PUBLIC cxx_std_20)
target_include_directories(ghostty-union-mobile-core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(ghostty-union-mobile-core PUBLIC
    ghostty-union-proto
)
target_compile_options(ghostty-union-mobile-core PRIVATE ${MOBILE_CORE_WARN_FLAGS})

option(GHOSTTY_UNION_MOBILE_CORE_BUILD_TESTS "Build mobile-core unit tests" ON)

if(GHOSTTY_UNION_MOBILE_CORE_BUILD_TESTS AND NOT ANDROID)
    get_filename_component(_GU_MOBILE_VECTORS_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/../../mobile/test-vectors" ABSOLUTE)

    function(ghostty_union_add_mobile_core_test test_name source_file)
        add_executable("${test_name}" "${source_file}")
        set_target_properties("${test_name}" PROPERTIES
            AUTOMOC OFF
            AUTOUIC OFF
            AUTORCC OFF
        )
        target_link_libraries("${test_name}" PRIVATE ghostty-union-mobile-core)
        target_compile_options("${test_name}" PRIVATE ${MOBILE_CORE_WARN_FLAGS})
        add_test(NAME "${test_name}" COMMAND "${test_name}")

        set(_iso_root "${CMAKE_CURRENT_BINARY_DIR}/mobile-core-test-iso/${test_name}")
        file(MAKE_DIRECTORY "${_iso_root}/home")
        file(MAKE_DIRECTORY "${_iso_root}/run")
        set(_env
            "HOME=${_iso_root}/home"
            "ZDOTDIR=${_iso_root}/home"
            "XDG_CONFIG_HOME=${_iso_root}/xdg-config"
            "XDG_DATA_HOME=${_iso_root}/xdg-data"
            "XDG_CACHE_HOME=${_iso_root}/xdg-cache"
            "XDG_STATE_HOME=${_iso_root}/xdg-state"
            "XDG_RUNTIME_DIR=${_iso_root}/run"
        )
        set_tests_properties("${test_name}" PROPERTIES
            TIMEOUT 60
            ENVIRONMENT "${_env}"
        )
    endfunction()

    ghostty_union_add_mobile_core_test(mobile_core_c_abi_test tests/mobile_core_c_abi_test.cpp)
    ghostty_union_add_mobile_core_test(mobile_core_session_test tests/mobile_core_session_test.cpp)
    ghostty_union_add_mobile_core_test(mobile_core_vectors_test tests/mobile_core_vectors_test.cpp)
    target_compile_definitions(mobile_core_vectors_test PRIVATE
        "GHOSTTY_UNION_TEST_VECTORS_DIR=\"${_GU_MOBILE_VECTORS_DIR}\""
    )
endif()
