if(MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC)
    add_executable(mosaic_gpu_execution_engine_test
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/gpu_execution_engine_test.cpp")
    target_link_libraries(mosaic_gpu_execution_engine_test PRIVATE mosaic::gpuexec)
    add_test(NAME gpu_execution_engine_contracts COMMAND mosaic_gpu_execution_engine_test)
endif()
