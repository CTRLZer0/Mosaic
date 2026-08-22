set(MOSAIC_NATIVE_NIB_EXECUTABLE MosaicNativeNib)
configure_file(Info.plist.in MosaicNativeNib-Info.plist @ONLY)

add_executable(mosaic_native_nib_app MACOSX_BUNDLE main.mm)
set_target_properties(mosaic_native_nib_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_NATIVE_NIB_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/MosaicNativeNib-Info.plist")
find_library(MOSAIC_NATIVE_NIB_APPKIT_FRAMEWORK AppKit REQUIRED)
target_link_libraries(mosaic_native_nib_app
    PRIVATE "${MOSAIC_NATIVE_NIB_APPKIT_FRAMEWORK}")
mosaic_enable_warnings(mosaic_native_nib_app)

set(MOSAIC_NATIVE_NIB_STAMP "${CMAKE_CURRENT_BINARY_DIR}/MainMenu-nib.stamp")
add_custom_command(
    OUTPUT "${MOSAIC_NATIVE_NIB_STAMP}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_BUNDLE_DIR:mosaic_native_nib_app>/Contents/Resources"
    COMMAND /usr/bin/xcrun ibtool --compile
        "$<TARGET_BUNDLE_DIR:mosaic_native_nib_app>/Contents/Resources/MainMenu.nib"
        "${CMAKE_CURRENT_SOURCE_DIR}/MainMenu.xib"
    COMMAND "${CMAKE_COMMAND}" -E touch "${MOSAIC_NATIVE_NIB_STAMP}"
    DEPENDS mosaic_native_nib_app "${CMAKE_CURRENT_SOURCE_DIR}/MainMenu.xib"
    COMMENT "Compiling the native Cocoa MainMenu NIB"
    VERBATIM)
add_custom_target(mosaic_native_nib_resources ALL
    DEPENDS "${MOSAIC_NATIVE_NIB_STAMP}")

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_native_nib_host_prepare
        COMMAND mosaic_run --host-appkit --prepare
            "$<TARGET_BUNDLE_DIR:mosaic_native_nib_app>")
    set_tests_properties(app_native_nib_host_prepare PROPERTIES
        PASS_REGULAR_EXPRESSION "\\[forward\\].*AppKit.framework/AppKit;Preparation: READY")

    if(MOSAIC_TEST_NATIVE_UI)
        add_test(NAME app_native_nib_native
            COMMAND "$<TARGET_FILE:mosaic_native_nib_app>")
        set_tests_properties(app_native_nib_native PROPERTIES
            PASS_REGULAR_EXPRESSION "NSMainNibFile loaded the native Cocoa guest interface"
            TIMEOUT 10)

        add_test(NAME app_native_nib_host_execute
            COMMAND mosaic_run --host-appkit --execute
                "$<TARGET_BUNDLE_DIR:mosaic_native_nib_app>")
        set_tests_properties(app_native_nib_host_execute PROPERTIES
            PASS_REGULAR_EXPRESSION "NSMainNibFile loaded the native Cocoa guest interface"
            TIMEOUT 10)
    endif()
endif()
