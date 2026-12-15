mosaic_add_module(mosaic_runtime DEPS aot appkit compatibility core diagnostics exec foundation loader objc process routing windowserver xpc)

# Isolated Darwin runtime guests and in-process POSIX providers need pipe/signal
# APIs that are not available on Windows. The product launch path remains
# ApplicationRuntime in src/.
if(WIN32)
    target_link_libraries(mosaic_runtime PUBLIC winhttp iphlpapi ws2_32 Synchronization bcrypt)
    mosaic_exclude_module_sources(mosaic_runtime REGEX "/providers/" "/guest/")
endif()
