option(GHOSTTY_UNION_PACKAGED
    "Build as an OS-packaged installation (omits self-updater, uses native upgrade command)" OFF)
set(GHOSTTY_UNION_PACKAGE_MANAGER "" CACHE STRING
    "Package manager id when GHOSTTY_UNION_PACKAGED=ON (pacman|apt|rpm|homebrew|winget)")
set(GHOSTTY_UNION_PRIVATE_LIBDIR "" CACHE STRING
    "Optional private library subdir relative to CMAKE_INSTALL_PREFIX (e.g. lib/ghostty-union)")

set(_ghostty_union_allowed_pms pacman apt rpm homebrew winget)

if(GHOSTTY_UNION_PACKAGED)
    list(FIND _ghostty_union_allowed_pms "${GHOSTTY_UNION_PACKAGE_MANAGER}" _gu_pm_idx)
    if(_gu_pm_idx EQUAL -1)
        message(FATAL_ERROR
            "packaging.cmake.invalid_package_manager: "
            "GHOSTTY_UNION_PACKAGED=ON requires GHOSTTY_UNION_PACKAGE_MANAGER in "
            "{pacman, apt, rpm, homebrew, winget}, got '${GHOSTTY_UNION_PACKAGE_MANAGER}'")
    endif()
    target_compile_definitions(ghostty-union-core PUBLIC
        GHOSTTY_UNION_PACKAGED=1
        GHOSTTY_UNION_PACKAGE_MANAGER="${GHOSTTY_UNION_PACKAGE_MANAGER}"
    )
else()
    target_compile_definitions(ghostty-union-core PUBLIC
        GHOSTTY_UNION_PACKAGED=0
        GHOSTTY_UNION_PACKAGE_MANAGER=""
    )
endif()

if(NOT "${GHOSTTY_UNION_PRIVATE_LIBDIR}" STREQUAL "")
    if(IS_ABSOLUTE "${GHOSTTY_UNION_PRIVATE_LIBDIR}"
       OR "${GHOSTTY_UNION_PRIVATE_LIBDIR}" MATCHES "^/"
       OR "${GHOSTTY_UNION_PRIVATE_LIBDIR}" MATCHES "^[A-Za-z]:"
       OR "${GHOSTTY_UNION_PRIVATE_LIBDIR}" MATCHES "\\\\"
       OR "${GHOSTTY_UNION_PRIVATE_LIBDIR}" MATCHES "(^|/)\\.\\.(/|$)")
        message(FATAL_ERROR
            "packaging.cmake.invalid_private_libdir: "
            "GHOSTTY_UNION_PRIVATE_LIBDIR must be a clean relative path without '..' "
            "or leading slash, got '${GHOSTTY_UNION_PRIVATE_LIBDIR}'")
    endif()
    if(UNIX)
        if(APPLE)
            set(_gu_install_rpath "@executable_path/../${GHOSTTY_UNION_PRIVATE_LIBDIR}")
        else()
            set(_gu_install_rpath "\$ORIGIN/../${GHOSTTY_UNION_PRIVATE_LIBDIR}")
        endif()
        set_target_properties(ghostty-union PROPERTIES
            INSTALL_RPATH "${_gu_install_rpath}"
            INSTALL_RPATH_USE_LINK_PATH FALSE
            BUILD_RPATH_USE_ORIGIN TRUE
        )
    endif()
endif()

install(TARGETS ghostty-union RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

if(UNIX AND NOT GHOSTTY_UNION_PACKAGED)
    install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/update.sh"
            DESTINATION "${CMAKE_INSTALL_BINDIR}"
            RENAME "ghostty-union-update")
endif()

if(WIN32)
    install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/ghostty-union.ico"
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/ghostty-union.svg"
        DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
    if(NOT GHOSTTY_UNION_PACKAGED)
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/scripts/update.ps1"
                DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
endif()

if(GHOSTTY_UNION_LINUX)
    # Always emit ghostty-union.desktop with absolute paths for build-dir smoke tests.
    set(GHOSTTY_UNION_EXEC "${CMAKE_INSTALL_FULL_BINDIR}/ghostty-union")
    set(GHOSTTY_UNION_ICON "com.mitchellh.ghostty")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/ghostty-union.desktop.in"
        "${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.desktop"
        @ONLY
    )

    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/ghostty-union.svg"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")

    if(GHOSTTY_UNION_PACKAGED)
        # Packaged installs ship deterministic PATH-relative launcher fields with zero
        # build-host or DESTDIR paths and skip host icon probing completely.
        set(GHOSTTY_UNION_EXEC "ghostty-union")
        set(GHOSTTY_UNION_ICON "ghostty-union")
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/ghostty-union.desktop.in"
            "${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.packaged.desktop"
            @ONLY
        )
        install(FILES "${CMAKE_CURRENT_BINARY_DIR}/ghostty-union.packaged.desktop"
                DESTINATION "${CMAKE_INSTALL_DATADIR}/applications"
                RENAME "ghostty-union.desktop")
    else()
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
endif()
