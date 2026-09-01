cmake_minimum_required(VERSION 3.28)

project(Mosaic
    VERSION 0.1.0
    DESCRIPTION "macOS Application Compatibility Runtime for iOS and iPadOS"
    LANGUAGES C CXX OBJC OBJCXX)

# Device Lab intentionally shares one Swift/CryptoKit protocol implementation
# between Compatibility Studio and the real iOS host. Swift is enabled only for
# iOS builds so non-Apple/core builds keep the existing toolchain surface.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    enable_language(Swift)
    set(CMAKE_Swift_LANGUAGE_VERSION 6)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(MosaicModules)

option(MOSAIC_BUILD_DBT   "Build the x86_64 dynamic binary translation backend" OFF)
option(MOSAIC_BUILD_TESTS "Build test targets" ON)
option(MOSAIC_BUILD_HOST_TOOLS "Build host-side Mosaic command-line tools" ON)
option(MOSAIC_BUILD_EXAMPLES "Build example macOS application bundles" ON)
option(MOSAIC_BUILD_XEC_BENCHMARKS "Build the experimental XEC performance harness" OFF)
option(MOSAIC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(MOSAIC_TEST_NATIVE_UI "Run native AppKit tests that require WindowServer" OFF)
option(MOSAIC_ENABLE_EXPERIMENTAL_JIT
    "Build the archived experimental device-JIT coordinator/provider path" OFF)
option(MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC
    "Build the public-Metal dynamic execution prototype" OFF)
option(MOSAIC_ENABLE_EXPERIMENTAL_METAL4_XEC
    "Build the SDK-gated Metal 4 XEC submission backend" OFF)
set(MOSAIC_DEVELOPMENT_TEAM "" CACHE STRING
    "Apple development team used to sign the optional iOS host")

if(MOSAIC_ENABLE_EXPERIMENTAL_METAL4_XEC)
    if(NOT MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC)
        message(FATAL_ERROR
            "MOSAIC_ENABLE_EXPERIMENTAL_METAL4_XEC requires MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC=ON")
    endif()
    if(NOT APPLE)
        message(FATAL_ERROR
            "MOSAIC_ENABLE_EXPERIMENTAL_METAL4_XEC requires an Apple SDK/toolchain")
    endif()
endif()

if(MOSAIC_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(src/core)
add_subdirectory(src/loader)
add_subdirectory(src/routing)
add_subdirectory(src/objc)
add_subdirectory(src/foundation)
add_subdirectory(src/appkit)
add_subdirectory(src/nib)
add_subdirectory(src/vfs)
add_subdirectory(src/store)
add_subdirectory(src/process)
add_subdirectory(src/compatibility)
add_subdirectory(src/diagnostics)
add_subdirectory(src/xpc)
add_subdirectory(src/launchservices)
add_subdirectory(src/input)
add_subdirectory(src/windowserver)
add_subdirectory(src/graphics)
add_subdirectory(src/media)
add_subdirectory(src/exec)
add_subdirectory(src/aot)
if(MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    add_subdirectory(src/mosaicjit)
endif()
if(MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC)
    add_subdirectory(src/gpuexec)
endif()
add_subdirectory(src/runtime)

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_subdirectory(apps/mobile-host)
endif()

if(MOSAIC_BUILD_HOST_TOOLS AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    add_subdirectory(tools/mosaic-run)
    add_subdirectory(tools/mosaic-aot)
    add_subdirectory(tools/mosaic-signer-test)
    add_subdirectory(tools/mosaic-compat)
    add_subdirectory(tools/mosaic-objc-oracle)
endif()

if(MOSAIC_BUILD_XEC_BENCHMARKS)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        message(FATAL_ERROR "MOSAIC_BUILD_XEC_BENCHMARKS currently requires a Darwin/Metal host")
    endif()
    if(NOT MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC)
        message(FATAL_ERROR "MOSAIC_BUILD_XEC_BENCHMARKS requires MOSAIC_ENABLE_EXPERIMENTAL_GPU_EXEC=ON")
    endif()
    add_subdirectory(tools/xec-bench)
endif()

if(MOSAIC_BUILD_EXAMPLES AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    add_subdirectory(examples/foundation)
    add_subdirectory(examples/dylib)
    add_subdirectory(examples/exceptions)
    add_subdirectory(examples/hello)
    add_subdirectory(examples/initializer)
    add_subdirectory(examples/legacy-fixups)
    add_subdirectory(examples/native-cocoa)
    add_subdirectory(examples/native-nib)
    add_subdirectory(examples/objc-class)
    add_subdirectory(examples/terminal)
    add_subdirectory(examples/thread-local)
    add_subdirectory(examples/window)
endif()

if(MOSAIC_BUILD_DBT)
    add_subdirectory(src/dbt)
endif()

if(MOSAIC_BUILD_TESTS)
    add_subdirectory(tests/unit)
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/GraphicsBackendTests.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/IPCCompatibilityTests.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/GPUExecutionTests.cmake")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME plugin_reference_contracts
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/plugin_reference_contract.py")
        add_test(NAME runtime_provider_staging_contracts
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime_provider_staging_contract.py")
        add_test(NAME qt_qpa_bundle_staging_contracts
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/qt_qpa_bundle_staging_contract.py")
    endif()
endif()
