mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

# V3 is the selected classic-Metal Apple session. Older implementations stay in
# tree only as review references. Metal 4 is additive: if the active Apple SDK
# declares its official interfaces, both submission models are compiled into the
# same module and runtime policy decides which one to use per workload.
set_source_files_properties(
    src/MetalExecutionSession.mm
    src/MetalExecutionSessionV2.mm
    PROPERTIES HEADER_FILE_ONLY TRUE)

if(APPLE)
    set_source_files_properties(
        src/MetalStitchCompilerUnavailable.cpp
        src/MetalRuntimeCapabilitiesUnavailable.cpp
        PROPERTIES HEADER_FILE_ONLY TRUE)
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSessionV3.mm
        src/MetalStitchCompiler.mm
        src/MetalRuntimeCapabilities.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

    include(CheckOBJCXXSourceCompiles)
    set(_mosaic_saved_try_compile_target_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    check_objcxx_source_compiles([=[
#import <Metal/Metal.h>
int main(void) {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTL4CommandQueue> queue = [device newMTL4CommandQueue];
    id<MTL4CommandAllocator> allocator = [device newCommandAllocator];
    id<MTL4CommandBuffer> buffer = [device newCommandBuffer];
    [buffer beginCommandBufferWithAllocator:allocator];
    [buffer endCommandBuffer];
    id<MTL4CommandBuffer> buffers[] = { buffer };
    [queue commit:buffers count:1];
    return queue == nil;
}
]=] MOSAIC_METAL4_SDK_INTERFACES_AVAILABLE)
    if(_mosaic_saved_try_compile_target_type)
        set(CMAKE_TRY_COMPILE_TARGET_TYPE "${_mosaic_saved_try_compile_target_type}")
    else()
        unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
    endif()

    if(MOSAIC_METAL4_SDK_INTERFACES_AVAILABLE)
        set_source_files_properties(
            src/Metal4SubmissionRuntimeUnavailable.cpp
            PROPERTIES HEADER_FILE_ONLY TRUE)
        set_source_files_properties(
            src/Metal4SubmissionRuntime.mm
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_compile_definitions(mosaic_gpuexec PUBLIC MOSAIC_HAS_METAL4_XEC=1)
        message(STATUS "Mosaic XEC: classic Metal + Metal 4 compiled together")
    else()
        set_source_files_properties(
            src/Metal4SubmissionRuntime.mm
            PROPERTIES HEADER_FILE_ONLY TRUE)
        target_compile_definitions(mosaic_gpuexec PUBLIC MOSAIC_HAS_METAL4_XEC=0)
        message(STATUS "Mosaic XEC: active SDK has no Metal 4 declarations; classic Metal remains enabled")
    endif()

    find_library(MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(MOSAIC_GPUEXEC_METAL_FRAMEWORK Metal REQUIRED)
    target_link_libraries(mosaic_gpuexec PUBLIC
        "${MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK}"
        "${MOSAIC_GPUEXEC_METAL_FRAMEWORK}")
else()
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSession.mm
        src/MetalExecutionSessionV2.mm
        src/MetalExecutionSessionV3.mm
        src/MetalExecutionSessionV3Factory.cpp
        src/MetalStitchCompiler.mm
        src/Metal4SubmissionRuntime.mm
        src/MetalRuntimeCapabilities.mm
        PROPERTIES HEADER_FILE_ONLY TRUE)
    target_compile_definitions(mosaic_gpuexec PUBLIC MOSAIC_HAS_METAL4_XEC=0)
endif()
