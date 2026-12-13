# Shared helpers for Mosaic modules.

function(mosaic_enable_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
        if(MOSAIC_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        # Keep the warning set on C/C++/Objective-C sources only.  Experimental
        # iOS targets may also contain Swift sources; Swift 6 rejects these
        # clang-only switches when CMake emits them as target-wide options.
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Wall;-Wextra;-Wpedantic>")
        if(MOSAIC_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE
                "$<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Werror>")
        endif()
    endif()
endfunction()

# mosaic_add_module(<target> DEPS <targets...>)
#
# Expects the standard module layout:
#   <module-dir>/include/mosaic/<name>/*.h   public headers
#   <module-dir>/src/*.(cpp|mm)              implementation
function(mosaic_add_module target)
    cmake_parse_arguments(ARG "" "" "DEPS" ${ARGN})

    file(GLOB_RECURSE _mosaic_sources CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
    if(APPLE)
        file(GLOB_RECURSE _mosaic_objc_sources CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/src/*.mm")
        list(APPEND _mosaic_sources ${_mosaic_objc_sources})
    endif()

    add_library(${target} STATIC ${_mosaic_sources})

    string(REGEX REPLACE "^mosaic_" "" _short_name "${target}")
    add_library(mosaic::${_short_name} ALIAS ${target})

    target_include_directories(${target} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

    set(_deps ${ARG_DEPS})
    list(REMOVE_DUPLICATES _deps)
    foreach(dep IN LISTS _deps)
        target_link_libraries(${target} PUBLIC mosaic::${dep})
    endforeach()

    mosaic_enable_warnings(${target})
endfunction()

function(mosaic_exclude_module_sources target)
    cmake_parse_arguments(ARG "" "" "REGEX" ${ARGN})
    get_target_property(_mosaic_sources ${target} SOURCES)
    foreach(_pattern IN LISTS ARG_REGEX)
        list(FILTER _mosaic_sources EXCLUDE REGEX "${_pattern}")
    endforeach()
    set_property(TARGET ${target} PROPERTY SOURCES "${_mosaic_sources}")
endfunction()

# Copies runtime DLLs beside a Windows executable so it also starts from
# Explorer, Start menu shortcuts and file associations, where the developer's
# PATH is not available. Shared imported targets are covered by
# TARGET_RUNTIME_DLLS; Find-module targets (BZip2, ZLIB, SQLite3) are UNKNOWN
# imported libraries that only know their import .lib, so their DLL is
# derived from the vcpkg/CMake install layout (<prefix>/lib -> <prefix>/bin).
# Copying a DLL the target does not link is harmless.
function(mosaic_copy_runtime_dlls target)
    if(NOT WIN32)
        return()
    endif()
    set(_extra_dlls)
    # Find-module result variables are cached, so they are visible from every
    # directory even though the imported targets themselves are not.
    foreach(_variable IN ITEMS BZIP2_LIBRARY_RELEASE ZLIB_LIBRARY_RELEASE SQLite3_LIBRARY)
        set(_implib "${${_variable}}")
        if(NOT _implib OR NOT _implib MATCHES "\\.lib$" OR NOT EXISTS "${_implib}")
            continue()
        endif()
        get_filename_component(_stem "${_implib}" NAME_WE)
        get_filename_component(_libdir "${_implib}" DIRECTORY)
        foreach(_dll IN ITEMS "${_libdir}/../bin/${_stem}.dll" "${_libdir}/../bin/${_stem}1.dll")
            if(EXISTS "${_dll}")
                get_filename_component(_dll "${_dll}" ABSOLUTE)
                list(APPEND _extra_dlls "${_dll}")
                break()
            endif()
        endforeach()
    endforeach()
    if(_extra_dlls)
        list(REMOVE_DUPLICATES _extra_dlls)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_extra_dlls} $<TARGET_FILE_DIR:${target}>
            VERBATIM)
    endif()
    set(_dlls "$<TARGET_RUNTIME_DLLS:${target}>")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "$<IF:$<BOOL:${_dlls}>,${CMAKE_COMMAND};-E;copy_if_different;${_dlls};$<TARGET_FILE_DIR:${target}>,${CMAKE_COMMAND};-E;true>"
        COMMAND_EXPAND_LISTS
        VERBATIM)
endfunction()

# Embeds the long-path manifest in a Windows executable so it can read and
# install guest bundles whose paths exceed MAX_PATH (e.g. Xcode frameworks).
function(mosaic_enable_long_paths target)
    if(WIN32)
        target_sources(${target} PRIVATE
            "${PROJECT_SOURCE_DIR}/cmake/windows/MosaicLongPathAware.manifest")
    endif()
endfunction()
