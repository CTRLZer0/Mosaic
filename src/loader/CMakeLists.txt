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

    add_executable(mosaic_macho_dependency_graph_arm32_test
        tests/macho_dependency_graph_arm32_test.cpp)
    target_link_libraries(mosaic_macho_dependency_graph_arm32_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_macho_dependency_graph_arm32_test)
    add_test(NAME macho_dependency_graph_arm32_contracts
             COMMAND mosaic_macho_dependency_graph_arm32_test)
    set_tests_properties(macho_dependency_graph_arm32_contracts PROPERTIES
        LABELS "loader;legacy32;unit;host")

    add_executable(mosaic_macho32_imports_test
        tests/macho32_imports_test.cpp)
    target_link_libraries(mosaic_macho32_imports_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_macho32_imports_test)
    add_test(NAME macho32_import_discovery_contracts
             COMMAND mosaic_macho32_imports_test)
    set_tests_properties(macho32_import_discovery_contracts PROPERTIES
        LABELS "loader;legacy32;unit;host")

    add_executable(mosaic_macho32_exports_test
        tests/macho32_exports_test.cpp)
    target_link_libraries(mosaic_macho32_exports_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_macho32_exports_test)
    add_test(NAME macho32_export_discovery_contracts
             COMMAND mosaic_macho32_exports_test)
    set_tests_properties(macho32_export_discovery_contracts PROPERTIES
        LABELS "loader;legacy32;unit;host")

    add_executable(mosaic_macho_image_inspector_test
        tests/macho_image_inspector_test.cpp)
    target_link_libraries(mosaic_macho_image_inspector_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_macho_image_inspector_test)
    add_test(NAME macho_image_inspector_contracts
             COMMAND mosaic_macho_image_inspector_test)
    set_tests_properties(macho_image_inspector_contracts PROPERTIES
        LABELS "loader;legacy32;unit;host")

    add_executable(mosaic_shared_cache_loader_test
        tests/shared_cache_loader_test.cpp)
    target_link_libraries(mosaic_shared_cache_loader_test PRIVATE mosaic::loader)
    mosaic_enable_warnings(mosaic_shared_cache_loader_test)
    add_test(NAME shared_cache_loader_contracts
             COMMAND mosaic_shared_cache_loader_test)
    set_tests_properties(shared_cache_loader_contracts PROPERTIES
        LABELS "loader;unit;host")
endif()
