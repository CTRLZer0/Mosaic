if(MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC)
    add_executable(mosaic_xec_cpu_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_cpu_test.cpp")
    target_link_libraries(mosaic_xec_cpu_test PRIVATE mosaic::exec)
    add_test(NAME xec_cpu_contracts COMMAND mosaic_xec_cpu_test)

    add_executable(mosaic_xec_profiler_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_profiler_test.cpp")
    target_link_libraries(mosaic_xec_profiler_test PRIVATE mosaic::exec)
    add_test(NAME xec_profiler_contracts COMMAND mosaic_xec_profiler_test)

    add_executable(mosaic_xec_translation_cache_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_translation_cache_test.cpp")
    target_link_libraries(mosaic_xec_translation_cache_test PRIVATE mosaic::exec)
    add_test(NAME xec_translation_cache_contracts COMMAND mosaic_xec_translation_cache_test)

    add_executable(mosaic_xec_dataflow_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_dataflow_test.cpp")
    target_link_libraries(mosaic_xec_dataflow_test PRIVATE mosaic::exec)
    add_test(NAME xec_dataflow_contracts COMMAND mosaic_xec_dataflow_test)

    add_executable(mosaic_xec_register_usage_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_register_usage_test.cpp")
    target_link_libraries(mosaic_xec_register_usage_test PRIVATE mosaic::exec)
    add_test(NAME xec_register_usage_contracts COMMAND mosaic_xec_register_usage_test)

    add_executable(mosaic_xec_liveness_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_liveness_test.cpp")
    target_link_libraries(mosaic_xec_liveness_test PRIVATE mosaic::exec)
    add_test(NAME xec_liveness_contracts COMMAND mosaic_xec_liveness_test)

    add_executable(mosaic_xec_batch_geometry_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_batch_geometry_test.cpp")
    target_link_libraries(mosaic_xec_batch_geometry_test PRIVATE mosaic::exec)
    add_test(NAME xec_batch_geometry_contracts COMMAND mosaic_xec_batch_geometry_test)

    add_executable(mosaic_xec_in_flight_ownership_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_in_flight_ownership_test.cpp")
    target_link_libraries(mosaic_xec_in_flight_ownership_test PRIVATE mosaic::exec)
    add_test(NAME xec_in_flight_ownership_contracts COMMAND mosaic_xec_in_flight_ownership_test)

    add_executable(mosaic_xec_hot_block_admission_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_hot_block_admission_test.cpp")
    target_link_libraries(mosaic_xec_hot_block_admission_test PRIVATE mosaic::exec)
    add_test(NAME xec_hot_block_admission_contracts COMMAND mosaic_xec_hot_block_admission_test)

    add_executable(mosaic_xec_trace_planner_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_trace_planner_test.cpp")
    target_link_libraries(mosaic_xec_trace_planner_test PRIVATE mosaic::exec)
    add_test(NAME xec_trace_planner_contracts COMMAND mosaic_xec_trace_planner_test)

    add_executable(mosaic_xec_trace_profiler_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_trace_profiler_test.cpp")
    target_link_libraries(mosaic_xec_trace_profiler_test PRIVATE mosaic::exec)
    add_test(NAME xec_trace_profiler_contracts COMMAND mosaic_xec_trace_profiler_test)

    add_executable(mosaic_xec_trace_materializer_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_trace_materializer_test.cpp")
    target_link_libraries(mosaic_xec_trace_materializer_test PRIVATE mosaic::exec)
    add_test(NAME xec_trace_materializer_contracts COMMAND mosaic_xec_trace_materializer_test)

    add_executable(mosaic_xec_memory_footprint_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_memory_footprint_test.cpp")
    target_link_libraries(mosaic_xec_memory_footprint_test PRIVATE mosaic::exec)
    add_test(NAME xec_memory_footprint_contracts COMMAND mosaic_xec_memory_footprint_test)

    add_executable(mosaic_xec_memory_hazard_tracker_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_memory_hazard_tracker_test.cpp")
    target_link_libraries(mosaic_xec_memory_hazard_tracker_test PRIVATE mosaic::exec)
    add_test(NAME xec_memory_hazard_tracker_contracts COMMAND mosaic_xec_memory_hazard_tracker_test)

    add_executable(mosaic_xec_stitch_plan_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_stitch_plan_test.cpp")
    target_link_libraries(mosaic_xec_stitch_plan_test PRIVATE mosaic::exec)
    add_test(NAME xec_stitch_plan_contracts COMMAND mosaic_xec_stitch_plan_test)

    add_executable(mosaic_xec_virtual_jit_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_virtual_jit_test.cpp")
    target_link_libraries(mosaic_xec_virtual_jit_test PRIVATE mosaic::exec)
    add_test(NAME xec_virtual_jit_contracts COMMAND mosaic_xec_virtual_jit_test)

    add_executable(mosaic_xec_jit_bridge_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_jit_bridge_test.cpp")
    target_link_libraries(mosaic_xec_jit_bridge_test PRIVATE mosaic::exec)
    add_test(NAME xec_jit_bridge_contracts COMMAND mosaic_xec_jit_bridge_test)

    add_executable(mosaic_xec_arm64_gateway_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_arm64_gateway_test.cpp")
    target_link_libraries(mosaic_xec_arm64_gateway_test PRIVATE mosaic::exec)
    add_test(NAME xec_arm64_gateway_contracts COMMAND mosaic_xec_arm64_gateway_test)

    add_executable(mosaic_xec_adaptive_cost_model_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_adaptive_cost_model_test.cpp")
    target_link_libraries(mosaic_xec_adaptive_cost_model_test PRIVATE mosaic::exec)
    add_test(NAME xec_adaptive_cost_model_contracts COMMAND mosaic_xec_adaptive_cost_model_test)

    add_executable(mosaic_xec_multi_metal_cost_model_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_multi_metal_cost_model_test.cpp")
    target_link_libraries(mosaic_xec_multi_metal_cost_model_test PRIVATE mosaic::exec)
    add_test(NAME xec_multi_metal_cost_model_contracts COMMAND mosaic_xec_multi_metal_cost_model_test)

    add_executable(mosaic_xec_adaptive_scheduler_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_adaptive_scheduler_test.cpp")
    target_link_libraries(mosaic_xec_adaptive_scheduler_test PRIVATE mosaic::exec)
    add_test(NAME xec_adaptive_scheduler_contracts COMMAND mosaic_xec_adaptive_scheduler_test)

    add_executable(mosaic_xec_adaptive_metal_bridge_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_adaptive_metal_bridge_test.cpp")
    target_link_libraries(mosaic_xec_adaptive_metal_bridge_test PRIVATE mosaic::gpuexec)
    add_test(NAME xec_adaptive_metal_bridge_contracts COMMAND mosaic_xec_adaptive_metal_bridge_test)

    add_executable(mosaic_xec_metal4_submission_runtime_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_metal4_submission_runtime_test.cpp")
    target_link_libraries(mosaic_xec_metal4_submission_runtime_test PRIVATE mosaic::gpuexec)
    add_test(NAME xec_metal4_submission_runtime_contracts COMMAND mosaic_xec_metal4_submission_runtime_test)

    add_executable(mosaic_dynamic_execution_intent_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/dynamic_execution_intent_test.cpp")
    target_link_libraries(mosaic_dynamic_execution_intent_test PRIVATE mosaic::process)
    add_test(NAME dynamic_execution_intent_contracts COMMAND mosaic_dynamic_execution_intent_test)

    add_executable(mosaic_xec_metal_hot_block_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_metal_hot_block_test.cpp")
    target_link_libraries(mosaic_xec_metal_hot_block_test PRIVATE mosaic::gpuexec)
    add_test(NAME xec_metal_hot_block_contracts COMMAND mosaic_xec_metal_hot_block_test)

    add_executable(mosaic_xec_metal_stitch_compiler_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_metal_stitch_compiler_test.cpp")
    target_link_libraries(mosaic_xec_metal_stitch_compiler_test PRIVATE mosaic::gpuexec)
    add_test(NAME xec_metal_stitch_compiler_contracts COMMAND mosaic_xec_metal_stitch_compiler_test)

    add_executable(mosaic_xec_metal_stitch_eviction_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_metal_stitch_eviction_test.cpp")
    target_link_libraries(mosaic_xec_metal_stitch_eviction_test PRIVATE mosaic::gpuexec)
    add_test(NAME xec_metal_stitch_eviction_contracts COMMAND mosaic_xec_metal_stitch_eviction_test)

    add_executable(mosaic_xec_metal_session_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/xec_metal_session_test.cpp")
    target_link_libraries(mosaic_xec_metal_session_test PRIVATE mosaic::gpuexec)
    add_test(NAME xec_metal_session_contracts COMMAND mosaic_xec_metal_session_test)
endif()
