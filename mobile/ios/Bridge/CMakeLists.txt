cmake_minimum_required(VERSION 3.24)
project(ghostty_union_ios_bridge VERSION 1.9.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
set(GHOSTTY_UNION_PROTO_BUILD_TESTS OFF CACHE BOOL "" FORCE)

# Honor explicit prebuilt static archives for iOS cross-compilation so
# libs/proto never falls back to host pkg-config / Homebrew libraries.
if(NOT TARGET libsodium::libsodium AND LIBSODIUM_INCLUDE_DIR AND LIBSODIUM_LIBRARY)
    add_library(libsodium::libsodium STATIC IMPORTED GLOBAL)
    set_target_properties(libsodium::libsodium PROPERTIES
        IMPORTED_LOCATION "${LIBSODIUM_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LIBSODIUM_INCLUDE_DIR}"
    )
endif()
if(NOT TARGET ghostty-vt::ghostty-vt AND GHOSTTY_VT_INCLUDE_DIR AND GHOSTTY_VT_LIBRARY)
    add_library(ghostty-vt::ghostty-vt STATIC IMPORTED GLOBAL)
    set_target_properties(ghostty-vt::ghostty-vt PROPERTIES
        IMPORTED_LOCATION "${GHOSTTY_VT_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${GHOSTTY_VT_INCLUDE_DIR}"
    )
endif()

if(NOT TARGET ghostty-vt::ghostty-vt)
    find_package(ghostty-vt 1.0 CONFIG QUIET)
endif()
if(NOT TARGET ghostty-vt::ghostty-vt)
    find_path(GHOSTTY_VT_INCLUDE_DIR
        NAMES ghostty/vt.h
        PATHS
            "$ENV{GHOSTTY_VT_PREFIX}/include"
            /usr/include
            /usr/local/include
            /opt/homebrew/include
        REQUIRED
    )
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

if(NOT TARGET ghostty-union-proto)
    add_subdirectory("${REPO_ROOT}/libs/proto" "${CMAKE_CURRENT_BINARY_DIR}/proto_build")
endif()

option(GHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS "Build mobile-core C ABI test suite" ON)
if(GHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS)
    enable_testing()
endif()
set(GHOSTTY_UNION_MOBILE_CORE_BUILD_TESTS "${GHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS}" CACHE BOOL "" FORCE)

add_subdirectory("${REPO_ROOT}/libs/mobile-core" "${CMAKE_CURRENT_BINARY_DIR}/mobile_core_build")
