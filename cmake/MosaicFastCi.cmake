# FastCi compiler-cache integration for Mosaic host builds.
#
# FastCi is a drop-in compiler launcher. When enabled, CMake invokes
# `fastci wrap -- <compiler> <args>` so object files are content-addressed in
# the local CAS and restored on subsequent builds. No source or target changes
# are required beyond selecting this module.
#
# Options:
#   MOSAIC_USE_FASTCI=AUTO|ON|OFF  AUTO enables it when a fastci binary is found.
#   MOSAIC_FASTCI_EXECUTABLE       Explicit path to the fastci executable.
#   MOSAIC_FASTCI_CACHE_DIR        Local CAS/statcache directory (FASTCI_CACHE_DIR).
#   MOSAIC_FASTCI_VERIFY_INPUTS    fast, sample or strict (default: sample).
#   MOSAIC_FASTCI_REMOTE_CACHE     Optional http(s):// or file:// Remote CAS URL.
#   MOSAIC_FASTCI_REMOTE_READ_ONLY Read-only Remote CAS for untrusted builds.
#   MOSAIC_FASTCI_LINK_CACHE       Cache linker steps too (non-MSVC toolchains).

function(_mosaic_disable_fastci_launchers)
    if(NOT MOSAIC_FASTCI_LAUNCHER_ACTIVE)
        return()
    endif()
    foreach(_variable IN ITEMS
            CMAKE_C_COMPILER_LAUNCHER
            CMAKE_CXX_COMPILER_LAUNCHER
            CMAKE_OBJC_COMPILER_LAUNCHER
            CMAKE_OBJCXX_COMPILER_LAUNCHER
            CMAKE_C_LINKER_LAUNCHER
            CMAKE_CXX_LINKER_LAUNCHER
            CMAKE_XCODE_ATTRIBUTE_C_COMPILER_LAUNCHER
            CMAKE_XCODE_ATTRIBUTE_CXX_COMPILER_LAUNCHER
            CMAKE_XCODE_ATTRIBUTE_CLANG_ENABLE_EXPLICIT_MODULES_WITH_COMPILER_LAUNCHER)
        unset(${_variable} CACHE)
    endforeach()
    unset(MOSAIC_FASTCI_LAUNCHER_ACTIVE CACHE)
endfunction()

function(_mosaic_fastci_write_xcode_launcher name)
    string(CONCAT _script
        "#!/bin/sh\n"
        "# Xcode 26 exports every platform deployment target into build phases.\n"
        "# The redundant values make clang abort with conflicting deployment\n"
        "# targets before a cache entry can be produced.\n"
        "unset MACOSX_DEPLOYMENT_TARGET IPHONEOS_DEPLOYMENT_TARGET TVOS_DEPLOYMENT_TARGET WATCHOS_DEPLOYMENT_TARGET XROS_DEPLOYMENT_TARGET DRIVERKIT_DEPLOYMENT_TARGET\n"
        "exec \"${_mosaic_fastci}\" wrap")
    if(_mosaic_fastci_cache_dir)
        string(APPEND _script " --cache-dir \"${_mosaic_fastci_cache_dir}\"")
    endif()
    if(MOSAIC_FASTCI_VERIFY_INPUTS)
        string(APPEND _script " --verify-inputs \"${MOSAIC_FASTCI_VERIFY_INPUTS}\"")
    endif()
    if(MOSAIC_FASTCI_REMOTE_CACHE)
        string(APPEND _script " --remote-cache \"${MOSAIC_FASTCI_REMOTE_CACHE}\"")
        if(MOSAIC_FASTCI_REMOTE_READ_ONLY)
            string(APPEND _script " --remote-read-only")
        endif()
    endif()
    # Xcode invokes the launcher with the real compiler as its first argument.
    string(APPEND _script " -- \"$@\"\n")
    set(_launcher "${_mosaic_fastci_xcode_dir}/${name}")
    file(WRITE "${_launcher}" "${_script}")
    file(CHMOD "${_launcher}"
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                         GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
endfunction()

function(mosaic_configure_fastci)
    if(NOT MOSAIC_USE_FASTCI)
        _mosaic_disable_fastci_launchers()
        return()
    endif()

    # Respect launchers supplied by the user or by a CI action such as
    # seregonwar/FastCi. Replacing them here would silently drop their options.
    # Launchers this module installed on an earlier configure are upgraded in
    # place so FastCi cache options can be changed without a clean build dir.
    set(_mosaic_existing_launchers
        "${CMAKE_C_COMPILER_LAUNCHER};${CMAKE_CXX_COMPILER_LAUNCHER};"
        "${CMAKE_OBJC_COMPILER_LAUNCHER};${CMAKE_OBJCXX_COMPILER_LAUNCHER}")
    string(REPLACE ";" "" _mosaic_existing_launchers
        "${_mosaic_existing_launchers}")
    string(STRIP "${_mosaic_existing_launchers}" _mosaic_existing_launchers)
    if(_mosaic_existing_launchers)
        if(NOT MOSAIC_FASTCI_LAUNCHER_ACTIVE OR
           NOT _mosaic_existing_launchers MATCHES "[Ff]astci")
            message(STATUS
                "FastCi: compiler launcher already configured; leaving it unchanged")
            return()
        endif()
    endif()

    set(_mosaic_fastci "${MOSAIC_FASTCI_EXECUTABLE}")
    if(NOT _mosaic_fastci AND DEFINED ENV{FASTCI})
        set(_mosaic_fastci "$ENV{FASTCI}")
    endif()
    if(NOT _mosaic_fastci AND DEFINED ENV{FASTCI_EXECUTABLE})
        set(_mosaic_fastci "$ENV{FASTCI_EXECUTABLE}")
    endif()
    if(NOT _mosaic_fastci)
        unset(_mosaic_fastci)
        find_program(_mosaic_fastci NAMES fastci fastci.exe)
    endif()

    if(NOT _mosaic_fastci OR NOT EXISTS "${_mosaic_fastci}")
        if(NOT MOSAIC_USE_FASTCI STREQUAL "AUTO")
            message(FATAL_ERROR
                "MOSAIC_USE_FASTCI requested FastCi but no fastci executable was found. "
                "Set MOSAIC_FASTCI_EXECUTABLE or export FASTCI.")
        endif()
        _mosaic_disable_fastci_launchers()
        message(STATUS
            "FastCi: not found; compiler cache disabled "
            "(set MOSAIC_FASTCI_EXECUTABLE to enable it)")
        return()
    endif()

    execute_process(
        COMMAND "${_mosaic_fastci}" version
        RESULT_VARIABLE _mosaic_fastci_version_result
        OUTPUT_VARIABLE _mosaic_fastci_version_output
        ERROR_VARIABLE _mosaic_fastci_version_error
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _mosaic_fastci_version_result EQUAL 0)
        if(NOT MOSAIC_USE_FASTCI STREQUAL "AUTO")
            message(FATAL_ERROR
                "FastCi executable '${_mosaic_fastci}' failed to start: "
                "${_mosaic_fastci_version_error}")
        endif()
        _mosaic_disable_fastci_launchers()
        message(STATUS "FastCi: executable is not usable; compiler cache disabled")
        return()
    endif()
    string(REGEX MATCH "FastCi [0-9]+\\.[0-9]+\\.[0-9]+"
        _mosaic_fastci_version "${_mosaic_fastci_version_output}")

    # Build the launcher once and reuse it for every enabled language. The
    # explicit `wrap --` form keeps FastCi's options separate from compiler
    # arguments and works for cl.exe, clang and gcc. MSVC/CMake dependency
    # scanning produces macro-computed includes, which FastCi can cache only
    # when its preprocessor cache is enabled.
    set(_mosaic_fastci_launcher)
    if(MOSAIC_FASTCI_PP_CACHE)
        list(APPEND _mosaic_fastci_launcher "${CMAKE_COMMAND}" -E env
            "FASTCI_PP_CACHE=1")
    endif()
    list(APPEND _mosaic_fastci_launcher "${_mosaic_fastci}" wrap)
    if(MOSAIC_FASTCI_CACHE_DIR)
        get_filename_component(_mosaic_fastci_cache_dir "${MOSAIC_FASTCI_CACHE_DIR}"
            ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
        file(MAKE_DIRECTORY "${_mosaic_fastci_cache_dir}")
        list(APPEND _mosaic_fastci_launcher --cache-dir "${_mosaic_fastci_cache_dir}")
    endif()
    if(MOSAIC_FASTCI_VERIFY_INPUTS)
        list(APPEND _mosaic_fastci_launcher
            --verify-inputs "${MOSAIC_FASTCI_VERIFY_INPUTS}")
    endif()
    if(MOSAIC_FASTCI_REMOTE_CACHE)
        list(APPEND _mosaic_fastci_launcher
            --remote-cache "${MOSAIC_FASTCI_REMOTE_CACHE}")
        if(MOSAIC_FASTCI_REMOTE_READ_ONLY)
            list(APPEND _mosaic_fastci_launcher --remote-read-only)
        endif()
    endif()
    list(APPEND _mosaic_fastci_launcher --)

    # The Xcode generator ignores CMAKE_<LANG>_COMPILER_LAUNCHER. Xcode 16+
    # honors the C_COMPILER_LAUNCHER/CXX_COMPILER_LAUNCHER build settings
    # instead, invoking them as `<launcher> <compiler> <args>`.
    if(CMAKE_GENERATOR STREQUAL "Xcode")
        set(_mosaic_fastci_xcode_dir "${CMAKE_BINARY_DIR}/fastci-xcode")
        file(MAKE_DIRECTORY "${_mosaic_fastci_xcode_dir}")
        _mosaic_fastci_write_xcode_launcher(clang)
        _mosaic_fastci_write_xcode_launcher(clang++)
        if(EXISTS "${_mosaic_fastci_xcode_dir}/clang")
            set(CMAKE_XCODE_ATTRIBUTE_C_COMPILER_LAUNCHER
                "${_mosaic_fastci_xcode_dir}/clang" CACHE STRING "" FORCE)
        endif()
        if(EXISTS "${_mosaic_fastci_xcode_dir}/clang++")
            set(CMAKE_XCODE_ATTRIBUTE_CXX_COMPILER_LAUNCHER
                "${_mosaic_fastci_xcode_dir}/clang++" CACHE STRING "" FORCE)
        endif()
        # Xcode 26 refuses to combine a compiler launcher with explicit module
        # builds unless this is explicitly acknowledged.
        set(CMAKE_XCODE_ATTRIBUTE_CLANG_ENABLE_EXPLICIT_MODULES_WITH_COMPILER_LAUNCHER
            YES CACHE STRING "" FORCE)
    endif()

    set(CMAKE_C_COMPILER_LAUNCHER "${_mosaic_fastci_launcher}" CACHE STRING
        "FastCi compiler launcher" FORCE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${_mosaic_fastci_launcher}" CACHE STRING
        "FastCi compiler launcher" FORCE)
    if(APPLE)
        set(CMAKE_OBJC_COMPILER_LAUNCHER "${_mosaic_fastci_launcher}" CACHE STRING
            "FastCi compiler launcher" FORCE)
        set(CMAKE_OBJCXX_COMPILER_LAUNCHER "${_mosaic_fastci_launcher}" CACHE STRING
            "FastCi compiler launcher" FORCE)
    endif()

    # MSVC link steps are transparent pass-throughs in FastCi, so only wire the
    # link cache for the GNU/Clang families where it is meaningful.
    if(MOSAIC_FASTCI_LINK_CACHE AND NOT MSVC)
        set(CMAKE_C_LINKER_LAUNCHER "${_mosaic_fastci_launcher}" CACHE STRING
            "FastCi linker launcher" FORCE)
        set(CMAKE_CXX_LINKER_LAUNCHER "${_mosaic_fastci_launcher}" CACHE STRING
            "FastCi linker launcher" FORCE)
    endif()

    if(_mosaic_fastci_cache_dir)
        set(_mosaic_fastci_cache_label "${_mosaic_fastci_cache_dir}")
    else()
        set(_mosaic_fastci_cache_label "default")
    endif()
    message(STATUS
        "FastCi: ${_mosaic_fastci} ${_mosaic_fastci_version} "
        "(cache: ${_mosaic_fastci_cache_label}; verify: ${MOSAIC_FASTCI_VERIFY_INPUTS})")
    if(MOSAIC_FASTCI_REMOTE_CACHE)
        message(STATUS "FastCi: Remote CAS ${MOSAIC_FASTCI_REMOTE_CACHE}")
    endif()
    set(MOSAIC_FASTCI_LAUNCHER_ACTIVE ON CACHE INTERNAL
        "FastCi launchers were installed by MosaicFastCi.cmake" FORCE)
endfunction()
