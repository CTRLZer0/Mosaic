if(NOT MOSAIC_BUILD_LEGACY32)
    return()
endif()

add_executable(mosaic_legacy32_memory_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_memory_test.cpp")
target_link_libraries(mosaic_legacy32_memory_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_memory_contracts COMMAND mosaic_legacy32_memory_test)

add_executable(mosaic_legacy32_commpage_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_commpage_test.cpp")
target_link_libraries(mosaic_legacy32_commpage_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_commpage_contracts COMMAND mosaic_legacy32_commpage_test)

add_executable(mosaic_legacy32_process_bootstrap_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_process_bootstrap_test.cpp")
target_link_libraries(mosaic_legacy32_process_bootstrap_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_process_bootstrap_contracts COMMAND mosaic_legacy32_process_bootstrap_test)

add_executable(mosaic_legacy32_syscall_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_syscall_test.cpp")
target_link_libraries(mosaic_legacy32_syscall_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_syscall_contracts COMMAND mosaic_legacy32_syscall_test)

add_executable(mosaic_legacy32_dyld_rebase_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_dyld_rebase_test.cpp")
target_link_libraries(mosaic_legacy32_dyld_rebase_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_dyld_rebase_contracts COMMAND mosaic_legacy32_dyld_rebase_test)

add_executable(mosaic_legacy32_dyld_bind_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_dyld_bind_test.cpp")
target_link_libraries(mosaic_legacy32_dyld_bind_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_dyld_bind_contracts COMMAND mosaic_legacy32_dyld_bind_test)

add_executable(mosaic_legacy32_dyld_path_resolver_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_dyld_path_resolver_test.cpp")
target_link_libraries(mosaic_legacy32_dyld_path_resolver_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_dyld_path_resolver_contracts COMMAND mosaic_legacy32_dyld_path_resolver_test)

add_executable(mosaic_legacy32_dyld_dependency_graph_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_dyld_dependency_graph_test.cpp")
target_link_libraries(mosaic_legacy32_dyld_dependency_graph_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_dyld_dependency_graph_contracts COMMAND mosaic_legacy32_dyld_dependency_graph_test)

add_executable(mosaic_legacy32_dyld_graph_symbol_resolver_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_dyld_graph_symbol_resolver_test.cpp")
target_link_libraries(mosaic_legacy32_dyld_graph_symbol_resolver_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_dyld_graph_symbol_resolver_contracts COMMAND mosaic_legacy32_dyld_graph_symbol_resolver_test)

add_executable(mosaic_legacy32_dyld_image_set_loader_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_dyld_image_set_loader_test.cpp")
target_link_libraries(mosaic_legacy32_dyld_image_set_loader_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_dyld_image_set_loader_contracts COMMAND mosaic_legacy32_dyld_image_set_loader_test)

add_executable(mosaic_macho32_inspector_test "${CMAKE_CURRENT_LIST_DIR}/macho32_inspector_test.cpp")
target_link_libraries(mosaic_macho32_inspector_test PRIVATE mosaic::loader)
add_test(NAME macho32_inspector_contracts COMMAND mosaic_macho32_inspector_test)

add_executable(mosaic_legacy32_objc_bridge_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_objc_bridge_test.cpp")
target_link_libraries(mosaic_legacy32_objc_bridge_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_objc_bridge_contracts COMMAND mosaic_legacy32_objc_bridge_test)

add_executable(mosaic_legacy32_objc_metadata_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_objc_metadata_test.cpp")
target_link_libraries(mosaic_legacy32_objc_metadata_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_objc_metadata_contracts COMMAND mosaic_legacy32_objc_metadata_test)

add_executable(mosaic_legacy32_slid_seed_discovery_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_slid_seed_discovery_test.cpp")
target_link_libraries(mosaic_legacy32_slid_seed_discovery_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_slid_seed_discovery_contracts COMMAND mosaic_legacy32_slid_seed_discovery_test)

add_executable(mosaic_legacy32_aot32_image_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_aot32_image_test.cpp")
target_link_libraries(mosaic_legacy32_aot32_image_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_aot32_image_contracts COMMAND mosaic_legacy32_aot32_image_test)

add_executable(mosaic_legacy32_carrier_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_carrier_test.cpp")
target_link_libraries(mosaic_legacy32_carrier_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_carrier_contracts COMMAND mosaic_legacy32_carrier_test)

add_executable(mosaic_legacy32_artifact_cache_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_artifact_cache_test.cpp")
target_link_libraries(mosaic_legacy32_artifact_cache_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_artifact_cache_contracts COMMAND mosaic_legacy32_artifact_cache_test)

add_executable(mosaic_legacy32_diagnostics_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_diagnostics_test.cpp")
target_link_libraries(mosaic_legacy32_diagnostics_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_diagnostics_contracts COMMAND mosaic_legacy32_diagnostics_test)

add_executable(mosaic_legacy32_decoder_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_decoder_test.cpp")
target_link_libraries(mosaic_legacy32_decoder_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_decoder_contracts COMMAND mosaic_legacy32_decoder_test)

add_executable(mosaic_legacy32_block_decoder_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_block_decoder_test.cpp")
target_link_libraries(mosaic_legacy32_block_decoder_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_block_decoder_contracts COMMAND mosaic_legacy32_block_decoder_test)

add_executable(mosaic_legacy32_aarch64_encoder_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_aarch64_encoder_test.cpp")
target_link_libraries(mosaic_legacy32_aarch64_encoder_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_aarch64_encoder_contracts COMMAND mosaic_legacy32_aarch64_encoder_test)

add_executable(mosaic_legacy32_aarch64_emitter_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_aarch64_emitter_test.cpp")
target_link_libraries(mosaic_legacy32_aarch64_emitter_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_aarch64_emitter_contracts COMMAND mosaic_legacy32_aarch64_emitter_test)

add_executable(mosaic_legacy32_graph_builder_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_graph_builder_test.cpp")
target_link_libraries(mosaic_legacy32_graph_builder_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_graph_builder_contracts COMMAND mosaic_legacy32_graph_builder_test)

add_executable(mosaic_legacy32_linker_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_linker_test.cpp")
target_link_libraries(mosaic_legacy32_linker_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_linker_contracts COMMAND mosaic_legacy32_linker_test)

add_executable(mosaic_legacy32_compiler_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_compiler_test.cpp")
target_link_libraries(mosaic_legacy32_compiler_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_compiler_contracts COMMAND mosaic_legacy32_compiler_test)

add_executable(mosaic_legacy32_compiler_imageset_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_compiler_imageset_test.cpp")
target_link_libraries(mosaic_legacy32_compiler_imageset_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_compiler_imageset_contracts COMMAND mosaic_legacy32_compiler_imageset_test)

add_executable(mosaic_legacy32_runtime_dispatcher_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_runtime_dispatcher_test.cpp")
target_link_libraries(mosaic_legacy32_runtime_dispatcher_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_runtime_dispatcher_contracts COMMAND mosaic_legacy32_runtime_dispatcher_test)

add_executable(mosaic_legacy32_executor_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_executor_test.cpp")
target_link_libraries(mosaic_legacy32_executor_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_executor_contracts COMMAND mosaic_legacy32_executor_test)

add_executable(mosaic_legacy32_compiler_forms_test "${CMAKE_CURRENT_LIST_DIR}/legacy32_compiler_forms_test.cpp")
target_link_libraries(mosaic_legacy32_compiler_forms_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_compiler_forms_contracts COMMAND mosaic_legacy32_compiler_forms_test)

add_executable(mosaic_legacy32_c_abi_catalog_test legacy32_c_abi_catalog_test.cpp)
target_link_libraries(mosaic_legacy32_c_abi_catalog_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_c_abi_catalog_contracts COMMAND mosaic_legacy32_c_abi_catalog_test)

add_executable(mosaic_legacy32_platform_runtime_test legacy32_platform_runtime_test.cpp)
target_link_libraries(mosaic_legacy32_platform_runtime_test PRIVATE mosaic::legacy32)
add_test(NAME legacy32_platform_runtime_contracts COMMAND mosaic_legacy32_platform_runtime_test)
if(MOSAIC_ENABLE_LEGACY32_DBT)
    add_executable(mosaic_legacy32_dynarmic_a32_test legacy32_dynarmic_a32_test.cpp)
    target_link_libraries(mosaic_legacy32_dynarmic_a32_test PRIVATE mosaic::legacy32)
    add_test(NAME legacy32_dynarmic_a32_contracts COMMAND mosaic_legacy32_dynarmic_a32_test)

    add_executable(mosaic_legacy32_application_runner_test legacy32_application_runner_test.cpp)
    target_link_libraries(mosaic_legacy32_application_runner_test PRIVATE mosaic::legacy32)
    add_test(NAME legacy32_application_runner_contracts COMMAND mosaic_legacy32_application_runner_test)
endif()

# These contracts intentionally exercise state-changing operations through
# assert(). Release/RelWithDebInfo builds define NDEBUG globally, which would
# otherwise compile the operations out and turn the tests into false positives.
set(_mosaic_legacy32_contract_targets
    mosaic_legacy32_memory_test
    mosaic_legacy32_commpage_test
    mosaic_legacy32_process_bootstrap_test
    mosaic_legacy32_syscall_test
    mosaic_legacy32_dyld_rebase_test
    mosaic_legacy32_dyld_bind_test
    mosaic_legacy32_dyld_path_resolver_test
    mosaic_legacy32_dyld_dependency_graph_test
    mosaic_legacy32_dyld_graph_symbol_resolver_test
    mosaic_legacy32_dyld_image_set_loader_test
    mosaic_macho32_inspector_test
    mosaic_legacy32_objc_bridge_test
    mosaic_legacy32_objc_metadata_test
    mosaic_legacy32_slid_seed_discovery_test
    mosaic_legacy32_aot32_image_test
    mosaic_legacy32_carrier_test
    mosaic_legacy32_artifact_cache_test
    mosaic_legacy32_diagnostics_test
    mosaic_legacy32_decoder_test
    mosaic_legacy32_block_decoder_test
    mosaic_legacy32_aarch64_encoder_test
    mosaic_legacy32_aarch64_emitter_test
    mosaic_legacy32_graph_builder_test
    mosaic_legacy32_linker_test
    mosaic_legacy32_compiler_test
    mosaic_legacy32_compiler_imageset_test
    mosaic_legacy32_runtime_dispatcher_test
    mosaic_legacy32_executor_test
    mosaic_legacy32_compiler_forms_test
    mosaic_legacy32_c_abi_catalog_test
    mosaic_legacy32_platform_runtime_test)
if(MOSAIC_ENABLE_LEGACY32_DBT)
    list(APPEND _mosaic_legacy32_contract_targets
        mosaic_legacy32_dynarmic_a32_test
        mosaic_legacy32_application_runner_test)
endif()
foreach(_target IN LISTS _mosaic_legacy32_contract_targets)
    if(MSVC)
        target_compile_options(${_target} PRIVATE /UNDEBUG)
    else()
        target_compile_options(${_target} PRIVATE -UNDEBUG)
    endif()
endforeach()
unset(_mosaic_legacy32_contract_targets)
