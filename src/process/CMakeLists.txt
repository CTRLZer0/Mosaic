mosaic_add_module(mosaic_process DEPS core vfs loader)

find_library(MOSAIC_COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
target_link_libraries(mosaic_process PRIVATE "${MOSAIC_COREFOUNDATION_FRAMEWORK}")
