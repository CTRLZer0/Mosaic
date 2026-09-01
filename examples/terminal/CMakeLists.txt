set(MOSAIC_TERMINAL_EXECUTABLE Terminal)
configure_file(Info.plist.in Terminal-Info.plist @ONLY)

add_executable(mosaic_terminal_app MACOSX_BUNDLE main.mm)
set_target_properties(mosaic_terminal_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_TERMINAL_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/Terminal-Info.plist")
find_library(MOSAIC_TERMINAL_APPKIT_FRAMEWORK AppKit REQUIRED)
target_link_libraries(mosaic_terminal_app
    PRIVATE "${MOSAIC_TERMINAL_APPKIT_FRAMEWORK}")
mosaic_enable_warnings(mosaic_terminal_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_terminal_host_prepare
        COMMAND mosaic_run --host-appkit --prepare
            "$<TARGET_BUNDLE_DIR:mosaic_terminal_app>")
    set_tests_properties(app_terminal_host_prepare PROPERTIES
        PASS_REGULAR_EXPRESSION "\\[forward\\].*AppKit.framework/AppKit;Preparation: READY")

    if(MOSAIC_TEST_NATIVE_UI)
        add_test(NAME app_terminal_host_execute
            COMMAND ${CMAKE_COMMAND} -E env MOSAIC_TERMINAL_AUTOTEST=1
                mosaic_run --host-appkit --execute
                    "$<TARGET_BUNDLE_DIR:mosaic_terminal_app>")
        set_tests_properties(app_terminal_host_execute PROPERTIES
            PASS_REGULAR_EXPRESSION "Mosaic Terminal autotest completed"
            TIMEOUT 10)
    endif()
endif()
