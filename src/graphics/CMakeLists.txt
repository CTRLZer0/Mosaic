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

    if(MOSAIC_BUILD_TESTS)
        add_executable(mosaic_shared_surface_transport_test
            "${PROJECT_SOURCE_DIR}/tests/unit/shared_surface_transport_test.cpp")
        target_link_libraries(mosaic_shared_surface_transport_test PRIVATE mosaic::graphics)
        mosaic_enable_warnings(mosaic_shared_surface_transport_test)
        add_test(NAME shared_surface_transport_contracts
            COMMAND mosaic_shared_surface_transport_test)
    endif()
endif()
if(WIN32)
    target_sources(mosaic_graphics PRIVATE
        "${PROJECT_SOURCE_DIR}/src/platform/windows/graphics/Win32GraphicsProviders.cpp"
        "${PROJECT_SOURCE_DIR}/src/platform/windows/graphics/Win32DesktopOpenGLContext.cpp")
    # DirectWrite supplies hinted anti-aliased glyphs for the shared scene
    # renderer's text rasterizer; the renderer itself stays platform-neutral.
    target_link_libraries(mosaic_graphics PUBLIC dwrite)
endif()