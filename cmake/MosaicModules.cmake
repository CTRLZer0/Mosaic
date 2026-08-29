# Shared helpers for Mosaic modules.

function(mosaic_enable_warnings target)
    # Keep warning policy on the C-family frontends. Some application targets
    # also contain Swift; forwarding Clang/MSVC warning switches to swiftc is
    # invalid and makes mixed-language targets unnecessarily fragile.
    if(MSVC)
        target_compile_options(${target} PRIVATE
            $<$<COMPILE_LANGUAGE:C,CXX>:/W4>)
        if(MOSAIC_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE
                $<$<COMPILE_LANGUAGE:C,CXX>:/WX>)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            $<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Wall>
            $<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Wextra>
            $<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Wpedantic>)
        if(MOSAIC_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE
                $<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Werror>)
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
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.mm")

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
