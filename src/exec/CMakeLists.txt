mosaic_add_module(mosaic_exec DEPS core loader)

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
    MOSAIC_ENABLE_EXPERIMENTAL_JIT=$<BOOL:${MOSAIC_ENABLE_EXPERIMENTAL_JIT}>)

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
endif()
