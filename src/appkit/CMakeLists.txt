mosaic_add_module(mosaic_appkit DEPS core foundation)

find_library(MOSAIC_APPKIT_FOUNDATION_FRAMEWORK Foundation REQUIRED)
target_link_libraries(mosaic_appkit PUBLIC "${MOSAIC_APPKIT_FOUNDATION_FRAMEWORK}")
