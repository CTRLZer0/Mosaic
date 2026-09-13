if(NOT TARGET liblzma)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    # xz is an implementation dependency, not part of Mosaic's test surface.
    # Prevent its own CTest targets from leaking into the parent build while
    # preserving the caller's BUILD_TESTING value for Mosaic itself.
    set(_MOSAIC_SAVED_BUILD_TESTING "${BUILD_TESTING}")
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    add_subdirectory(
        "${PROJECT_SOURCE_DIR}/third_party/xz"
        "${CMAKE_CURRENT_BINARY_DIR}/xz"
        EXCLUDE_FROM_ALL)
    set(BUILD_TESTING "${_MOSAIC_SAVED_BUILD_TESTING}" CACHE BOOL "" FORCE)
    unset(_MOSAIC_SAVED_BUILD_TESTING)
endif()

mosaic_add_module(mosaic_packaging DEPS core platform vfs)

target_link_libraries(mosaic_packaging PRIVATE liblzma)
target_include_directories(mosaic_packaging PRIVATE
    "${PROJECT_SOURCE_DIR}/third_party/xz/src/liblzma/api")
