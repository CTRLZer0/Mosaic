mosaic_add_module(mosaic_aot DEPS core loader exec process)

if(MOSAIC_BUILD_TESTS)
    add_executable(mosaic_aot_dependency_manifest_test
        tests/aot_dependency_manifest_test.cpp)
    target_link_libraries(mosaic_aot_dependency_manifest_test PRIVATE mosaic::aot)
    mosaic_enable_warnings(mosaic_aot_dependency_manifest_test)
    add_test(NAME aot_dependency_manifest_contracts
             COMMAND mosaic_aot_dependency_manifest_test)
endif()
