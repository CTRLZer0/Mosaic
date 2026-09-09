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
