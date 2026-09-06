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


set(MOSAIC_PROVISIONING_PROFILE_TEST_SOURCES
    profile_test.mm
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/src/packaging/signing/MosaicProvisioningProfile.mm)
add_executable(mosaic_provisioning_profile_test ${MOSAIC_PROVISIONING_PROFILE_TEST_SOURCES})
target_include_directories(mosaic_provisioning_profile_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/mobile-host/include/packaging/signing)
target_link_libraries(mosaic_provisioning_profile_test PRIVATE
    "${MOSAIC_SIGNER_TEST_FOUNDATION_FRAMEWORK}"
    "${MOSAIC_SIGNER_TEST_SECURITY_FRAMEWORK}")
set_source_files_properties(${MOSAIC_PROVISIONING_PROFILE_TEST_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
mosaic_enable_warnings(mosaic_provisioning_profile_test)
if(MOSAIC_BUILD_TESTS)
    add_test(NAME mosaic_provisioning_profile_test COMMAND mosaic_provisioning_profile_test)
    set_tests_properties(mosaic_provisioning_profile_test PROPERTIES LABELS "signing;provisioning")
endif()
