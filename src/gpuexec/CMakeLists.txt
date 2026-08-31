mosaic_add_module(mosaic_gpuexec DEPS core graphics)

if(APPLE)
    set_source_files_properties(src/MetalExecutionEngine.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    find_library(MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(MOSAIC_GPUEXEC_METAL_FRAMEWORK Metal REQUIRED)
    target_link_libraries(mosaic_gpuexec PUBLIC
        "${MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK}"
        "${MOSAIC_GPUEXEC_METAL_FRAMEWORK}")
endif()
