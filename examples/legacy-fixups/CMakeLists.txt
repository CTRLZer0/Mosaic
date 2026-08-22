set(MOSAIC_LEGACY_FIXUPS_EXECUTABLE MosaicLegacyFixups)
configure_file(Info.plist.in MosaicLegacyFixups-Info.plist @ONLY)

add_executable(mosaic_legacy_fixups_app MACOSX_BUNDLE main.c)
set_target_properties(mosaic_legacy_fixups_app PROPERTIES
    OUTPUT_NAME "${MOSAIC_LEGACY_FIXUPS_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST
        "${CMAKE_CURRENT_BINARY_DIR}/MosaicLegacyFixups-Info.plist")
target_link_options(mosaic_legacy_fixups_app PRIVATE "LINKER:-no_fixup_chains")
mosaic_enable_warnings(mosaic_legacy_fixups_app)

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
