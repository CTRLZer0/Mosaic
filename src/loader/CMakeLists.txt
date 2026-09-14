mosaic_add_module(mosaic_loader DEPS core platform)

if(MOSAIC_BUILD_TESTS)
    add_executable(mosaic_macho_code_discovery_test
        tests/macho_code_discovery_test.cpp)
    target_link_libraries(mosaic_macho_code_discovery_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_macho_code_discovery_test)
    add_test(NAME macho_code_discovery_contracts
             COMMAND mosaic_macho_code_discovery_test)

    add_executable(mosaic_macho_graph_symbol_resolver_test
        tests/macho_graph_symbol_resolver_test.cpp)
    target_link_libraries(mosaic_macho_graph_symbol_resolver_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_macho_graph_symbol_resolver_test)
    add_test(NAME macho_graph_symbol_resolver_contracts
             COMMAND mosaic_macho_graph_symbol_resolver_test)

    add_executable(mosaic_macho32_imports_test
        tests/macho32_imports_test.cpp)
    target_link_libraries(mosaic_macho32_imports_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_macho32_imports_test)
    add_test(NAME macho32_import_discovery_contracts
             COMMAND mosaic_macho32_imports_test)
endif()
