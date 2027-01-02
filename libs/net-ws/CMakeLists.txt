cmake_minimum_required(VERSION 3.24)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ghostty-union-net-ws VERSION 1.0.0 LANGUAGES CXX)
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

add_library(ghostty-union-net-ws STATIC
    src/WsCrypto.cpp
    src/WsHttpUtil.cpp
    src/WsFrameCodec.cpp
    src/NativeSocket.cpp
)
set_target_properties(ghostty-union-net-ws PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
target_compile_features(ghostty-union-net-ws PUBLIC cxx_std_20)
target_include_directories(ghostty-union-net-ws PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(ghostty-union-net-ws PUBLIC
    ghostty-union-proto-core
)
if(WIN32)
    target_link_libraries(ghostty-union-net-ws PUBLIC ws2_32)
    target_compile_definitions(ghostty-union-net-ws PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00
    )
endif()

if(MSVC)
    set(NET_WS_WARN_FLAGS /W4 /permissive- /Zc:__cplusplus)
else()
    set(NET_WS_WARN_FLAGS -Wall -Wextra -Wpedantic)
endif()
target_compile_options(ghostty-union-net-ws PRIVATE ${NET_WS_WARN_FLAGS})

option(GHOSTTY_UNION_NET_WS_BUILD_TESTS "Build net-ws unit tests" ON)
if(GHOSTTY_UNION_NET_WS_BUILD_TESTS)
    add_executable(net_ws_test tests/net_ws_test.cpp)
    set_target_properties(net_ws_test PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    target_link_libraries(net_ws_test PRIVATE ghostty-union-net-ws)
    target_compile_options(net_ws_test PRIVATE ${NET_WS_WARN_FLAGS})
    add_test(NAME net_ws_test COMMAND net_ws_test)
    set_tests_properties(net_ws_test PROPERTIES TIMEOUT 60)
endif()
