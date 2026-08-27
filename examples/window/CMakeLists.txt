set(MOSAIC_WINDOW_EXECUTABLE MosaicWindow)
configure_file(Info.plist.in MosaicWindow-Info.plist @ONLY)

add_executable(mosaic_window_app MACOSX_BUNDLE main.mm)
set_target_properties(mosaic_window_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_WINDOW_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicWindow-Info.plist")
find_library(MOSAIC_APPKIT_FRAMEWORK AppKit REQUIRED)
target_link_libraries(mosaic_window_app PRIVATE "${MOSAIC_APPKIT_FRAMEWORK}")
mosaic_enable_warnings(mosaic_window_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_window_preflight
        COMMAND mosaic_run "$<TARGET_BUNDLE_DIR:mosaic_window_app>")
    set_tests_properties(app_window_preflight PROPERTIES
        PASS_REGULAR_EXPRESSION "Preflight:   READY")

    add_test(NAME app_window_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_window_app>")
    set_tests_properties(app_window_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "AppKit guest button dispatched its target/action;AppKit guest delegate launched through Mosaic"
        ENVIRONMENT "MOSAIC_WINDOW_AUTO_CLOSE=1")

    add_test(NAME app_window_host_appkit_prepare
        COMMAND mosaic_run --host-appkit --prepare
            "$<TARGET_BUNDLE_DIR:mosaic_window_app>")
    set_tests_properties(app_window_host_appkit_prepare PROPERTIES
        PASS_REGULAR_EXPRESSION "\\[forward\\].*AppKit.framework/AppKit;Preparation: READY")

    if(MOSAIC_TEST_NATIVE_UI)
        add_test(NAME app_window_host_appkit_execute
            COMMAND mosaic_run --host-appkit --execute
                "$<TARGET_BUNDLE_DIR:mosaic_window_app>")
        set_tests_properties(app_window_host_appkit_execute PROPERTIES
            PASS_REGULAR_EXPRESSION "AppKit guest button dispatched its target/action;AppKit guest delegate launched through Mosaic;Execution:  EXITED \\(0\\)"
            ENVIRONMENT "MOSAIC_WINDOW_AUTO_CLOSE=1"
            TIMEOUT 10)
    endif()
endif()
