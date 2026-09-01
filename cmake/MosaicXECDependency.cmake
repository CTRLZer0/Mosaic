# MosaicXEC external dependency resolution.
#
# The backend can be consumed either from a developer checkout or from an
# installed CMake package. Network fetching is deliberately not implicit: Mosaic
# builds should remain reproducible and private/public repository policy should
# not be encoded in the build graph.

function(mosaic_resolve_xec_dependency)
    if(TARGET mosaicxec::core)
        if(MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC AND NOT TARGET mosaicxec::metal)
            message(FATAL_ERROR
                "Mosaic GPU XEC requires MosaicXEC with the mosaicxec::metal target")
        endif()
        return()
    endif()

    if(MOSAIC_XEC_SOURCE_DIR)
        get_filename_component(_mosaic_xec_source
            "${MOSAIC_XEC_SOURCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
        if(NOT EXISTS "${_mosaic_xec_source}/CMakeLists.txt")
            message(FATAL_ERROR
                "MOSAIC_XEC_SOURCE_DIR does not contain MosaicXEC: ${_mosaic_xec_source}")
        endif()

        # Mosaic owns the superproject policy; MosaicXEC contributes only the
        # requested execution targets and never runs its own tests/benchmarks as
        # a nested project.
        set(MOSAICXEC_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(MOSAICXEC_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
        set(MOSAICXEC_BUILD_METAL ${MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC}
            CACHE BOOL "" FORCE)
        set(MOSAICXEC_WARNINGS_AS_ERRORS ${MOSAIC_WARNINGS_AS_ERRORS}
            CACHE BOOL "" FORCE)
        add_subdirectory(
            "${_mosaic_xec_source}"
            "${CMAKE_BINARY_DIR}/_deps/mosaicxec"
            EXCLUDE_FROM_ALL)
    else()
        find_package(MosaicXEC CONFIG REQUIRED)
    endif()

    if(NOT TARGET mosaicxec::core)
        message(FATAL_ERROR
            "MosaicXEC was resolved but did not export mosaicxec::core")
    endif()
    if(MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC AND NOT TARGET mosaicxec::metal)
        message(FATAL_ERROR
            "Mosaic GPU XEC requires MosaicXEC built with MOSAICXEC_BUILD_METAL=ON")
    endif()
endfunction()
