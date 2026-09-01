mosaic_add_module(mosaic_vfs DEPS core)

find_library(MOSAIC_BZ2_LIBRARY bz2 REQUIRED)
target_link_libraries(mosaic_vfs PUBLIC "${MOSAIC_BZ2_LIBRARY}")
