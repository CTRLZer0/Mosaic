mosaic_add_module(mosaic_appkit DEPS core foundation graphics)
target_sources(mosaic_appkit PRIVATE src/SemanticWindow.c src/SemanticView.c src/SemanticOpenGL.c)

if(APPLE)
    find_library(MOSAIC_APPKIT_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    target_link_libraries(mosaic_appkit PUBLIC "${MOSAIC_APPKIT_FOUNDATION_FRAMEWORK}")
endif()

if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT MOSAIC_TARGET_MACCATALYST)
    set_source_files_properties(src/CocoaWindowPresenter.mm PROPERTIES
        COMPILE_OPTIONS "-fobjc-arc")
    find_library(MOSAIC_APPKIT_COCOA_FRAMEWORK AppKit REQUIRED)
    target_link_libraries(mosaic_appkit PUBLIC "${MOSAIC_APPKIT_COCOA_FRAMEWORK}")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS" OR MOSAIC_TARGET_MACCATALYST)
    set_source_files_properties(src/UIKitWindowPresenter.mm PROPERTIES
        COMPILE_OPTIONS "-fobjc-arc")

    if(MOSAIC_TARGET_MACCATALYST)
        set(_mosaic_iossupport_frameworks
            "${CMAKE_OSX_SYSROOT}/System/iOSSupport/System/Library/Frameworks")
        find_library(MOSAIC_APPKIT_UIKIT_FRAMEWORK UIKit
            PATHS "${_mosaic_iossupport_frameworks}" NO_DEFAULT_PATH REQUIRED)
        # CoreGraphics is shared with macOS for Catalyst; keep the normal SDK
        # lookup rather than forcing an iOSSupport-only path.
        find_library(MOSAIC_APPKIT_COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
        unset(_mosaic_iossupport_frameworks)
    else()
        find_library(MOSAIC_APPKIT_UIKIT_FRAMEWORK UIKit REQUIRED)
        find_library(MOSAIC_APPKIT_COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
    endif()

    target_link_libraries(mosaic_appkit PUBLIC
        "${MOSAIC_APPKIT_UIKIT_FRAMEWORK}"
        "${MOSAIC_APPKIT_COREGRAPHICS_FRAMEWORK}")
endif()

if(WIN32)
    target_sources(mosaic_appkit PRIVATE
        "${PROJECT_SOURCE_DIR}/src/platform/windows/windowing/Win32WindowPresenter.cpp")
    target_include_directories(mosaic_appkit PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(mosaic_appkit PRIVATE mosaic::exec mosaic::objc user32)
endif()
