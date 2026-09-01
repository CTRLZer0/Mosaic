mosaic_add_module(mosaic_loader DEPS core)

if(MOSAIC_BUILD_TESTS)
    add_executable(mosaic_loader_sha256_test
        "${PROJECT_SOURCE_DIR}/tests/unit/sha256_test.cpp")
    target_link_libraries(mosaic_loader_sha256_test PRIVATE mosaic::loader)
    add_test(NAME loader_sha256_contracts COMMAND mosaic_loader_sha256_test)
endif()
