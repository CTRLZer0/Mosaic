mosaic_add_module(mosaic_appkit DEPS core foundation)

if(APPLE)
    find_library(MOSAIC_APPKIT_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    target_link_libraries(mosaic_appkit PUBLIC "${MOSAIC_APPKIT_FOUNDATION_FRAMEWORK}")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set_source_files_properties(src/UIKitWindowPresenter.mm PROPERTIES
        COMPILE_OPTIONS "-fobjc-arc")
    find_library(MOSAIC_APPKIT_UIKIT_FRAMEWORK UIKit REQUIRED)
    find_library(MOSAIC_APPKIT_COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
    target_link_libraries(mosaic_appkit PUBLIC
        "${MOSAIC_APPKIT_UIKIT_FRAMEWORK}"
        "${MOSAIC_APPKIT_COREGRAPHICS_FRAMEWORK}")
endif()

if(WIN32)
    target_link_libraries(mosaic_appkit PRIVATE mosaic::exec mosaic::objc user32)
endif()
