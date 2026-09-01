mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

# V3 is the selected classic-Metal Apple session. Keep older implementations
# in-tree as review references but never compile more than one public session
# factory. Metal 4 is additive: when the SDK declares it, both submission models
# are compiled into the same XEC module and runtime policy chooses between them.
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

    set(MOSAIC_METAL4_SDK_INTERFACES_AVAILABLE FALSE)
    if(MOSAIC_ENABLE_EXPERIMENTAL_METAL4_XEC)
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
    endif()

    if(MOSAIC_METAL4_SDK_INTERFACES_AVAILABLE)
        set_source_files_properties(
            src/Metal4SubmissionRuntimeUnavailable.cpp
            PROPERTIES HEADER_FILE_ONLY TRUE)
        set_source_files_properties(
            src/Metal4SubmissionRuntime.mm
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
        target_compile_definitions(mosaic_gpuexec PUBLIC MOSAIC_HAS_METAL4_XEC=1)
        message(STATUS "Mosaic XEC: building classic Metal and Metal 4 backends together")
    else()
        set_source_files_properties(
            src/Metal4SubmissionRuntime.mm
            PROPERTIES HEADER_FILE_ONLY TRUE)
        target_compile_definitions(mosaic_gpuexec PUBLIC MOSAIC_HAS_METAL4_XEC=0)
        if(MOSAIC_ENABLE_EXPERIMENTAL_METAL4_XEC)
            message(STATUS
                "Mosaic XEC: active SDK does not declare Metal 4; keeping classic Metal backend")
        endif()
    endif()

    find_library(MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK Foundation REQUIRED)
    find_library(MOSAIC_GPUEXEC_METAL_FRAMEWORK Metal REQUIRED)
    target_link_libraries(mosaic_gpuexec PUBLIC
        "${MOSAIC_GPUEXEC_FOUNDATION_FRAMEWORK}"
        "${MOSAIC_GPUEXEC_METAL_FRAMEWORK}")
else()
    # The module still exposes deterministic unavailable backends on non-Apple
    # hosts, but Objective-C++ Metal implementations and Apple-only factories
    # must never enter those builds.
    set_source_files_properties(
        src/MetalExecutionEngine.mm
        src/MetalExecutionSession.mm
        src/MetalExecutionSessionV2.mm
        src/MetalExecutionSessionV3.mm
        src/MetalExecutionSessionV3Factory.cpp
        src/MetalStitchCompiler.mm
        src/Metal4SubmissionRuntime.mm
        PROPERTIES HEADER_FILE_ONLY TRUE)
    target_compile_definitions(mosaic_gpuexec PUBLIC MOSAIC_HAS_METAL4_XEC=0)
endif()
