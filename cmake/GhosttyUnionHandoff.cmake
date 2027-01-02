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

function(ghostty_union_add_handoff_test target_name test_name source_file sock_tag needs_daemon)
    if(GHOSTTY_UNION_PACKAGED OR NOT TARGET ghostty-union-proto)
        return()
    endif()
    if(needs_daemon AND NOT (UNIX AND TARGET ghostty-uniond))
        return()
    endif()
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${source_file}")
        return()
    endif()
    ghostty_union_add_qt_test("${target_name}" "${source_file}")
    target_link_libraries("${target_name}" PRIVATE ghostty-union-proto)
    if(needs_daemon)
        target_compile_definitions("${target_name}" PRIVATE
            GHOSTTY_UNIOND_BINARY="$<TARGET_FILE:ghostty-uniond>")
    endif()
    string(MD5 _gu_sock_hash "${CMAKE_CURRENT_BINARY_DIR}/${test_name}")
    string(SUBSTRING "${_gu_sock_hash}" 0 10 _gu_sock_short)
    set(_gu_short_xdg "/tmp/gu-${sock_tag}-${_gu_sock_short}")
    set(_gu_iso_root "${CMAKE_CURRENT_BINARY_DIR}/test-isolated/${test_name}")
    ghostty_union_add_test("${test_name}" "${target_name}"
        "XDG_RUNTIME_DIR=${_gu_short_xdg}"
        "GHOSTTY_UNION_DAEMON_SOCKET=${_gu_short_xdg}/daemon.sock"
        "GHOSTTY_UNION_PAIRED_DEVICES_PATH=${_gu_iso_root}/paired-devices.json"
        "GHOSTTY_UNION_RELAY_ENV_PATH=${_gu_iso_root}/relay.env"
        "GHOSTTY_UNION_DAEMON_KEY_PATH=${_gu_iso_root}/daemon-identity.key"
        "GHOSTTY_UNION_RELAY_URL=")
endfunction()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop_handoff_ui_test.cpp")
    ghostty_union_add_qt_test(ghostty-union-desktop-handoff-ui-tests tests/desktop_handoff_ui_test.cpp)
    ghostty_union_add_test(ghostty_union_desktop_handoff_ui_tests ghostty-union-desktop-handoff-ui-tests)
endif()

ghostty_union_add_handoff_test(
    ghostty-union-desktop-tabs-layout-tests
    ghostty_union_desktop_tabs_layout_tests
    tests/desktop_tabs_layout_test.cpp
    tl TRUE)
ghostty_union_add_handoff_test(
    ghostty-union-desktop-send-tabs-tests
    ghostty_union_desktop_send_tabs_tests
    tests/desktop_send_tabs_test.cpp
    st TRUE)
ghostty_union_add_handoff_test(
    ghostty-union-desktop-window-scope-tests
    ghostty_union_desktop_window_scope_tests
    tests/desktop_window_scope_test.cpp
    ws FALSE)
ghostty_union_add_handoff_test(
    ghostty-union-desktop-handoff-ipc-tests
    ghostty_union_desktop_handoff_ipc_tests
    tests/desktop_handoff_ipc_test.cpp
    dt TRUE)
