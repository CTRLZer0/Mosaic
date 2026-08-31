find_package(ZLIB REQUIRED)

# Android is a semantic adapter over Mosaic's existing runtime substrate. Keep
# these dependencies explicit so new Android code does not grow parallel VFS,
# sandbox, graphics, input or window-server implementations.
mosaic_add_module(mosaic_android DEPS
    core
    process
    vfs
    graphics
    windowserver)
target_link_libraries(mosaic_android PRIVATE ZLIB::ZLIB)
