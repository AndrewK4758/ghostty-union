function(ghostty_union_find_ghostty_vt)
    if(TARGET ghostty-vt::ghostty-vt)
        return()
    endif()
    find_package(ghostty-vt 1.0 CONFIG QUIET)
    if(TARGET ghostty-vt::ghostty-vt)
        return()
    endif()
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
    add_library(ghostty-vt::ghostty-vt UNKNOWN IMPORTED GLOBAL)
    set_target_properties(ghostty-vt::ghostty-vt PROPERTIES
        IMPORTED_LOCATION "${GHOSTTY_VT_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${GHOSTTY_VT_INCLUDE_DIR}"
    )
endfunction()

function(ghostty_union_probe_libsodium out_found_var)
    if(TARGET ghostty-union-proto-core OR TARGET libsodium::libsodium)
        set("${out_found_var}" TRUE PARENT_SCOPE)
        return()
    endif()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(_GU_PROBE_SODIUM QUIET libsodium)
        if(_GU_PROBE_SODIUM_FOUND)
            set("${out_found_var}" TRUE PARENT_SCOPE)
            return()
        endif()
    endif()
    find_path(_GU_PROBE_SODIUM_INC
        NAMES sodium.h
        PATHS
            "$ENV{LIBSODIUM_PREFIX}/include"
            /usr/include
            /usr/local/include
            /opt/homebrew/include
    )
    find_library(_GU_PROBE_SODIUM_LIB
        NAMES sodium libsodium
        PATHS
            "$ENV{LIBSODIUM_PREFIX}/lib"
            /usr/lib
            /usr/local/lib
            /opt/homebrew/lib
    )
    if(_GU_PROBE_SODIUM_INC AND _GU_PROBE_SODIUM_LIB)
        set("${out_found_var}" TRUE PARENT_SCOPE)
    else()
        set("${out_found_var}" FALSE PARENT_SCOPE)
    endif()
endfunction()
