# Resolve MosaicXEC as an explicitly external dependency.
#
# Network fetching is deliberately not implicit. A build may point at a source
# checkout, place one at third_party/MosaicXEC, or provide an installed CMake
# package through CMAKE_PREFIX_PATH / MosaicXEC_DIR.

function(mosaic_resolve_xec_dependency)
    if(TARGET mosaicxec::core)
        set(_mosaic_xec_already_resolved TRUE)
    else()
        set(_mosaic_xec_already_resolved FALSE)
    endif()

    if(NOT _mosaic_xec_already_resolved)
        set(_mosaic_xec_source "")
        if(MOSAIC_XEC_SOURCE_DIR)
            get_filename_component(_mosaic_xec_source
                "${MOSAIC_XEC_SOURCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/MosaicXEC/CMakeLists.txt")
            set(_mosaic_xec_source "${CMAKE_CURRENT_SOURCE_DIR}/third_party/MosaicXEC")
        endif()

        if(_mosaic_xec_source)
            if(NOT EXISTS "${_mosaic_xec_source}/CMakeLists.txt")
                message(FATAL_ERROR
                    "MOSAIC_XEC_SOURCE_DIR does not contain MosaicXEC: ${_mosaic_xec_source}")
            endif()

            # Mosaic owns the enclosing build policy. Standalone tests and
            # benchmarks are intentionally not duplicated inside the product.
            set(MOSAICXEC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
            set(MOSAICXEC_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
            set(MOSAICXEC_BUILD_METAL ${MOSAIC_ENABLE_XEC_METAL} CACHE BOOL "" FORCE)
            set(MOSAICXEC_WARNINGS_AS_ERRORS ${MOSAIC_WARNINGS_AS_ERRORS} CACHE BOOL "" FORCE)
            add_subdirectory(
                "${_mosaic_xec_source}"
                "${CMAKE_BINARY_DIR}/_deps/mosaicxec"
                EXCLUDE_FROM_ALL)
        else()
            find_package(MosaicXEC CONFIG REQUIRED)
        endif()
    endif()

    if(NOT TARGET mosaicxec::core)
        message(FATAL_ERROR
            "MosaicXEC was resolved but did not export mosaicxec::core")
    endif()

    if(MOSAIC_ENABLE_XEC_METAL AND NOT TARGET mosaicxec::metal)
        message(FATAL_ERROR
            "MOSAIC_ENABLE_XEC_METAL=ON requires MosaicXEC built with its metal target")
    endif()
endfunction()
