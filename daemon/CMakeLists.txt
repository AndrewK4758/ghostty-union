cmake_minimum_required(VERSION 3.24)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/GhosttyUnionVersion.cmake")
    ghostty_union_read_version(GHOSTTY_UNION_DAEMON_PROJECT_VERSION "${CMAKE_CURRENT_SOURCE_DIR}/..")
    project(ghostty-union-daemon VERSION ${GHOSTTY_UNION_DAEMON_PROJECT_VERSION} LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    enable_testing()
endif()

set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

if(NOT TARGET ghostty-union-proto)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../libs/proto"
                     "${CMAKE_CURRENT_BINARY_DIR}/proto-build")
endif()
if(NOT TARGET ghostty-union-net-ws)
    set(GHOSTTY_UNION_NET_WS_BUILD_TESTS OFF)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../libs/net-ws"
                     "${CMAKE_CURRENT_BINARY_DIR}/net-ws-build")
endif()
if(NOT TARGET ghostty-union-platform-fs)
    set(GHOSTTY_UNION_PLATFORM_FS_BUILD_TESTS OFF)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../libs/platform-fs"
                     "${CMAKE_CURRENT_BINARY_DIR}/platform-fs-build")
endif()

find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

set(DAEMON_SOURCES
    src/DaemonAutostart.cpp
    src/DaemonLog.cpp
    src/PairedDevicesJson.cpp
    src/PairedDevicesStore.cpp
    src/DaemonPane.cpp
    src/DaemonPaneCallbacks.cpp
    src/DaemonSessionStore.cpp
    src/DaemonSessionWorkspace.cpp
    src/WsClientCodec.cpp
    src/WsClientFrame.cpp
    src/WsClientTls.cpp
    src/WsClient.cpp
    src/DirectListener.cpp
    src/RemoteFileTransfer.cpp
    src/RemoteTransportMux.cpp
    src/RelayBridge.cpp
    src/RelayBridgeEvents.cpp
    src/LocalIpcServer.cpp
    src/DaemonServer.cpp
    src/PtyHostWin.cpp
)
if(WIN32)
    list(APPEND DAEMON_SOURCES
        src/LocalIpcBackendWin.cpp
        src/DaemonAutostartWin.cpp
    )
elseif(UNIX)
    list(APPEND DAEMON_SOURCES
        src/PtyHostPosix.cpp
        src/PtyProcessInfoPosix.cpp
        src/LocalIpcBackendPosix.cpp
    )
    if(APPLE)
        list(APPEND DAEMON_SOURCES src/DaemonAutostartMac.cpp)
    else()
        list(APPEND DAEMON_SOURCES src/DaemonAutostartLinux.cpp)
    endif()
endif()

add_library(ghostty-union-daemon-lib STATIC ${DAEMON_SOURCES})
set_target_properties(ghostty-union-daemon-lib PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
target_compile_features(ghostty-union-daemon-lib PUBLIC cxx_std_20)
target_include_directories(ghostty-union-daemon-lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(ghostty-union-daemon-lib PUBLIC
    ghostty-union-proto
    ghostty-union-net-ws
    ghostty-union-platform-fs
    OpenSSL::SSL
    OpenSSL::Crypto
    Threads::Threads
)
target_compile_definitions(ghostty-union-daemon-lib PUBLIC
    GHOSTTY_UNION_DAEMON_VERSION="${PROJECT_VERSION}"
)

if(UNIX AND NOT APPLE)
    find_library(_GU_UTIL_LIB util)
    if(_GU_UTIL_LIB)
        target_link_libraries(ghostty-union-daemon-lib PUBLIC "${_GU_UTIL_LIB}")
    endif()
elseif(WIN32)
    target_link_libraries(ghostty-union-daemon-lib PUBLIC
        ws2_32
        advapi32
        kernel32
        crypt32
    )
    target_compile_definitions(ghostty-union-daemon-lib PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00
    )
endif()

if(MSVC)
    set(DAEMON_WARN_FLAGS /W4 /permissive- /Zc:__cplusplus)
else()
    set(DAEMON_WARN_FLAGS -Wall -Wextra -Wpedantic)
endif()
target_compile_options(ghostty-union-daemon-lib PRIVATE ${DAEMON_WARN_FLAGS})

add_executable(ghostty-uniond src/main.cpp)
set_target_properties(ghostty-uniond PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)
target_link_libraries(ghostty-uniond PRIVATE ghostty-union-daemon-lib)
target_compile_options(ghostty-uniond PRIVATE ${DAEMON_WARN_FLAGS})

include(GNUInstallDirs)
if(NOT GHOSTTY_UNION_PACKAGED)
    install(TARGETS ghostty-uniond RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()

option(GHOSTTY_UNION_DAEMON_BUILD_TESTS "Build session daemon test suites" ON)

if(WIN32 AND GHOSTTY_UNION_DAEMON_BUILD_TESTS)
    add_executable(daemon_win_ipc_test tests/daemon_win_ipc_test.cpp)
    set_target_properties(daemon_win_ipc_test PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    target_link_libraries(daemon_win_ipc_test PRIVATE ghostty-union-daemon-lib)
    target_compile_options(daemon_win_ipc_test PRIVATE ${DAEMON_WARN_FLAGS})
    add_test(NAME daemon_win_ipc_test COMMAND daemon_win_ipc_test)
    set_tests_properties(daemon_win_ipc_test PROPERTIES TIMEOUT 60)
endif()

if(UNIX AND GHOSTTY_UNION_DAEMON_BUILD_TESTS)
    string(MD5 _gu_bin_hash "${CMAKE_CURRENT_BINARY_DIR}")
    string(SUBSTRING "${_gu_bin_hash}" 0 8 _gu_hash8)

    function(ghostty_union_add_daemon_test test_name short_id source_file enable_live_relay)
        add_executable("${test_name}" "${source_file}")
        set_target_properties("${test_name}" PROPERTIES
            AUTOMOC OFF
            AUTOUIC OFF
            AUTORCC OFF
        )
        target_link_libraries("${test_name}" PRIVATE ghostty-union-daemon-lib)
        if(TARGET ghostty-union-relay-lib)
            target_link_libraries("${test_name}" PRIVATE ghostty-union-relay-lib)
            target_compile_definitions("${test_name}" PRIVATE GHOSTTY_UNION_HAS_RELAY_LIB=1)
        endif()
        target_compile_options("${test_name}" PRIVATE ${DAEMON_WARN_FLAGS})
        add_test(NAME "${test_name}" COMMAND "${test_name}")

        set(_iso_root "${CMAKE_CURRENT_BINARY_DIR}/daemon-iso/${test_name}")
        file(MAKE_DIRECTORY "${_iso_root}/home")
        set(_env
            "GHOSTTY_UNION_NO_UPDATE_CHECK=1"
            "GHOSTTY_UNION_CONFIG_PATH=${_iso_root}/no-config.toml"
            "GHOSTTY_UNION_PAIRED_DEVICES_PATH=${_iso_root}/paired-devices.json"
            "GHOSTTY_UNION_RELAY_ENV_PATH=${_iso_root}/no-relay.env"
            "GHOSTTY_UNION_DAEMON_KEY_PATH=${_iso_root}/daemon-identity.key"
            "GHOSTTY_UNION_HISTORY_DIR=${_iso_root}/history"
        )
        set(_env_mod "GHOSTTY_UNION_NO_OSC133=unset:")
        if(UNIX)
            # Keep XDG_RUNTIME_DIR <= 80 B so sun_path fits 104 B portable POSIX ceiling.
            set(_rt_dir "/tmp/gu-${_gu_hash8}-${short_id}")
            list(APPEND _env
                "HOME=${_iso_root}/home"
                "ZDOTDIR=${_iso_root}/home"
                "XDG_CONFIG_HOME=${_iso_root}/xdg-config"
                "XDG_DATA_HOME=${_iso_root}/xdg-data"
                "XDG_CACHE_HOME=${_iso_root}/xdg-cache"
                "XDG_STATE_HOME=${_iso_root}/xdg-state"
                "XDG_RUNTIME_DIR=${_rt_dir}"
                "GHOSTTY_UNION_DAEMON_SOCKET=${_rt_dir}/ghostty-union/daemon.sock"
            )
            list(APPEND _env_mod
                "HISTFILE=unset:"
                "ENV=unset:"
                "BASH_ENV=unset:"
                "ZSH_COMPDUMP=unset:"
                "GHOSTTY_UNION_ORIG_ZDOTDIR=unset:"
                "GHOSTTY_ZSH_ZDOTDIR=unset:"
                "GHOSTTY_UNION_GHOSTTY_ZSHENV=unset:"
                "GHOSTTY_UNION_PANE_HISTFILE=unset:"
                "GHOSTTY_UNION_RELAY_URL=unset:"
            )
            if(enable_live_relay AND DEFINED ENV{HOME})
                set(_host_relay_env "$ENV{HOME}/.config/ghostty-union/relay.env")
                if(EXISTS "${_host_relay_env}")
                    list(APPEND _env "GHOSTTY_UNION_LIVE_RELAY_ENV_PATH=${_host_relay_env}")
                endif()
            endif()
        endif()
        set_tests_properties("${test_name}" PROPERTIES
            TIMEOUT 120
            ENVIRONMENT "${_env}"
        )
        if(_env_mod)
            set_tests_properties("${test_name}" PROPERTIES ENVIRONMENT_MODIFICATION "${_env_mod}")
        endif()
    endfunction()

    ghostty_union_add_daemon_test(daemon_test dt tests/daemon_test.cpp FALSE)
    ghostty_union_add_daemon_test(daemon_chaos_test dc tests/daemon_chaos_test.cpp TRUE)
endif()
