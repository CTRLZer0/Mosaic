mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

# V3 is the selected Apple session. Keep both older implementations in-tree as
# short-lived review references, but never compile more than one public factory.
set_source_files_properties(
    src/MetalExecutionSession.mm
    src/MetalExecutionSessionV2.mm
    PROPERTIES HEADER_FILE_ONLY TRUE)

if(APPLE)
    set_source_files_properties(
        src/MetalStitchCompilerUnavailable.cpp
        PROPERTIES HEADER_FILE_ONLY TRUE)
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSessionV3.mm
        src/MetalStitchCompiler.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    find_library(MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(MOSAIC_GPUEXEC_METAL_FRAMEWORK Metal REQUIRED)
    target_link_libraries(mosaic_gpuexec PUBLIC
        "${MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK}"
        "${MOSAIC_GPUEXEC_METAL_FRAMEWORK}")
else()
    # The module still exposes deterministic unavailable backends on non-Apple
    # hosts, but Objective-C++ Metal implementations and the Apple-only factory
    # bridge must not be compiled.
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSession.mm
        src/MetalExecutionSessionV2.mm
        src/MetalExecutionSessionV3.mm
        src/MetalExecutionSessionV3Factory.cpp
        src/MetalStitchCompiler.mm
        PROPERTIES HEADER_FILE_ONLY TRUE)
endif()
