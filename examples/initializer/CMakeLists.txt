set(MOSAIC_INITIALIZER_EXECUTABLE MosaicInitializer)
configure_file(Info.plist.in MosaicInitializer-Info.plist @ONLY)

add_executable(mosaic_initializer_app MACOSX_BUNDLE main.cpp)
set_target_properties(mosaic_initializer_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_INITIALIZER_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicInitializer-Info.plist")
mosaic_enable_warnings(mosaic_initializer_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_initializer_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_initializer_app>"
            initializer-argument)
    set_tests_properties(app_initializer_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "Mach-O terminator ran after guest main;global destructor ran after guest main;Initializers: 2;Terminators:  1")
endif()
