cmake_minimum_required(VERSION 3.24)
project(ghostty-union VERSION 1.9.0 LANGUAGES CXX)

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
    src/CommandPaletteOverlay.cpp
    src/CommandPaletteOverlay.h
    src/CommandTracker.cpp
    src/CommandTracker.h
    src/CommandTrackerGrid.cpp
    src/CommandTrackerGrid.h
    src/ConfigBannerWidget.cpp
    src/ConfigBannerWidget.h
    src/ConfigHelpContent.cpp
    src/ConfigHelpContent.h
    src/ConfigHelpWidget.cpp
    src/ConfigHelpWidget.h
    src/ContextMenuBuilder.cpp
    src/ContextMenuBuilder.h
    src/GhosttyThemeLoader.cpp
    src/GhosttyThemeLoader.h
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
    src/SystemTrayController.cpp
    src/SystemTrayController.h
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
    src/VpnBackend.h
    src/VpnCardPainter.cpp
    src/VpnCardPainter.h
    src/VpnManager.cpp
    src/VpnManager.h
    src/VpnParsers.cpp
    src/VpnPopupStyle.h
    src/VpnPopupWidget.cpp
    src/VpnPopupWidget.h
    src/VpnTypes.h
    src/TerminalTabPane.cpp
    src/TerminalTabPane.h
    src/TerminalWidget.cpp
    src/TerminalWidget.h
    src/TerminalLink.cpp
    src/TerminalLink.h
    src/TerminalLinkLauncher.cpp
    src/TerminalLinkLauncher.h
    src/TerminalSearchBar.cpp
    src/TerminalSearchBar.h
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
    src/UpdatePackaging.cpp
    src/UpdatePackaging.h
    src/WorkspaceCodec.cpp
    src/WorkspaceLayoutCanvas.cpp
    src/WorkspaceLayoutCanvas.h
    src/WorkspaceModalTheme.h
    src/WorkspaceModel.h
    src/WorkspaceRegistry.cpp
    src/WorkspaceRegistry.h
    src/WorkspaceSetupDialog.cpp
    src/WorkspaceSetupDialog.h
    src/WorkspaceStore.cpp
    src/WorkspaceStore.h
    src/WorkspaceTabStrip.cpp
    src/WorkspaceTabStrip.h
    src/WorkspaceTreeOps.cpp
    src/WorkspaceTreeOps.h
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
    target_sources(ghostty-union-core PRIVATE
        src/LinuxVpnBackend.cpp
        src/LinuxVpnBackend.h
    )
elseif(APPLE)
    target_sources(ghostty-union-core PRIVATE
        src/MacOsVpnBackend.cpp
        src/MacOsVpnBackend.h
    )
elseif(WIN32)
    target_sources(ghostty-union-core PRIVATE
        src/WindowsVpnBackend.cpp
        src/WindowsVpnBackend.h
    )
endif()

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
function(ghostty_union_add_qt_test target_name source_file)
    add_executable("${target_name}" "${source_file}")
    target_link_libraries("${target_name}" PRIVATE ghostty-union-core Qt6::Test)
    target_compile_options("${target_name}" PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})
endfunction()

ghostty_union_add_qt_test(ghostty-union-tests tests/smoke_test.cpp)
ghostty_union_add_qt_test(ghostty-union-config-tests tests/config_test.cpp)
ghostty_union_add_qt_test(ghostty-union-system-tray-tests tests/system_tray_test.cpp)
ghostty_union_add_qt_test(ghostty-union-keybinds-tests tests/keybinds_test.cpp)
ghostty_union_add_qt_test(ghostty-union-config-ui-tests tests/config_ui_test.cpp)
ghostty_union_add_qt_test(ghostty-union-config-reload-tests tests/config_reload_test.cpp)
ghostty_union_add_qt_test(ghostty-union-help-tests tests/help_guide_test.cpp)
ghostty_union_add_qt_test(ghostty-union-workspace-store-tests tests/workspace_store_test.cpp)
ghostty_union_add_qt_test(ghostty-union-workspace-tree-ops-tests tests/workspace_tree_ops_test.cpp)
ghostty_union_add_qt_test(ghostty-union-command-tracker-tests tests/command_tracker_test.cpp)
ghostty_union_add_qt_test(ghostty-union-workspace-ui-tests tests/workspace_ui_test.cpp)
ghostty_union_add_qt_test(ghostty-union-workspace-organizer-ui-tests tests/workspace_organizer_ui_test.cpp)
ghostty_union_add_qt_test(ghostty-union-vpn-tests tests/vpn_manager_test.cpp)
ghostty_union_add_qt_test(ghostty-union-transient-prompt-tests tests/transient_prompt_test.cpp)
ghostty_union_add_qt_test(ghostty-union-shell-integration-tests tests/shell_integration_test.cpp)
ghostty_union_add_qt_test(ghostty-union-command-save-ui-tests tests/command_save_ui_test.cpp)
ghostty_union_add_qt_test(ghostty-union-desktop-productivity-tests tests/desktop_productivity_test.cpp)
ghostty_union_add_qt_test(ghostty-union-update-packaging-tests tests/update_packaging_test.cpp)
target_compile_definitions(ghostty-union-update-packaging-tests PRIVATE
    GHOSTTY_UNION_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

include(GNUInstallDirs)

function(ghostty_union_add_test test_name target_name)
    if(WIN32)
        add_test(NAME "${test_name}" COMMAND "${target_name}" -o -,txt)
    else()
        add_test(NAME "${test_name}" COMMAND "${target_name}")
    endif()
    set(_iso_root "${CMAKE_CURRENT_BINARY_DIR}/test-isolated/${test_name}")
    set(_env
        "QT_QPA_PLATFORM=offscreen"
        "GHOSTTY_UNION_NO_UPDATE_CHECK=1"
        "GHOSTTY_UNION_CONFIG_PATH=${_iso_root}/no-config.toml"
        "GHOSTTY_UNION_PROFILES_PATH=${_iso_root}/no-profiles.json"
        "GHOSTTY_UNION_WORKSPACES_PATH=${_iso_root}/no-workspaces.json"
        "GHOSTTY_UNION_SESSION_PATH=${_iso_root}/session.json"
        "GHOSTTY_UNION_UPDATE_STATE_PATH=${_iso_root}/update-state.json"
        "GHOSTTY_UNION_HISTORY_DIR=${_iso_root}/history"
        "XDG_CURRENT_DESKTOP="
        "XDG_SESSION_DESKTOP="
    )
    set(_env_mod "GHOSTTY_UNION_NO_OSC133=unset:")
    if(UNIX)
        file(MAKE_DIRECTORY "${_iso_root}/home")
        list(APPEND _env
            "HOME=${_iso_root}/home"
            "ZDOTDIR=${_iso_root}/home"
            "XDG_CONFIG_HOME=${_iso_root}/xdg-config"
            "XDG_DATA_HOME=${_iso_root}/xdg-data"
            "XDG_CACHE_HOME=${_iso_root}/xdg-cache"
            "XDG_STATE_HOME=${_iso_root}/xdg-state"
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
        )
    endif()
    list(APPEND _env ${ARGN})
    set_tests_properties("${test_name}" PROPERTIES
        TIMEOUT 120
        ENVIRONMENT "${_env}"
    )
    if(_env_mod)
        set_tests_properties("${test_name}" PROPERTIES ENVIRONMENT_MODIFICATION "${_env_mod}")
    endif()
endfunction()

ghostty_union_add_test(ghostty_union_config_tests ghostty-union-config-tests)
ghostty_union_add_test(ghostty_union_system_tray_tests ghostty-union-system-tray-tests)
ghostty_union_add_test(ghostty_union_keybinds_tests ghostty-union-keybinds-tests)
ghostty_union_add_test(ghostty_union_config_ui_tests ghostty-union-config-ui-tests)
ghostty_union_add_test(ghostty_union_config_reload_tests ghostty-union-config-reload-tests)
ghostty_union_add_test(ghostty_union_help_tests ghostty-union-help-tests)
ghostty_union_add_test(ghostty_union_workspace_store_tests ghostty-union-workspace-store-tests)
ghostty_union_add_test(ghostty_union_workspace_tree_ops_tests ghostty-union-workspace-tree-ops-tests)
ghostty_union_add_test(ghostty_union_command_tracker_tests ghostty-union-command-tracker-tests)
ghostty_union_add_test(ghostty_union_workspace_ui_tests ghostty-union-workspace-ui-tests)
ghostty_union_add_test(ghostty_union_workspace_organizer_ui_tests ghostty-union-workspace-organizer-ui-tests)
ghostty_union_add_test(ghostty_union_vpn_tests ghostty-union-vpn-tests)
ghostty_union_add_test(ghostty_union_transient_prompt_tests ghostty-union-transient-prompt-tests)
ghostty_union_add_test(ghostty_union_shell_integration_tests ghostty-union-shell-integration-tests)
ghostty_union_add_test(ghostty_union_command_save_ui_tests ghostty-union-command-save-ui-tests)
ghostty_union_add_test(ghostty_union_desktop_productivity_tests ghostty-union-desktop-productivity-tests)
ghostty_union_add_test(ghostty_union_update_packaging_tests ghostty-union-update-packaging-tests)
if(GHOSTTY_UNION_LINUX)
    ghostty_union_add_test(ghostty_union_smoke ghostty-union-tests
        "GHOSTTY_UNION_BUILD_DESKTOP=${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.desktop")
elseif(WIN32)
    ghostty_union_add_test(ghostty_union_smoke ghostty-union-tests
        "GHOSTTY_UNION_SHELL=cmd.exe")
else()
    ghostty_union_add_test(ghostty_union_smoke ghostty-union-tests)
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/GhosttyUnionPackaging.cmake")

set(_gu_relay_default "OFF")
if(NOT GHOSTTY_UNION_PACKAGED)
    set(_gu_relay_default "AUTO")
endif()
set(GHOSTTY_UNION_BUILD_RELAY "${_gu_relay_default}" CACHE STRING
    "Build standalone blind WebSocket relay on UNIX (AUTO, ON, OFF)")
set_property(CACHE GHOSTTY_UNION_BUILD_RELAY PROPERTY STRINGS AUTO ON OFF)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/GhosttyUnionProto.cmake")

if(UNIX AND NOT GHOSTTY_UNION_BUILD_RELAY STREQUAL "OFF")
    find_package(PkgConfig QUIET)
    set(_gu_have_sodium FALSE)
    if(TARGET ghostty-union-proto-core)
        set(_gu_have_sodium TRUE)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(_GU_SODIUM QUIET libsodium)
        if(_GU_SODIUM_FOUND)
            set(_gu_have_sodium TRUE)
        endif()
    endif()
    if(NOT _gu_have_sodium)
        find_path(_GU_SODIUM_INC NAMES sodium.h)
        find_library(_GU_SODIUM_LIB NAMES sodium libsodium)
        if(_GU_SODIUM_INC AND _GU_SODIUM_LIB)
            set(_gu_have_sodium TRUE)
        endif()
    endif()
    if(_gu_have_sodium)
        add_subdirectory(relay)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/relay_test.cpp")
            add_executable(ghostty-union-relay-tests tests/relay_test.cpp)
            set_target_properties(ghostty-union-relay-tests PROPERTIES AUTOMOC OFF)
            target_link_libraries(ghostty-union-relay-tests PRIVATE ghostty-union-relay-lib)
            target_compile_options(ghostty-union-relay-tests PRIVATE ${GHOSTTY_UNION_WARN_FLAGS})
            add_test(NAME ghostty_union_relay_tests COMMAND ghostty-union-relay-tests)
            set_tests_properties(ghostty_union_relay_tests PROPERTIES TIMEOUT 60)
        endif()
    elseif(GHOSTTY_UNION_BUILD_RELAY STREQUAL "ON")
        message(FATAL_ERROR "GHOSTTY_UNION_BUILD_RELAY=ON requires libsodium")
    else()
        message(STATUS "Ghostty Union: libsodium not found; skipping optional relay target")
    endif()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/GhosttyUnionDaemon.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/GhosttyUnionHandoff.cmake")
