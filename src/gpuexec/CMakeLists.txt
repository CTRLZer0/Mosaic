mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

# MetalExecutionSessionV2.mm is a staged replacement under review. Keep it in
# the tree for focused review without compiling two createGPUExecutionSession
# definitions into the same archive. The switch happens atomically once the V2
# Objective-C++ contract is reviewed.
set_source_files_properties(
    src/MetalExecutionSessionV2.mm
    PROPERTIES HEADER_FILE_ONLY TRUE)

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
