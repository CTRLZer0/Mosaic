set(MOSAIC_NATIVE_COCOA_EXECUTABLE MosaicNativeCocoa)
configure_file(Info.plist.in MosaicNativeCocoa-Info.plist @ONLY)

add_executable(mosaic_native_cocoa_app MACOSX_BUNDLE main.mm)
set_target_properties(mosaic_native_cocoa_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_NATIVE_COCOA_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/MosaicNativeCocoa-Info.plist")
find_library(MOSAIC_NATIVE_COCOA_APPKIT_FRAMEWORK AppKit REQUIRED)
target_link_libraries(mosaic_native_cocoa_app
    PRIVATE "${MOSAIC_NATIVE_COCOA_APPKIT_FRAMEWORK}")
mosaic_enable_warnings(mosaic_native_cocoa_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_native_cocoa_host_prepare
        COMMAND mosaic_run --host-appkit --prepare
            "$<TARGET_BUNDLE_DIR:mosaic_native_cocoa_app>")
    set_tests_properties(app_native_cocoa_host_prepare PROPERTIES
        PASS_REGULAR_EXPRESSION "\\[forward\\].*AppKit.framework/AppKit;Preparation: READY")

    if(MOSAIC_TEST_NATIVE_UI)
        add_test(NAME app_native_cocoa_host_execute
            COMMAND mosaic_run --host-appkit --execute
                "$<TARGET_BUNDLE_DIR:mosaic_native_cocoa_app>")
        set_tests_properties(app_native_cocoa_host_execute PROPERTIES
            PASS_REGULAR_EXPRESSION "NSApplicationMain launched the native Cocoa guest"
            TIMEOUT 10)
    endif()
endif()
