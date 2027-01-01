# Guarded desktop Exec= resolver shared by cmake --install and packaging tests.
# Prevents temporary staging directories (/tmp/*, /var/tmp/*) from leaking into
# installed TryExec= and Exec= fields in ghostty-union.desktop.

function(ghostty_union_resolve_desktop_exec out_var install_prefix install_bindir env_desktop_exec env_desktop_prefix)
    set(_gu_exec "")
    if(NOT "${env_desktop_exec}" STREQUAL "")
        set(_gu_exec "${env_desktop_exec}")
    elseif(NOT "${env_desktop_prefix}" STREQUAL "")
        string(REGEX REPLACE "/+$" "" _gu_prefix "${env_desktop_prefix}")
        set(_gu_exec "${_gu_prefix}/${install_bindir}/ghostty-union")
    else()
        string(REGEX REPLACE "/+$" "" _gu_prefix "${install_prefix}")
        set(_gu_candidate "${_gu_prefix}/${install_bindir}/ghostty-union")
        if(_gu_candidate MATCHES "^(/tmp|/var/tmp)/")
            message(STATUS
                "Ghostty Union: staging prefix '${_gu_prefix}' detected; "
                "falling back to PATH-relative Exec=ghostty-union (set GHOSTTY_UNION_DESKTOP_PREFIX or GHOSTTY_UNION_DESKTOP_EXEC to override)")
            set(_gu_exec "ghostty-union")
        else()
            set(_gu_exec "${_gu_candidate}")
        endif()
    endif()
    set("${out_var}" "${_gu_exec}" PARENT_SCOPE)
endfunction()
