set(MOSAIC_LEGACY_FIXUPS_EXECUTABLE MosaicLegacyFixups)
configure_file(Info.plist.in MosaicLegacyFixups-Info.plist @ONLY)

add_library(mosaic_legacy_guest SHARED guest.c)
set_target_properties(mosaic_legacy_guest PROPERTIES
    OUTPUT_NAME MosaicLegacyGuest
    MACOSX_RPATH ON)
target_link_options(mosaic_legacy_guest PRIVATE "LINKER:-no_fixup_chains")
mosaic_enable_warnings(mosaic_legacy_guest)

add_executable(mosaic_legacy_fixups_app MACOSX_BUNDLE main.c)
set_target_properties(mosaic_legacy_fixups_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_LEGACY_FIXUPS_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/MosaicLegacyFixups-Info.plist"
    BUILD_RPATH "@executable_path/../Frameworks")
target_link_options(mosaic_legacy_fixups_app PRIVATE "LINKER:-no_fixup_chains")
target_link_libraries(mosaic_legacy_fixups_app PRIVATE mosaic_legacy_guest)
mosaic_enable_warnings(mosaic_legacy_fixups_app)

add_custom_command(TARGET mosaic_legacy_fixups_app POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_BUNDLE_DIR:mosaic_legacy_fixups_app>/Contents/Frameworks"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:mosaic_legacy_guest>"
        "$<TARGET_BUNDLE_DIR:mosaic_legacy_fixups_app>/Contents/Frameworks/$<TARGET_FILE_NAME:mosaic_legacy_guest>"
    VERBATIM)

if(MOSAIC_BUILD_TESTS AND TARGET mosaic_run)
    add_test(NAME app_legacy_fixups_native COMMAND mosaic_legacy_fixups_app)
    set_tests_properties(app_legacy_fixups_native PROPERTIES
        PASS_REGULAR_EXPRESSION "Legacy dyld fixups executed inside Mosaic")

    add_test(NAME app_legacy_fixups_prepare
        COMMAND mosaic_run --prepare "$<TARGET_BUNDLE_DIR:mosaic_legacy_fixups_app>")
    set_tests_properties(app_legacy_fixups_prepare PROPERTIES
        PASS_REGULAR_EXPRESSION "Preparation: READY")

    add_test(NAME app_legacy_fixups_execute
        COMMAND mosaic_run --execute "$<TARGET_BUNDLE_DIR:mosaic_legacy_fixups_app>")
    set_tests_properties(app_legacy_fixups_execute PROPERTIES
        PASS_REGULAR_EXPRESSION "Legacy dyld fixups executed inside Mosaic")
endif()
