set(MOSAIC_SIGNER_TEST_SOURCES
    main.mm
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/src/packaging/macho/MosaicMachO.mm
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/src/packaging/signing/MosaicSigner.mm)

add_executable(mosaic_signer_test ${MOSAIC_SIGNER_TEST_SOURCES})
set_target_properties(mosaic_signer_test PROPERTIES OUTPUT_NAME mosaic-signer-test)
target_include_directories(mosaic_signer_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/include/packaging/macho
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/include/packaging/signing)
find_library(MOSAIC_SIGNER_TEST_FOUNDATION_FRAMEWORK Foundation REQUIRED)
find_library(MOSAIC_SIGNER_TEST_SECURITY_FRAMEWORK Security REQUIRED)
find_library(MOSAIC_SIGNER_TEST_COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
target_link_libraries(mosaic_signer_test PRIVATE
    mosaic::compatibility
    "${MOSAIC_SIGNER_TEST_FOUNDATION_FRAMEWORK}"
    "${MOSAIC_SIGNER_TEST_SECURITY_FRAMEWORK}"
    "${MOSAIC_SIGNER_TEST_COREFOUNDATION_FRAMEWORK}")
set_source_files_properties(${MOSAIC_SIGNER_TEST_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
mosaic_enable_warnings(mosaic_signer_test)
