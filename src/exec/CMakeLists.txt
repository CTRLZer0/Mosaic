mosaic_add_module(mosaic_exec DEPS core loader platform codegen)

# Device JIT is not part of Mosaic's supported execution path. Keep the
# implementation available only for explicit research builds while preserving
# the provider interfaces/enums for compatibility with older diagnostics and
# profile data.
if(NOT MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    get_target_property(_mosaic_exec_sources mosaic_exec SOURCES)
    list(FILTER _mosaic_exec_sources EXCLUDE REGEX ".*/DebugJITProvider\\.cpp$")
    set_property(TARGET mosaic_exec PROPERTY SOURCES "${_mosaic_exec_sources}")
endif()

target_compile_definitions(mosaic_exec PUBLIC
    MOSAIC_ENABLE_EXPERIMENTAL_JIT=$<BOOL:${MOSAIC_ENABLE_EXPERIMENTAL_JIT}>
    MOSAIC_ENABLE_ARM64_DBT=$<BOOL:${MOSAIC_ENABLE_ARM64_DBT}>)

if(MOSAIC_ENABLE_ARM64_DBT)
    target_link_libraries(mosaic_exec PRIVATE dynarmic)
endif()

if(APPLE AND MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    find_library(MOSAIC_EXEC_SECURITY_LIBRARY Security REQUIRED)
    target_link_libraries(mosaic_exec PUBLIC "${MOSAIC_EXEC_SECURITY_LIBRARY}")
endif()

if(MOSAIC_BUILD_TESTS)
    add_executable(mosaic_execution_capability_service_test
        tests/execution_capability_service_test.cpp)
    target_link_libraries(mosaic_execution_capability_service_test PRIVATE mosaic::exec)
    mosaic_enable_warnings(mosaic_execution_capability_service_test)
    add_test(NAME execution_capability_service_contracts
             COMMAND mosaic_execution_capability_service_test)

    add_executable(mosaic_translated_bridge_abi_test
        tests/translated_bridge_abi_test.cpp)
    target_link_libraries(mosaic_translated_bridge_abi_test PRIVATE mosaic::exec)
    mosaic_enable_warnings(mosaic_translated_bridge_abi_test)
    add_test(NAME translated_bridge_abi_contracts
             COMMAND mosaic_translated_bridge_abi_test)

    add_executable(mosaic_guest_address_space_test
        tests/guest_address_space_test.cpp)
    target_link_libraries(mosaic_guest_address_space_test PRIVATE mosaic::exec)
    mosaic_enable_warnings(mosaic_guest_address_space_test)
    add_test(NAME guest_address_space_contracts
             COMMAND mosaic_guest_address_space_test)

    add_executable(mosaic_host_call_bridge_concurrency_test
        tests/host_call_bridge_concurrency_test.cpp)
    target_link_libraries(mosaic_host_call_bridge_concurrency_test PRIVATE mosaic::exec)
    mosaic_enable_warnings(mosaic_host_call_bridge_concurrency_test)
    add_test(NAME host_call_bridge_concurrency_contracts
             COMMAND mosaic_host_call_bridge_concurrency_test)
    set_tests_properties(host_call_bridge_concurrency_contracts PROPERTIES
        LABELS "security;exec;concurrency;host")

    # Runs encoding contracts everywhere and, with the translator built, a
    # real ARM64e sequence through Dynarmic.
    add_executable(mosaic_pointer_authentication_test tests/pointer_authentication_test.cpp)
    target_link_libraries(mosaic_pointer_authentication_test PRIVATE mosaic::exec)
    mosaic_enable_warnings(mosaic_pointer_authentication_test)
    add_test(NAME pointer_authentication_contracts COMMAND mosaic_pointer_authentication_test)
    set_tests_properties(pointer_authentication_contracts PROPERTIES
        LABELS "exec;loader;compatibility;host;unit")

    if(MOSAIC_ENABLE_ARM64_DBT)
        add_executable(mosaic_dynarmic_a64_smoke_test
            tests/dynarmic_a64_smoke_test.cpp)
        target_link_libraries(mosaic_dynarmic_a64_smoke_test PRIVATE mosaic::exec)
        mosaic_enable_warnings(mosaic_dynarmic_a64_smoke_test)
        add_test(NAME dynarmic_a64_smoke COMMAND mosaic_dynarmic_a64_smoke_test)
        set_tests_properties(dynarmic_a64_smoke PROPERTIES LABELS "exec;desktop")

        add_executable(mosaic_dynarmic_a64_dynamic_map_test
            tests/dynarmic_a64_dynamic_map_test.cpp)
        target_link_libraries(mosaic_dynarmic_a64_dynamic_map_test PRIVATE mosaic::exec)
        mosaic_enable_warnings(mosaic_dynarmic_a64_dynamic_map_test)
        add_test(NAME dynarmic_a64_dynamic_map_contracts
                 COMMAND mosaic_dynarmic_a64_dynamic_map_test)
        set_tests_properties(dynarmic_a64_dynamic_map_contracts PROPERTIES
            LABELS "security;exec;desktop")
    endif()
endif()
