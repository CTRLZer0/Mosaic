# IPC/service-contract tests are kept in a separate include so the virtual IPC
# work does not contend with feature PRs that append to tests/unit/CMakeLists.txt.

add_executable(mosaic_service_contract_test
    "${CMAKE_CURRENT_LIST_DIR}/service_contract_test.cpp")
target_link_libraries(mosaic_service_contract_test PRIVATE mosaic::compatibility)
add_test(NAME service_contract_contracts COMMAND mosaic_service_contract_test)

add_executable(mosaic_service_support_pack_test
    "${CMAKE_CURRENT_LIST_DIR}/service_support_pack_test.cpp")
target_link_libraries(mosaic_service_support_pack_test PRIVATE mosaic::compatibility)
add_test(NAME service_support_pack_contracts COMMAND mosaic_service_support_pack_test)

if(APPLE)
    add_executable(mosaic_xpc_virtual_namespace_test
        "${CMAKE_CURRENT_LIST_DIR}/xpc_virtual_namespace_test.cpp")
    target_link_libraries(mosaic_xpc_virtual_namespace_test PRIVATE mosaic::xpc)
    add_test(NAME xpc_virtual_namespace_contracts COMMAND mosaic_xpc_virtual_namespace_test)

    add_executable(mosaic_service_contract_bridge_test
        "${CMAKE_CURRENT_LIST_DIR}/service_contract_bridge_test.cpp")
    target_link_libraries(mosaic_service_contract_bridge_test PRIVATE mosaic::runtime)
    add_test(NAME service_contract_bridge_contracts COMMAND mosaic_service_contract_bridge_test)
endif()
