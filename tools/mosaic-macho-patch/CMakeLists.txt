set(MOSAIC_MACHO_PATCH_SOURCES
    main.mm
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/src/packaging/macho/MosaicMachO.mm)

add_executable(mosaic_macho_patch ${MOSAIC_MACHO_PATCH_SOURCES})
set_target_properties(mosaic_macho_patch PROPERTIES OUTPUT_NAME mosaic-macho-patch)
target_include_directories(mosaic_macho_patch PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/include/packaging/macho)
find_library(MOSAIC_MACHO_PATCH_FOUNDATION_FRAMEWORK Foundation REQUIRED)
target_link_libraries(mosaic_macho_patch PRIVATE
    mosaic_compatibility
    "${MOSAIC_MACHO_PATCH_FOUNDATION_FRAMEWORK}")
set_source_files_properties(${MOSAIC_MACHO_PATCH_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
mosaic_enable_warnings(mosaic_macho_patch)

set(MOSAIC_MACHO_PATH_TEST_SOURCES
    path_rewrite_test.mm
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/src/packaging/macho/MosaicMachO.mm
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/src/packaging/macho/MosaicNativeEmbeddedMachO.mm)
add_executable(mosaic_macho_path_rewrite_test ${MOSAIC_MACHO_PATH_TEST_SOURCES})
target_include_directories(mosaic_macho_path_rewrite_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/include/packaging/macho)
target_link_libraries(mosaic_macho_path_rewrite_test PRIVATE
    mosaic_compatibility
    "${MOSAIC_MACHO_PATCH_FOUNDATION_FRAMEWORK}")
set_source_files_properties(${MOSAIC_MACHO_PATH_TEST_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
if(NOT MSVC)
    # The contract relies on assert() checks; keep them active in release.
    target_compile_options(mosaic_macho_path_rewrite_test PRIVATE -UNDEBUG)
endif()
mosaic_enable_warnings(mosaic_macho_path_rewrite_test)
add_test(NAME macho_guest_loader_path_contracts COMMAND mosaic_macho_path_rewrite_test)
