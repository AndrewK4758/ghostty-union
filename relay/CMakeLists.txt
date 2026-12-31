cmake_minimum_required(VERSION 3.24)
project(ghostty-union-relay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GHOSTTY_UNION_RELAY_STATIC "Link ghostty-union-relay statically" OFF)

if(GHOSTTY_UNION_RELAY_STATIC)
    set(_gu_saved_suffixes "${CMAKE_FIND_LIBRARY_SUFFIXES}")
    set(CMAKE_FIND_LIBRARY_SUFFIXES .a)
    find_path(LIBSODIUM_INCLUDE_DIR NAMES sodium.h)
    find_library(LIBSODIUM_STATIC_LIBRARY NAMES sodium libsodium)
    set(CMAKE_FIND_LIBRARY_SUFFIXES "${_gu_saved_suffixes}")
    if(LIBSODIUM_INCLUDE_DIR AND LIBSODIUM_STATIC_LIBRARY)
        add_library(gu_relay_libsodium STATIC IMPORTED)
        set_target_properties(gu_relay_libsodium PROPERTIES
            IMPORTED_LOCATION "${LIBSODIUM_STATIC_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${LIBSODIUM_INCLUDE_DIR}"
        )
        set(GU_RELAY_SODIUM_TARGET gu_relay_libsodium)
    else()
        message(FATAL_ERROR "Static libsodium archive is required when GHOSTTY_UNION_RELAY_STATIC=ON")
    endif()
else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(LIBSODIUM QUIET IMPORTED_TARGET libsodium)
    endif()
    if(TARGET PkgConfig::LIBSODIUM)
        set(GU_RELAY_SODIUM_TARGET PkgConfig::LIBSODIUM)
    else()
        find_path(LIBSODIUM_INCLUDE_DIR NAMES sodium.h)
        find_library(LIBSODIUM_LIBRARY NAMES sodium libsodium)
        if(LIBSODIUM_INCLUDE_DIR AND LIBSODIUM_LIBRARY)
            add_library(gu_relay_libsodium UNKNOWN IMPORTED)
            set_target_properties(gu_relay_libsodium PROPERTIES
                IMPORTED_LOCATION "${LIBSODIUM_LIBRARY}"
                INTERFACE_INCLUDE_DIRECTORIES "${LIBSODIUM_INCLUDE_DIR}"
            )
            set(GU_RELAY_SODIUM_TARGET gu_relay_libsodium)
        else()
            message(FATAL_ERROR "libsodium is required to build ghostty-union-relay")
        endif()
    endif()
endif()

add_library(ghostty-union-relay-lib STATIC
    src/relay_log.cpp
    src/ws_sha1.cpp
    src/ws_handshake.cpp
    src/ws_frame.cpp
    src/relay_server.cpp
    src/relay_server_rooms.cpp
)
set_target_properties(ghostty-union-relay-lib PROPERTIES AUTOMOC OFF)
target_include_directories(ghostty-union-relay-lib PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(ghostty-union-relay-lib PUBLIC "${GU_RELAY_SODIUM_TARGET}")
target_compile_options(ghostty-union-relay-lib PRIVATE -Wall -Wextra -Wpedantic)

add_executable(ghostty-union-relay src/main.cpp)
set_target_properties(ghostty-union-relay PROPERTIES AUTOMOC OFF)
target_link_libraries(ghostty-union-relay PRIVATE ghostty-union-relay-lib)
target_compile_options(ghostty-union-relay PRIVATE -Wall -Wextra -Wpedantic)
if(GHOSTTY_UNION_RELAY_STATIC)
    target_link_options(ghostty-union-relay PRIVATE -static)
endif()

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../tests/relay_test.cpp")
        add_executable(ghostty-union-relay-tests
            "${CMAKE_CURRENT_SOURCE_DIR}/../tests/relay_test.cpp"
        )
        target_link_libraries(ghostty-union-relay-tests PRIVATE ghostty-union-relay-lib)
        set_target_properties(ghostty-union-relay-tests PROPERTIES AUTOMOC OFF)
        target_compile_options(ghostty-union-relay-tests PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME ghostty_union_relay_tests COMMAND ghostty-union-relay-tests)
        set_tests_properties(ghostty_union_relay_tests PROPERTIES TIMEOUT 60)
    endif()
endif()
