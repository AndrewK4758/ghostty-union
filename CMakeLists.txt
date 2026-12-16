cmake_minimum_required(VERSION 3.24)
project(ghostty-union VERSION 1.3.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(UNIX AND NOT APPLE)
    set(GHOSTTY_UNION_LINUX TRUE)
else()
    set(GHOSTTY_UNION_LINUX FALSE)
endif()

option(GHOSTTY_UNION_ENABLE_KSYSGUARD
    "Enable KDE KSysGuard D-Bus telemetry backend on Linux when Qt6 KSysGuard is available" ON)

if(GHOSTTY_UNION_LINUX)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Network DBus Test)
    if(GHOSTTY_UNION_ENABLE_KSYSGUARD)
        find_package(KSysGuard 6.0 CONFIG QUIET)
    endif()
    if(KSysGuard_FOUND AND TARGET KSysGuard::SystemStats AND TARGET KSysGuard::Formatter)
        set(GHOSTTY_UNION_HAS_KSYSGUARD TRUE)
        message(STATUS "Ghostty Union: using KDE KSysGuard 6 D-Bus telemetry backend")
    else()
        set(GHOSTTY_UNION_HAS_KSYSGUARD FALSE)
        message(STATUS "Ghostty Union: Qt6 KSysGuard 6.0+ not found (or disabled); using native Linux /proc telemetry backend")
    endif()
else()
    find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Network Test)
    set(GHOSTTY_UNION_HAS_KSYSGUARD FALSE)
endif()

find_package(ghostty-vt 1.0 CONFIG QUIET)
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

add_library(ghostty-union-core STATIC
    src/AppConfig.cpp
    src/AppConfig.h
    src/AppConfigParser.cpp
    src/AppConfigTemplate.cpp
    src/AppConfigWatcher.cpp
    src/AppConfigWatcher.h
    src/CommandFilter.cpp
    src/CommandFilter.h
    src/CommandTracker.cpp
    src/CommandTracker.h
    src/ConfigBannerWidget.cpp
    src/ConfigBannerWidget.h
    src/ConfigHelpContent.cpp
    src/ConfigHelpContent.h
    src/ConfigHelpWidget.cpp
    src/ConfigHelpWidget.h
    src/ContextMenuBuilder.cpp
    src/ContextMenuBuilder.h
    src/MainWindow.cpp
    src/MainWindow.h
    src/PaneCommandOverlay.cpp
    src/PaneCommandOverlay.h
    src/PaneHistory.cpp
    src/PaneHistory.h
    src/SavedCommandsDialog.cpp
    src/SavedCommandsDialog.h
    src/SessionState.cpp
    src/SessionState.h
    src/ShellIntegrationScripts.cpp
    src/ShellIntegrationScripts.h
    src/ShellLauncher.cpp
    src/ShellLauncher.h
    src/ShellLauncherCwd.cpp
    src/ShellProfile.cpp
    src/ShellProfile.h
    src/ShellProfileConfig.cpp
    src/ShellProfileDiscovery.cpp
    src/StatsBarWidget.cpp
    src/StatsBarWidget.h
    src/TerminalTabPane.cpp
    src/TerminalTabPane.h
    src/TerminalWidget.cpp
    src/TerminalWidget.h
    src/TerminalLink.cpp
    src/TerminalLink.h
    src/TerminalLinkLauncher.cpp
    src/TerminalLinkLauncher.h
    src/TerminalVtConfig.cpp
    src/TerminalVtConfig.h
    src/KeyMap.cpp
    src/KeyMap.h
    src/KeybindChord.cpp
    src/KeybindPresets.cpp
    src/KeybindRegistry.cpp
    src/KeybindRegistry.h
    src/Theme.h
    src/UpdateChecker.cpp
    src/UpdateChecker.h
    src/WorkspaceCodec.cpp
    src/WorkspaceModalTheme.h
    src/WorkspaceModel.h
    src/WorkspaceRegistry.cpp
    src/WorkspaceRegistry.h
    src/WorkspaceSetupDialog.cpp
    src/WorkspaceSetupDialog.h
    src/WorkspaceStore.cpp
    src/WorkspaceStore.h
)

target_include_directories(ghostty-union-core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_include_directories(ghostty-union-core SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus
)

target_link_libraries(ghostty-union-core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
)
if(GHOSTTY_UNION_LINUX)
    target_link_libraries(ghostty-union-core PUBLIC Qt6::DBus)
    target_compile_definitions(ghostty-union-core PUBLIC GHOSTTY_UNION_USE_DBUS=1)
    if(GHOSTTY_UNION_HAS_KSYSGUARD)
        target_link_libraries(ghostty-union-core PUBLIC
            KSysGuard::SystemStats
            KSysGuard::Formatter
        )
        target_compile_definitions(ghostty-union-core PUBLIC GHOSTTY_UNION_USE_KSYSGUARD=1)
    else()
        target_compile_definitions(ghostty-union-core PUBLIC GHOSTTY_UNION_USE_KSYSGUARD=0)
    endif()
else()
    target_compile_definitions(ghostty-union-core PUBLIC
        GHOSTTY_UNION_USE_KSYSGUARD=0
        GHOSTTY_UNION_USE_DBUS=0
    )
endif()
if(WIN32)
    target_link_libraries(ghostty-union-core PUBLIC
        advapi32
        iphlpapi
        kernel32
    )
    target_compile_definitions(ghostty-union-core PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00
    )
endif()
if(TARGET ghostty-vt::ghostty-vt)
    target_link_libraries(ghostty-union-core PUBLIC ghostty-vt::ghostty-vt)
else()
    target_include_directories(ghostty-union-core PUBLIC ${GHOSTTY_VT_INCLUDE_DIR})
    target_link_libraries(ghostty-union-core PUBLIC ${GHOSTTY_VT_LIBRARY})
endif()

target_compile_definitions(ghostty-union-core PUBLIC
    QT_NO_KEYWORDS
    GHOSTTY_UNION_VERSION="${PROJECT_VERSION}"
)

if(MSVC)
    set(GHOSTTY_UNION_WARN_FLAGS /W4 /permissive- /Zc:__cplusplus)
else()
    set(GHOSTTY_UNION_WARN_FLAGS -Wall -Wextra -Wpedantic)
endif()

target_compile_options(ghostty-union-core PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union
    src/main.cpp
)
if(WIN32)
    target_sources(ghostty-union PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/ghostty-union.rc"
    )
    set_target_properties(ghostty-union PROPERTIES WIN32_EXECUTABLE TRUE)
endif()
target_link_libraries(ghostty-union PRIVATE ghostty-union-core)
target_compile_options(ghostty-union PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

enable_testing()
add_executable(ghostty-union-tests
    tests/smoke_test.cpp
)
target_link_libraries(ghostty-union-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-config-tests
    tests/config_test.cpp
)
target_link_libraries(ghostty-union-config-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-config-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-keybinds-tests
    tests/keybinds_test.cpp
)
target_link_libraries(ghostty-union-keybinds-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-keybinds-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-config-ui-tests
    tests/config_ui_test.cpp
)
target_link_libraries(ghostty-union-config-ui-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-config-ui-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-config-reload-tests
    tests/config_reload_test.cpp
)
target_link_libraries(ghostty-union-config-reload-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-config-reload-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-help-tests
    tests/help_guide_test.cpp
)
target_link_libraries(ghostty-union-help-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-help-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-workspace-store-tests
    tests/workspace_store_test.cpp
)
target_link_libraries(ghostty-union-workspace-store-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-workspace-store-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-command-tracker-tests
    tests/command_tracker_test.cpp
)
target_link_libraries(ghostty-union-command-tracker-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-command-tracker-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

add_executable(ghostty-union-workspace-ui-tests
    tests/workspace_ui_test.cpp
)
target_link_libraries(ghostty-union-workspace-ui-tests PRIVATE ghostty-union-core Qt6::Test)
target_compile_options(ghostty-union-workspace-ui-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})

include(GNUInstallDirs)

set(GHOSTTY_UNION_TEST_ISO_ENV
    "GHOSTTY_UNION_CONFIG_PATH=${CMAKE_CURRENT_BINARY_DIR}/test-isolated/no-config.toml;GHOSTTY_UNION_PROFILES_PATH=${CMAKE_CURRENT_BINARY_DIR}/test-isolated/no-profiles.json;GHOSTTY_UNION_WORKSPACES_PATH=${CMAKE_CURRENT_BINARY_DIR}/test-isolated/no-workspaces.json;XDG_CURRENT_DESKTOP=;XDG_SESSION_DESKTOP=")

add_test(NAME ghostty_union_config_tests COMMAND ghostty-union-config-tests)
set_tests_properties(ghostty_union_config_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_keybinds_tests COMMAND ghostty-union-keybinds-tests)
set_tests_properties(ghostty_union_keybinds_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_config_ui_tests COMMAND ghostty-union-config-ui-tests)
set_tests_properties(ghostty_union_config_ui_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_NO_UPDATE_CHECK=1;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_config_reload_tests COMMAND ghostty-union-config-reload-tests)
set_tests_properties(ghostty_union_config_reload_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_NO_UPDATE_CHECK=1;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_help_tests COMMAND ghostty-union-help-tests)
set_tests_properties(ghostty_union_help_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_NO_UPDATE_CHECK=1;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_workspace_store_tests COMMAND ghostty-union-workspace-store-tests)
set_tests_properties(ghostty_union_workspace_store_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_NO_UPDATE_CHECK=1;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_command_tracker_tests COMMAND ghostty-union-command-tracker-tests)
set_tests_properties(ghostty_union_command_tracker_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_NO_UPDATE_CHECK=1;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_workspace_ui_tests COMMAND ghostty-union-workspace-ui-tests)
set_tests_properties(ghostty_union_workspace_ui_tests PROPERTIES
    TIMEOUT 120
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_NO_UPDATE_CHECK=1;${GHOSTTY_UNION_TEST_ISO_ENV}"
)

add_test(NAME ghostty_union_smoke COMMAND ghostty-union-tests)
if(GHOSTTY_UNION_LINUX)
    set_tests_properties(ghostty_union_smoke PROPERTIES
        TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_BUILD_DESKTOP=${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.desktop;${GHOSTTY_UNION_TEST_ISO_ENV}"
    )
elseif(WIN32)
    set_tests_properties(ghostty_union_smoke PROPERTIES
        TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;GHOSTTY_UNION_SHELL=cmd.exe;${GHOSTTY_UNION_TEST_ISO_ENV}"
    )
else()
    set_tests_properties(ghostty_union_smoke PROPERTIES
        TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;${GHOSTTY_UNION_TEST_ISO_ENV}"
    )
endif()

install(TARGETS ghostty-union RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

if(UNIX)
    install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/update.sh"
            DESTINATION "${CMAKE_INSTALL_BINDIR}"
            RENAME "ghostty-union-update")
endif()

if(WIN32)
    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/ghostty-union.ico"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/ghostty-union.svg"
        "${CMAKE_CURRENT_SOURCE_DIR}/scripts/update.ps1"
        DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
endif()

if(GHOSTTY_UNION_LINUX)
    set(GHOSTTY_UNION_EXEC "${CMAKE_INSTALL_FULL_BINDIR}/ghostty-union")
    set(GHOSTTY_UNION_ICON "com.mitchellh.ghostty")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/ghostty-union.desktop.in"
        "${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.desktop"
        @ONLY
    )

    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/ghostty-union.svg"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")

    # Configure ghostty-union.desktop at `cmake --install` time so `--prefix ~/.local`
    # (which is often absent from KDE Plasma / systemd user session PATH) always embeds
    # the exact absolute binary path in TryExec= and Exec=.
    install(CODE "
        set(GHOSTTY_UNION_EXEC \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/ghostty-union\")
        set(GHOSTTY_UNION_ICON \"ghostty-union\")
        if(\"\$ENV{DESTDIR}\" STREQUAL \"\")
            if(EXISTS \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/icons/candy-icons/apps/scalable/com.mitchellh.ghostty.svg\"
               OR EXISTS \"/usr/share/icons/hicolor/512x512/apps/com.mitchellh.ghostty.png\"
               OR EXISTS \"/usr/share/icons/hicolor/256x256/apps/com.mitchellh.ghostty.png\")
                set(GHOSTTY_UNION_ICON \"com.mitchellh.ghostty\")
            endif()
        endif()
        configure_file(
            \"${CMAKE_CURRENT_SOURCE_DIR}/ghostty-union.desktop.in\"
            \"${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.install.desktop\"
            @ONLY
        )
        file(INSTALL
            DESTINATION \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/applications\"
            TYPE FILE
            RENAME \"ghostty-union.desktop\"
            FILES \"${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.install.desktop\"
        )
    ")
endif()
