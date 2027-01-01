cmake_minimum_required(VERSION 3.24)
project(ghostty_union_ios_bridge VERSION 1.9.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
set(ANDROID_CPP_DIR "${REPO_ROOT}/mobile/android/app/src/main/cpp")
set(GHOSTTY_UNION_PROTO_BUILD_TESTS OFF CACHE BOOL "" FORCE)

# Honor explicit prebuilt static archives for iOS cross-compilation so
# libs/proto never falls back to host pkg-config / Homebrew libraries.
if(NOT TARGET libsodium::libsodium AND LIBSODIUM_INCLUDE_DIR AND LIBSODIUM_LIBRARY)
    add_library(libsodium::libsodium STATIC IMPORTED)
    set_target_properties(libsodium::libsodium PROPERTIES
        IMPORTED_LOCATION "${LIBSODIUM_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LIBSODIUM_INCLUDE_DIR}"
    )
endif()
if(NOT TARGET ghostty-vt::ghostty-vt AND GHOSTTY_VT_INCLUDE_DIR AND GHOSTTY_VT_LIBRARY)
    add_library(ghostty-vt::ghostty-vt STATIC IMPORTED)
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

add_library(ghostty_union_ios_bridge STATIC
    GhosttyUnionIOSBridge.cpp
    "${ANDROID_CPP_DIR}/ProtoBridge.cpp"
    "${ANDROID_CPP_DIR}/TerminalBridge.cpp"
    "${ANDROID_CPP_DIR}/TerminalMouseEncoder.cpp"
    "${ANDROID_CPP_DIR}/TerminalRenderPacker.cpp"
)
target_compile_features(ghostty_union_ios_bridge PUBLIC cxx_std_20)
target_include_directories(ghostty_union_ios_bridge PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ANDROID_CPP_DIR}"
)
target_link_libraries(ghostty_union_ios_bridge PUBLIC
    ghostty-union-proto
)
if(TARGET ghostty-vt::ghostty-vt)
    target_link_libraries(ghostty_union_ios_bridge PUBLIC ghostty-vt::ghostty-vt)
else()
    target_include_directories(ghostty_union_ios_bridge PUBLIC "${GHOSTTY_VT_INCLUDE_DIR}")
    target_link_libraries(ghostty_union_ios_bridge PUBLIC "${GHOSTTY_VT_LIBRARY}")
endif()
target_compile_options(ghostty_union_ios_bridge PRIVATE
    -Wall -Wextra -Wpedantic
)

enable_testing()
option(GHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS "Build iOS C ABI bridge test suite" ON)
if(GHOSTTY_UNION_IOS_BRIDGE_BUILD_TESTS)
    add_executable(ios_bridge_test tests/ios_bridge_test.cpp)
    target_link_libraries(ios_bridge_test PRIVATE ghostty_union_ios_bridge)
    target_compile_options(ios_bridge_test PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME ios_bridge_test COMMAND ios_bridge_test)
    set_tests_properties(ios_bridge_test PROPERTIES TIMEOUT 60)
endif()
