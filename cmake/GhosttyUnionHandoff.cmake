target_sources(ghostty-union-domain PRIVATE
    src/AppConfigMobileParser.cpp
    src/AppConfigMobileParser.h
    src/AppConfigMobileToml.h
    src/QrCodeEncoder.cpp
    src/QrCodeEncoder.h
    src/QrCodePainter.cpp
    src/QrCodeTables.h
)

target_sources(ghostty-union-platform PRIVATE
    src/MobileHandoffActions.cpp
    src/MobileHandoffController.cpp
    src/MobileHandoffController.h
    src/TerminalBackend.cpp
    src/TerminalBackend.h
)

target_sources(ghostty-union-ui PRIVATE
    src/HandoffBannerWidget.cpp
    src/HandoffBannerWidget.h
    src/LeasedCloseModal.cpp
    src/LeasedCloseModal.h
    src/MainWindowHandoff.cpp
    src/MobilePairDialog.cpp
    src/MobilePairDialog.h
    src/TerminalWidgetHandoff.cpp
    src/WorkspaceLayoutSync.cpp
    src/WorkspaceLayoutSync.h
)

if(NOT GHOSTTY_UNION_PACKAGED AND TARGET ghostty-union-proto)
    target_sources(ghostty-union-platform PRIVATE
        src/DaemonBackedSession.cpp
        src/DaemonBackedSession.h
        src/DaemonIpcClient.cpp
        src/DaemonIpcClient.h
        src/PairedDevicesWriter.cpp
        src/PairedDevicesWriter.h
        src/RelayEnvLoader.cpp
    )
    target_link_libraries(ghostty-union-platform PUBLIC
        ghostty-union-proto
        ghostty-union-platform-fs
    )
    target_compile_definitions(ghostty-union-domain PUBLIC GHOSTTY_UNION_HAS_HANDOFF=1)
else()
    target_compile_definitions(ghostty-union-domain PUBLIC GHOSTTY_UNION_HAS_HANDOFF=0)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_handoff_ui_test.cpp")
    ghostty_union_add_qt_test(ghostty-union-desktop-handoff-ui-tests tests/desktop_handoff_ui_test.cpp)
    ghostty_union_add_test(ghostty_union_desktop_handoff_ui_tests ghostty-union-desktop-handoff-ui-tests)
endif()

if(UNIX AND NOT GHOSTTY_UNION_PACKAGED AND TARGET ghostty-union-proto AND TARGET ghostty-uniond AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_tabs_layout_test.cpp")
    ghostty_union_add_qt_test(ghostty-union-desktop-tabs-layout-tests tests/desktop_tabs_layout_test.cpp)
    target_link_libraries(ghostty-union-desktop-tabs-layout-tests PRIVATE ghostty-union-proto)
    target_compile_definitions(ghostty-union-desktop-tabs-layout-tests PRIVATE
        GHOSTTY_UNIOND_BINARY="$<TARGET_FILE:ghostty-uniond>")
    string(MD5 _gu_tabs_sock_hash "${CMAKE_CURRENT_BINARY_DIR}/desktop-tabs-layout")
    string(SUBSTRING "${_gu_tabs_sock_hash}" 0 10 _gu_tabs_sock_short)
    set(_gu_tabs_short_xdg "/tmp/gu-tl-${_gu_tabs_sock_short}")
    set(_gu_tabs_iso_root "${CMAKE_CURRENT_BINARY_DIR}/test-isolated/ghostty_union_desktop_tabs_layout_tests")
    ghostty_union_add_test(ghostty_union_desktop_tabs_layout_tests ghostty-union-desktop-tabs-layout-tests
        "XDG_RUNTIME_DIR=${_gu_tabs_short_xdg}"
        "GHOSTTY_UNION_DAEMON_SOCKET=${_gu_tabs_short_xdg}/daemon.sock"
        "GHOSTTY_UNION_PAIRED_DEVICES_PATH=${_gu_tabs_iso_root}/paired-devices.json"
        "GHOSTTY_UNION_RELAY_ENV_PATH=${_gu_tabs_iso_root}/relay.env"
        "GHOSTTY_UNION_DAEMON_KEY_PATH=${_gu_tabs_iso_root}/daemon-identity.key"
        "GHOSTTY_UNION_RELAY_URL=")
endif()

if(UNIX AND NOT GHOSTTY_UNION_PACKAGED AND TARGET ghostty-union-proto AND TARGET ghostty-uniond AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_send_tabs_test.cpp")
    ghostty_union_add_qt_test(ghostty-union-desktop-send-tabs-tests tests/desktop_send_tabs_test.cpp)
    target_link_libraries(ghostty-union-desktop-send-tabs-tests PRIVATE ghostty-union-proto)
    target_compile_definitions(ghostty-union-desktop-send-tabs-tests PRIVATE
        GHOSTTY_UNIOND_BINARY="$<TARGET_FILE:ghostty-uniond>")
    string(MD5 _gu_send_sock_hash "${CMAKE_CURRENT_BINARY_DIR}/desktop-send-tabs")
    string(SUBSTRING "${_gu_send_sock_hash}" 0 10 _gu_send_sock_short)
    set(_gu_send_short_xdg "/tmp/gu-st-${_gu_send_sock_short}")
    set(_gu_send_iso_root "${CMAKE_CURRENT_BINARY_DIR}/test-isolated/ghostty_union_desktop_send_tabs_tests")
    ghostty_union_add_test(ghostty_union_desktop_send_tabs_tests ghostty-union-desktop-send-tabs-tests
        "XDG_RUNTIME_DIR=${_gu_send_short_xdg}"
        "GHOSTTY_UNION_DAEMON_SOCKET=${_gu_send_short_xdg}/daemon.sock"
        "GHOSTTY_UNION_PAIRED_DEVICES_PATH=${_gu_send_iso_root}/paired-devices.json"
        "GHOSTTY_UNION_RELAY_ENV_PATH=${_gu_send_iso_root}/relay.env"
        "GHOSTTY_UNION_DAEMON_KEY_PATH=${_gu_send_iso_root}/daemon-identity.key"
        "GHOSTTY_UNION_RELAY_URL=")
endif()

if(NOT GHOSTTY_UNION_PACKAGED AND TARGET ghostty-union-proto AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_window_scope_test.cpp")
    ghostty_union_add_qt_test(ghostty-union-desktop-window-scope-tests tests/desktop_window_scope_test.cpp)
    target_link_libraries(ghostty-union-desktop-window-scope-tests PRIVATE ghostty-union-proto)
    string(MD5 _gu_ws_sock_hash "${CMAKE_CURRENT_BINARY_DIR}/desktop-window-scope")
    string(SUBSTRING "${_gu_ws_sock_hash}" 0 10 _gu_ws_sock_short)
    set(_gu_ws_short_xdg "/tmp/gu-ws-${_gu_ws_sock_short}")
    set(_gu_ws_iso_root "${CMAKE_CURRENT_BINARY_DIR}/test-isolated/ghostty_union_desktop_window_scope_tests")
    ghostty_union_add_test(ghostty_union_desktop_window_scope_tests ghostty-union-desktop-window-scope-tests
        "XDG_RUNTIME_DIR=${_gu_ws_short_xdg}"
        "GHOSTTY_UNION_DAEMON_SOCKET=${_gu_ws_short_xdg}/daemon.sock"
        "GHOSTTY_UNION_PAIRED_DEVICES_PATH=${_gu_ws_iso_root}/paired-devices.json"
        "GHOSTTY_UNION_RELAY_ENV_PATH=${_gu_ws_iso_root}/relay.env"
        "GHOSTTY_UNION_DAEMON_KEY_PATH=${_gu_ws_iso_root}/daemon-identity.key"
        "GHOSTTY_UNION_RELAY_URL=")
endif()

if(UNIX AND NOT GHOSTTY_UNION_PACKAGED AND TARGET ghostty-union-proto AND TARGET ghostty-uniond AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_handoff_ipc_test.cpp")
    ghostty_union_add_qt_test(ghostty-union-desktop-handoff-ipc-tests tests/desktop_handoff_ipc_test.cpp)
    target_link_libraries(ghostty-union-desktop-handoff-ipc-tests PRIVATE ghostty-union-proto)
    target_compile_definitions(ghostty-union-desktop-handoff-ipc-tests PRIVATE
        GHOSTTY_UNIOND_BINARY="$<TARGET_FILE:ghostty-uniond>")
    string(MD5 _gu_sock_hash "${CMAKE_CURRENT_BINARY_DIR}/desktop-handoff-ipc")
    string(SUBSTRING "${_gu_sock_hash}" 0 10 _gu_sock_short)
    set(_gu_short_xdg "/tmp/gu-dt-${_gu_sock_short}")
    set(_gu_iso_root "${CMAKE_CURRENT_BINARY_DIR}/test-isolated/ghostty_union_desktop_handoff_ipc_tests")
    ghostty_union_add_test(ghostty_union_desktop_handoff_ipc_tests ghostty-union-desktop-handoff-ipc-tests
        "XDG_RUNTIME_DIR=${_gu_short_xdg}"
        "GHOSTTY_UNION_DAEMON_SOCKET=${_gu_short_xdg}/daemon.sock"
        "GHOSTTY_UNION_PAIRED_DEVICES_PATH=${_gu_iso_root}/paired-devices.json"
        "GHOSTTY_UNION_RELAY_ENV_PATH=${_gu_iso_root}/relay.env"
        "GHOSTTY_UNION_DAEMON_KEY_PATH=${_gu_iso_root}/daemon-identity.key"
        "GHOSTTY_UNION_RELAY_URL=")
endif()
