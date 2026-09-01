mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

# Keep the previous persistent-session implementation as a short-lived review
# reference while V2 receives physical-device validation. Only one file may
# define createGPUExecutionSession in the archive.
set_source_files_properties(
    src/MetalExecutionSession.mm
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
        src/MetalStitchCompiler.mm
        PROPERTIES HEADER_FILE_ONLY TRUE)
endif()
