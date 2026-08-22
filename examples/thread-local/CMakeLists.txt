set(MOSAIC_THREAD_LOCAL_EXECUTABLE MosaicThreadLocal)
configure_file(Info.plist.in MosaicThreadLocal-Info.plist @ONLY)

add_executable(mosaic_thread_local_app MACOSX_BUNDLE main.cpp)
set_target_properties(mosaic_thread_local_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_THREAD_LOCAL_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/MosaicThreadLocal-Info.plist")
mosaic_enable_warnings(mosaic_thread_local_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_thread_local_native COMMAND mosaic_thread_local_app)
    set_tests_properties(app_thread_local_native PROPERTIES
        PASS_REGULAR_EXPRESSION "Thread-local guest storage is isolated")

    add_test(NAME app_thread_local_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_thread_local_app>")
    set_tests_properties(app_thread_local_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "Thread-local guest storage is isolated;TLV images:   1")
endif()
