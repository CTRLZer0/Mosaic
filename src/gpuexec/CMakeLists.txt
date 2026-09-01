mosaic_add_module(mosaic_gpuexec DEPS core graphics exec)

# When MosaicXEC is external, this module is intentionally only the Mosaic host
# adapter. All GPU execution, capability discovery, Metal code generation,
# submission and stitching implementations come from mosaicxec::metal. External
# headers are ordered first so Mosaic's historical fallback declarations cannot
# shadow newer standalone APIs (for example XECWorkloadKey routing).
if(MOSAIC_USE_EXTERNAL_XEC)
    get_target_property(_mosaic_gpuexec_sources mosaic_gpuexec SOURCES)
    list(FILTER _mosaic_gpuexec_sources EXCLUDE REGEX
        ".*/(GPUExecutionEngine|Metal.*|XECAdaptiveMetalBridge)\\.(cpp|mm)$")
    set_property(TARGET mosaic_gpuexec PROPERTY SOURCES "${_mosaic_gpuexec_sources}")
    target_include_directories(mosaic_gpuexec BEFORE PUBLIC
        "$<TARGET_PROPERTY:mosaicxec::metal,INTERFACE_INCLUDE_DIRECTORIES>")
    target_link_libraries(mosaic_gpuexec PUBLIC mosaicxec::metal)
    return()
endif()

# Local fallback retained only for historical/research builds of PR #35. The
# standalone MosaicXEC repository is the active implementation source of truth.
if(APPLE)
    set_source_files_properties(
        src/MetalStitchCompilerUnavailable.cpp
        PROPERTIES HEADER_FILE_ONLY TRUE)
    set_source_files_properties(
        src/MetalExecutionCapabilities.mm
        src/MetalExecutionSessionV3.mm
        src/MetalStitchCompiler.mm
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
        src/MetalExecutionCapabilities.mm
        src/MetalExecutionSessionV3.mm
        src/MetalExecutionSessionV3Factory.cpp
        src/MetalStitchCompiler.mm
        src/Metal4SubmissionRuntime.mm
        PROPERTIES HEADER_FILE_ONLY TRUE)
    target_compile_definitions(mosaic_gpuexec PUBLIC MOSAIC_HAS_METAL4_XEC=0)
endif()
