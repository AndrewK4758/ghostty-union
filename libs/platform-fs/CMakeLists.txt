cmake_minimum_required(VERSION 3.24)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ghostty-union-platform-fs VERSION 1.0.0 LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    enable_testing()
endif()

set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

if(NOT TARGET ghostty-union-proto-core)
    set(GHOSTTY_UNION_PROTO_BUILD_VT OFF)
    set(GHOSTTY_UNION_PROTO_BUILD_TESTS OFF)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../proto"
                     "${CMAKE_CURRENT_BINARY_DIR}/proto-core-build")
endif()

add_library(ghostty-union-platform-fs STATIC
    src/PlatformPaths.cpp
    src/PrivateFileIo.cpp
    src/RelayEnvParser.cpp
    src/TextUtil.cpp
)
set_target_properties(ghostty-union-platform-fs PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
target_compile_features(ghostty-union-platform-fs PUBLIC cxx_std_20)
target_include_directories(ghostty-union-platform-fs PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(ghostty-union-platform-fs PUBLIC
    ghostty-union-proto-core
)
if(WIN32)
    target_link_libraries(ghostty-union-platform-fs PUBLIC
        advapi32
        kernel32
    )
    target_compile_definitions(ghostty-union-platform-fs PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00
    )
endif()

if(MSVC)
    set(PLATFORM_FS_WARN_FLAGS /W4 /permissive- /Zc:__cplusplus)
else()
    set(PLATFORM_FS_WARN_FLAGS -Wall -Wextra -Wpedantic)
endif()
target_compile_options(ghostty-union-platform-fs PRIVATE ${PLATFORM_FS_WARN_FLAGS})

option(GHOSTTY_UNION_PLATFORM_FS_BUILD_TESTS "Build platform-fs unit tests" ON)
if(GHOSTTY_UNION_PLATFORM_FS_BUILD_TESTS)
    add_executable(platform_fs_test tests/platform_fs_test.cpp)
    set_target_properties(platform_fs_test PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    target_link_libraries(platform_fs_test PRIVATE ghostty-union-platform-fs)
    target_compile_options(platform_fs_test PRIVATE ${PLATFORM_FS_WARN_FLAGS})
    add_test(NAME platform_fs_test COMMAND platform_fs_test)
    set_tests_properties(platform_fs_test PROPERTIES TIMEOUT 60)
endif()
