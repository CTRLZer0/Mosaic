find_package(ZLIB REQUIRED)

mosaic_add_module(mosaic_android DEPS core)
target_link_libraries(mosaic_android PRIVATE ZLIB::ZLIB)
