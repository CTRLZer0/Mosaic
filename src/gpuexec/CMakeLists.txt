mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

# Keep previous/replacement session implementations as review references. Only
# the selected implementation may define createGPUExecutionSession in the
# archive; V3 remains HEADER_FILE_ONLY until its ObjC++ review is complete.
set_source_files_properties(
    src/MetalExecutionSession.mm
    src/MetalExecutionSessionV3.mm
    PROPERTIES HEADER_FILE_ONLY TRUE)

if(APPLE)
    set_source_files_properties(
        src/MetalStitchCompilerUnavailable.cpp
        PROPERTIES HEADER_FILE_ONLY TRUE)
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSessionV2.mm
        src/MetalStitchCompiler.mm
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
        src/MetalExecutionSessionV2.mm
        src/MetalExecutionSessionV3.mm
        src/MetalStitchCompiler.mm
        PROPERTIES HEADER_FILE_ONLY TRUE)
endif()
