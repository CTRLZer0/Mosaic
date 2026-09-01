mosaic_add_module(mosaic_objc DEPS core loader)

find_library(MOSAIC_OBJC_LIBRARY objc REQUIRED)
target_link_libraries(mosaic_objc PUBLIC "${MOSAIC_OBJC_LIBRARY}")
