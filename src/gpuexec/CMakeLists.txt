mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

if(APPLE)
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSession.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    find_library(MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(MOSAIC_GPUEXEC_METAL_FRAMEWORK Metal REQUIRED)
    target_link_libraries(mosaic_gpuexec PUBLIC
        "${MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK}"
        "${MOSAIC_GPUEXEC_METAL_FRAMEWORK}")
else()
    # The module still exposes deterministic unavailable backends on non-Apple
    # hosts, but Objective-C++ Metal implementations must not be compiled.
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSession.mm
        PROPERTIES HEADER_FILE_ONLY TRUE)
endif()
