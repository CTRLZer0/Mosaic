mosaic_add_module(mosaic_graphics DEPS core)

if(APPLE)
    set_source_files_properties(
        src/MetalBridge.mm
        src/SharedIOSurface.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    find_library(MOSAIC_GRAPHICS_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(MOSAIC_GRAPHICS_METAL_FRAMEWORK Metal REQUIRED)
    find_library(MOSAIC_GRAPHICS_IOSURFACE_FRAMEWORK IOSurface REQUIRED)
    target_link_libraries(mosaic_graphics PUBLIC
        "${MOSAIC_GRAPHICS_FOUNDATION_FRAMEWORK}"
        "${MOSAIC_GRAPHICS_METAL_FRAMEWORK}"
        "${MOSAIC_GRAPHICS_IOSURFACE_FRAMEWORK}")
endif()
