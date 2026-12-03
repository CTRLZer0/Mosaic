mosaic_add_module(mosaic_process DEPS core platform vfs)

if(APPLE)
    find_library(MOSAIC_COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    target_link_libraries(mosaic_process PRIVATE "${MOSAIC_COREFOUNDATION_FRAMEWORK}")
endif()
