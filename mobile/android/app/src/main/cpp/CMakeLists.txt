cmake_minimum_required(VERSION 3.24)
project(ghostty_union_android_jni VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../..")
set(ANDROID_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")

set(GHOSTTY_UNION_PROTO_BUILD_TESTS OFF CACHE BOOL "" FORCE)

if(ANDROID)
    set(PREBUILT_ABI_DIR "${ANDROID_ROOT}/.prebuilt/${ANDROID_ABI}")
    if(NOT EXISTS "${PREBUILT_ABI_DIR}/lib/libghostty-vt.so")
        message(FATAL_ERROR
            "Missing prebuilt Android libghostty-vt.so at ${PREBUILT_ABI_DIR}/lib/libghostty-vt.so. "
            "Run mobile/android/scripts/build-native-deps.sh first.")
    endif()
    if(NOT EXISTS "${PREBUILT_ABI_DIR}/lib/libsodium.a")
        message(FATAL_ERROR
            "Missing prebuilt Android libsodium.a at ${PREBUILT_ABI_DIR}/lib/libsodium.a. "
            "Run mobile/android/scripts/build-native-deps.sh first.")
    endif()

    add_library(libsodium::libsodium STATIC IMPORTED GLOBAL)
    set_target_properties(libsodium::libsodium PROPERTIES
        IMPORTED_LOCATION "${PREBUILT_ABI_DIR}/lib/libsodium.a"
        INTERFACE_INCLUDE_DIRECTORIES "${PREBUILT_ABI_DIR}/include"
    )

    add_library(ghostty-vt::ghostty-vt SHARED IMPORTED GLOBAL)
    set_target_properties(ghostty-vt::ghostty-vt PROPERTIES
        IMPORTED_LOCATION "${PREBUILT_ABI_DIR}/lib/libghostty-vt.so"
        INTERFACE_INCLUDE_DIRECTORIES "${PREBUILT_ABI_DIR}/include"
    )
endif()

add_subdirectory("${REPO_ROOT}/libs/proto" "${CMAKE_CURRENT_BINARY_DIR}/proto_build")

add_library(ghostty_union_android_core STATIC
    ProtoBridge.cpp
    TerminalBridge.cpp
    TerminalMouseEncoder.cpp
    TerminalRenderPacker.cpp
)
target_compile_features(ghostty_union_android_core PUBLIC cxx_std_20)
target_include_directories(ghostty_union_android_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(ghostty_union_android_core PUBLIC
    ghostty-union-proto
)
target_compile_options(ghostty_union_android_core PRIVATE
    -Wall -Wextra -Wpedantic
)

if(ANDROID)
    find_library(ANDROID_LOG_LIB log REQUIRED)
    add_library(ghostty_union_jni SHARED
        JniEntry.cpp
    )
    target_compile_features(ghostty_union_jni PRIVATE cxx_std_20)
    target_link_libraries(ghostty_union_jni PRIVATE
        ghostty_union_android_core
        "${ANDROID_LOG_LIB}"
    )
    target_compile_options(ghostty_union_jni PRIVATE
        -Wall -Wextra -Wpedantic
    )
    target_link_options(ghostty_union_jni PRIVATE
        -Wl,-z,max-page-size=16384
    )
else()
    enable_testing()
    option(GHOSTTY_UNION_ANDROID_HOST_TESTS "Build host bridge and loopback E2E tests" ON)
    if(GHOSTTY_UNION_ANDROID_HOST_TESTS)
        add_executable(android_bridge_test tests/android_bridge_test.cpp)
        target_link_libraries(android_bridge_test PRIVATE ghostty_union_android_core)
        target_compile_options(android_bridge_test PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME android_bridge_test COMMAND android_bridge_test)

        set(GHOSTTY_UNION_DAEMON_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${REPO_ROOT}/relay" "${CMAKE_CURRENT_BINARY_DIR}/relay_build" EXCLUDE_FROM_ALL)
        add_subdirectory("${REPO_ROOT}/daemon" "${CMAKE_CURRENT_BINARY_DIR}/daemon_build" EXCLUDE_FROM_ALL)

        add_executable(android_e2e_test tests/android_e2e_test.cpp)
        target_link_libraries(android_e2e_test PRIVATE
            ghostty_union_android_core
            ghostty-union-daemon-lib
            ghostty-union-relay-lib
        )
        target_compile_options(android_e2e_test PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME android_e2e_test COMMAND android_e2e_test)
    endif()
endif()
