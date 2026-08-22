set(MOSAIC_FOUNDATION_EXECUTABLE MosaicFoundation)
configure_file(Info.plist.in MosaicFoundation-Info.plist @ONLY)

add_executable(mosaic_foundation_app MACOSX_BUNDLE main.m GuestResource.txt)
set_source_files_properties(GuestResource.txt PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources)
set_target_properties(mosaic_foundation_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_FOUNDATION_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicFoundation-Info.plist")
find_library(MOSAIC_FOUNDATION_FRAMEWORK Foundation REQUIRED)
target_link_libraries(mosaic_foundation_app PRIVATE "${MOSAIC_FOUNDATION_FRAMEWORK}")
mosaic_enable_warnings(mosaic_foundation_app)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_foundation_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_foundation_app>"
            guest-argument)
    set_tests_properties(app_foundation_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "Foundation guest ran inside Mosaic;resource from guest bundle;Foundation process arguments match guest argv")
endif()
