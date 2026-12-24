set(GHOSTTY_UNION_BUILD_PROTO "AUTO" CACHE STRING
    "Build pure C++20 protocol library (AUTO|ON|OFF; AUTO skips when packaged or deps absent)")
set_property(CACHE GHOSTTY_UNION_BUILD_PROTO PROPERTY STRINGS AUTO ON OFF)

if(GHOSTTY_UNION_BUILD_PROTO STREQUAL "ON")
    add_subdirectory(libs/proto)
elseif(GHOSTTY_UNION_BUILD_PROTO STREQUAL "AUTO")
    if(GHOSTTY_UNION_PACKAGED)
        message(STATUS "Ghostty Union: GHOSTTY_UNION_BUILD_PROTO=AUTO skipped under GHOSTTY_UNION_PACKAGED=ON")
    else()
        find_package(ZLIB QUIET)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(_GU_PROTO_SODIUM QUIET libsodium)
        endif()
        find_path(_GU_PROTO_SODIUM_INC NAMES sodium.h
            PATHS "$ENV{LIBSODIUM_PREFIX}/include" /usr/include /usr/local/include /opt/homebrew/include)
        find_library(_GU_PROTO_SODIUM_LIB NAMES sodium libsodium
            PATHS "$ENV{LIBSODIUM_PREFIX}/lib" /usr/lib /usr/local/lib /opt/homebrew/lib)
        if(ZLIB_FOUND AND (_GU_PROTO_SODIUM_FOUND OR (_GU_PROTO_SODIUM_INC AND _GU_PROTO_SODIUM_LIB)))
            add_subdirectory(libs/proto)
        else()
            message(STATUS "Ghostty Union: libsodium or zlib not found; skipping optional libs/proto")
        endif()
    endif()
elseif(NOT GHOSTTY_UNION_BUILD_PROTO STREQUAL "OFF")
    message(FATAL_ERROR
        "GHOSTTY_UNION_BUILD_PROTO must be AUTO, ON, or OFF, got '${GHOSTTY_UNION_BUILD_PROTO}'")
endif()
