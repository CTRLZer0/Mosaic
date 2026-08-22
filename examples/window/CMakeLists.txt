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
        PASS_REGULAR_EXPRESSION "AppKit guest delegate launched through Mosaic")
endif()
