cmake_minimum_required(VERSION 3.24)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ghostty-union-proto VERSION 1.0.0 LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    enable_testing()
endif()

set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

option(GHOSTTY_UNION_PROTO_BUILD_VT "Build Zlib/libghostty-vt codecs and snapshot targets" ON)

if(NOT TARGET libsodium::libsodium)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBSODIUM QUIET IMPORTED_TARGET libsodium)
    endif()
    if(TARGET PkgConfig::LIBSODIUM)
        add_library(libsodium::libsodium ALIAS PkgConfig::LIBSODIUM)
    else()
        find_path(LIBSODIUM_INCLUDE_DIR
            NAMES sodium.h
            PATHS
                "$ENV{LIBSODIUM_PREFIX}/include"
                /usr/include
                /usr/local/include
                /opt/homebrew/include
            REQUIRED
        )
        find_library(LIBSODIUM_LIBRARY
            NAMES sodium libsodium
            PATHS
                "$ENV{LIBSODIUM_PREFIX}/lib"
                /usr/lib
                /usr/local/lib
                /opt/homebrew/lib
            REQUIRED
        )
        add_library(libsodium::libsodium UNKNOWN IMPORTED)
        set_target_properties(libsodium::libsodium PROPERTIES
            IMPORTED_LOCATION "${LIBSODIUM_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${LIBSODIUM_INCLUDE_DIR}"
        )
    endif()
endif()

if(MSVC)
    set(PROTO_WARN_FLAGS /W4 /permissive- /Zc:__cplusplus)
else()
    set(PROTO_WARN_FLAGS -Wall -Wextra -Wpedantic)
endif()

add_library(ghostty-union-proto-core STATIC
    src/CryptoUtil.cpp
    src/NoiseCipher.cpp
    src/NoiseHandshake.cpp
    src/NoisePeerSession.cpp
    src/NoisePeerHandshakes.cpp
    src/WireFrames.cpp
    src/WireFramesDecode.cpp
    src/LocalFrames.cpp
    src/PairingUri.cpp
    src/ResyncState.cpp
)
set_target_properties(ghostty-union-proto-core PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
target_compile_features(ghostty-union-proto-core PUBLIC cxx_std_20)
target_include_directories(ghostty-union-proto-core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(ghostty-union-proto-core PUBLIC
    libsodium::libsodium
)
target_compile_options(ghostty-union-proto-core PRIVATE ${PROTO_WARN_FLAGS})

if(GHOSTTY_UNION_PROTO_BUILD_VT)
    find_package(ZLIB REQUIRED)

    if(NOT TARGET ghostty-vt::ghostty-vt)
        find_package(ghostty-vt 1.0 CONFIG QUIET)
    endif()
    if(NOT TARGET ghostty-vt::ghostty-vt)
        if(NOT GHOSTTY_VT_INCLUDE_DIR)
            find_path(GHOSTTY_VT_INCLUDE_DIR
                NAMES ghostty/vt.h
                PATHS
                    "$ENV{GHOSTTY_VT_PREFIX}/include"
                    /usr/include
                    /usr/local/include
                    /opt/homebrew/include
                REQUIRED
            )
        endif()
        if(NOT GHOSTTY_VT_LIBRARY)
            find_library(GHOSTTY_VT_LIBRARY
                NAMES ghostty-vt libghostty-vt
                PATHS
                    "$ENV{GHOSTTY_VT_PREFIX}/lib"
                    /usr/lib
                    /usr/local/lib
                    /opt/homebrew/lib
                REQUIRED
            )
        endif()
    endif()

    add_library(ghostty-union-proto-vt STATIC
        src/ZlibCodec.cpp
        src/SnapshotStreamCodec.cpp
        src/SnapshotCodec.cpp
    )
    set_target_properties(ghostty-union-proto-vt PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    target_compile_features(ghostty-union-proto-vt PUBLIC cxx_std_20)
    target_link_libraries(ghostty-union-proto-vt PUBLIC
        ghostty-union-proto-core
        ZLIB::ZLIB
    )
    if(TARGET ghostty-vt::ghostty-vt)
        target_link_libraries(ghostty-union-proto-vt PUBLIC ghostty-vt::ghostty-vt)
    else()
        target_include_directories(ghostty-union-proto-vt PUBLIC ${GHOSTTY_VT_INCLUDE_DIR})
        target_link_libraries(ghostty-union-proto-vt PUBLIC ${GHOSTTY_VT_LIBRARY})
    endif()
    target_compile_options(ghostty-union-proto-vt PRIVATE ${PROTO_WARN_FLAGS})

    add_library(ghostty-union-proto INTERFACE)
    target_link_libraries(ghostty-union-proto INTERFACE
        ghostty-union-proto-core
        ghostty-union-proto-vt
    )
endif()

option(GHOSTTY_UNION_PROTO_BUILD_TESTS "Build protocol library unit tests" ON)

if(GHOSTTY_UNION_PROTO_BUILD_VT AND GHOSTTY_UNION_PROTO_BUILD_TESTS)
    function(ghostty_union_add_proto_test test_name source_file)
        add_executable("${test_name}" "${source_file}")
        set_target_properties("${test_name}" PROPERTIES
            AUTOMOC OFF
            AUTOUIC OFF
            AUTORCC OFF
        )
        target_link_libraries("${test_name}" PRIVATE ghostty-union-proto)
        target_compile_options("${test_name}" PRIVATE ${PROTO_WARN_FLAGS})
        add_test(NAME "${test_name}" COMMAND "${test_name}")

        set(_iso_root "${CMAKE_CURRENT_BINARY_DIR}/proto-test-iso/${test_name}")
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

    ghostty_union_add_proto_test(proto_noise_test tests/proto_noise_test.cpp)
    ghostty_union_add_proto_test(proto_codec_test tests/proto_codec_test.cpp)
    ghostty_union_add_proto_test(proto_resync_test tests/proto_resync_test.cpp)
    ghostty_union_add_proto_test(proto_snapshot_test tests/proto_snapshot_test.cpp)
endif()
