add_executable(mosaic_xec_integration_test
    "${CMAKE_CURRENT_LIST_DIR}/xec_integration_test.cpp")
target_link_libraries(mosaic_xec_integration_test PRIVATE mosaic::xec)
add_test(NAME xec_external_integration_contracts COMMAND mosaic_xec_integration_test)
