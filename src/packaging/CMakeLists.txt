if(NOT TARGET liblzma)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    add_subdirectory(
        "${PROJECT_SOURCE_DIR}/third_party/xz"
        "${CMAKE_CURRENT_BINARY_DIR}/xz"
        EXCLUDE_FROM_ALL)
endif()

mosaic_add_module(mosaic_packaging DEPS core platform vfs)

target_link_libraries(mosaic_packaging PRIVATE liblzma)
target_include_directories(mosaic_packaging PRIVATE
    "${PROJECT_SOURCE_DIR}/third_party/xz/src/liblzma/api")
