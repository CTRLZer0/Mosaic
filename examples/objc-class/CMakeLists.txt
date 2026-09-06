set(MOSAIC_OBJC_CLASS_EXECUTABLE MosaicObjectiveCClass)
configure_file(Info.plist.in MosaicObjectiveCClass-Info.plist @ONLY)

add_executable(mosaic_objc_class_app MACOSX_BUNDLE main.m)
set_target_properties(mosaic_objc_class_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_OBJC_CLASS_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/MosaicObjectiveCClass-Info.plist")
find_library(MOSAIC_OBJC_CLASS_FOUNDATION_FRAMEWORK Foundation REQUIRED)
target_link_libraries(mosaic_objc_class_app
    PRIVATE "${MOSAIC_OBJC_CLASS_FOUNDATION_FRAMEWORK}")
mosaic_enable_warnings(mosaic_objc_class_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_objc_class_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_objc_class_app>")
    set_tests_properties(app_objc_class_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "Objective-C guest class returned 42"
        LABELS "objc;runtime;regression;host-e2e")

    add_test(NAME app_objc_load_methods
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_objc_class_app>")
    set_tests_properties(app_objc_load_methods PROPERTIES
        PASS_REGULAR_EXPRESSION "ObjC [+]load:  3"
        LABELS "objc;runtime;regression;host-e2e")
endif()
