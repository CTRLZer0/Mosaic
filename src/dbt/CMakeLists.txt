mosaic_add_module(mosaic_dbt DEPS core loader aot codegen exec)

if(MOSAIC_BUILD_HOST_TOOLS AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    add_executable(mosaic-x86-aot tools/mosaic-x86-aot.cpp)
    target_link_libraries(mosaic-x86-aot PRIVATE mosaic::dbt)
    mosaic_enable_warnings(mosaic-x86-aot)
endif()

if(MOSAIC_BUILD_TESTS)
    add_executable(mosaic_x86_translation_test tests/x86_translation_test.cpp)
    target_link_libraries(mosaic_x86_translation_test PRIVATE mosaic::dbt)
    mosaic_enable_warnings(mosaic_x86_translation_test)
    add_test(NAME x86_translation_contracts COMMAND mosaic_x86_translation_test)
endif()
