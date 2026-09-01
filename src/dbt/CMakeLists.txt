# The translated runtime is intentionally a separate product from the AOT
# compiler. iOS runners link only this target: no decoder, code generator or
# compiler translation unit is reachable after guest launch.
set(MOSAIC_TRANSLATED_RUNTIME_SOURCES
    src/DarwinX86Runtime.cpp
    src/TranslatedAOTValidation.cpp
    src/TranslatedBridgeTable.cpp
    src/TranslatedDispatcher.cpp
    src/TranslatedExecutionSession.cpp
    src/TranslatedRuntimeC.cpp
    src/TranslationProfile.cpp)

add_library(mosaic_translated_runtime STATIC ${MOSAIC_TRANSLATED_RUNTIME_SOURCES})
add_library(mosaic::translated_runtime ALIAS mosaic_translated_runtime)
target_include_directories(mosaic_translated_runtime PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(mosaic_translated_runtime PUBLIC
    mosaic::core
    mosaic::loader
    mosaic::exec)
target_compile_definitions(mosaic_translated_runtime PUBLIC
    MOSAIC_TRANSLATED_RUNTIME_AOT_ONLY=1)
mosaic_enable_warnings(mosaic_translated_runtime)

# Pre-launch compiler/packager. This target owns every source capable of
# decoding x86 or emitting AArch64 and is never linked into the runner slots.
set(MOSAIC_DBT_COMPILER_SOURCES
    src/DarwinX86BridgeABI.cpp
    src/TranslatedAOT.cpp
    src/TranslatedAOTGraphCarrier.cpp
    src/TranslatedAOTGraphPreparation.cpp
    src/TranslatedAOTLayout.cpp
    src/TranslatedAOTMapping.cpp
    src/TranslatedAOTPreparation.cpp
    src/TranslatedMachOCarrier.cpp
    src/TranslationEngine.cpp
    src/X86Addressing.cpp
    src/X86AOTCompiler.cpp
    src/X86AOTDependencyCompiler.cpp
    src/X86_64Decoder.cpp)

add_library(mosaic_dbt STATIC ${MOSAIC_DBT_COMPILER_SOURCES})
add_library(mosaic::dbt ALIAS mosaic_dbt)
target_include_directories(mosaic_dbt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(mosaic_dbt PUBLIC
    mosaic::translated_runtime
    mosaic::aot
    mosaic::codegen)
mosaic_enable_warnings(mosaic_dbt)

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

    add_executable(mosaic_x86_alu_test tests/x86_alu_test.cpp)
    target_link_libraries(mosaic_x86_alu_test PRIVATE mosaic::dbt)
    mosaic_enable_warnings(mosaic_x86_alu_test)
    add_test(NAME x86_integer_alu_contracts COMMAND mosaic_x86_alu_test)

    add_executable(mosaic_x86_compiler_glue_test tests/x86_compiler_glue_test.cpp)
    target_link_libraries(mosaic_x86_compiler_glue_test PRIVATE mosaic::dbt)
    mosaic_enable_warnings(mosaic_x86_compiler_glue_test)
    add_test(NAME x86_compiler_glue_contracts COMMAND mosaic_x86_compiler_glue_test)

    add_executable(mosaic_x86_width_test tests/x86_width_test.cpp)
    target_link_libraries(mosaic_x86_width_test PRIVATE mosaic::dbt)
    mosaic_enable_warnings(mosaic_x86_width_test)
    add_test(NAME x86_operand_width_contracts COMMAND mosaic_x86_width_test)

    add_executable(mosaic_translated_external_target_test
        tests/translated_external_target_test.cpp)
    target_link_libraries(mosaic_translated_external_target_test
        PRIVATE mosaic::translated_runtime)
    mosaic_enable_warnings(mosaic_translated_external_target_test)
    add_test(NAME translated_external_target_contracts
             COMMAND mosaic_translated_external_target_test)

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME translated_aot_only_contract
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_SOURCE_DIR}/scripts/verify_translated_aot_contract.py"
                --root "${CMAKE_SOURCE_DIR}")
    endif()
endif()
