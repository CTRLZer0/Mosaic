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
option(MOSAIC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(MOSAIC_TEST_NATIVE_UI "Run native AppKit tests that require WindowServer" OFF)
option(MOSAIC_ENABLE_EXPERIMENTAL_JIT
    "Build the archived experimental device-JIT coordinator/provider path" OFF)
option(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID
    "Build the experimental Android/APK runtime foundation" OFF)
set(MOSAIC_DEVELOPMENT_TEAM "" CACHE STRING
    "Apple development team used to sign the optional iOS host")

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
if(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID)
    add_subdirectory(src/android)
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

    add_executable(mosaic_guest_window_protocol_test
        tests/unit/guest_window_protocol_test.cpp)
    target_link_libraries(mosaic_guest_window_protocol_test PRIVATE mosaic::core)
    add_test(NAME guest_window_protocol_contracts
        COMMAND mosaic_guest_window_protocol_test)

    add_executable(mosaic_surface_slot_file_test
        tests/unit/surface_slot_file_test.cpp)
    target_link_libraries(mosaic_surface_slot_file_test PRIVATE mosaic::core)
    add_test(NAME surface_slot_file_contracts
        COMMAND mosaic_surface_slot_file_test)

    if(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID)
        add_executable(mosaic_android_apk_package_test tests/unit/android_apk_package_test.cpp)
        target_link_libraries(mosaic_android_apk_package_test PRIVATE mosaic::android)
        add_test(NAME android_apk_package_contracts COMMAND mosaic_android_apk_package_test)

        add_executable(mosaic_android_manifest_test tests/unit/android_manifest_test.cpp)
        target_link_libraries(mosaic_android_manifest_test PRIVATE mosaic::android ZLIB::ZLIB)
        add_test(NAME android_manifest_contracts COMMAND mosaic_android_manifest_test)

        add_executable(mosaic_android_dex_test tests/unit/android_dex_test.cpp)
        target_link_libraries(mosaic_android_dex_test PRIVATE mosaic::android ZLIB::ZLIB)
        add_test(NAME android_dex_contracts COMMAND mosaic_android_dex_test)

        add_executable(mosaic_android_dex_metadata_test
            tests/unit/android_dex_metadata_test.cpp)
        target_link_libraries(mosaic_android_dex_metadata_test PRIVATE mosaic::android ZLIB::ZLIB)
        add_test(NAME android_dex_metadata_contracts
            COMMAND mosaic_android_dex_metadata_test)

        add_executable(mosaic_android_dex_invoke_test
            tests/unit/android_dex_invoke_test.cpp)
        target_link_libraries(mosaic_android_dex_invoke_test PRIVATE mosaic::android)
        add_test(NAME android_dex_invoke_contracts
            COMMAND mosaic_android_dex_invoke_test)

        add_executable(mosaic_android_execution_test
            tests/unit/android_execution_test.cpp)
        target_link_libraries(mosaic_android_execution_test PRIVATE mosaic::android ZLIB::ZLIB)
        add_test(NAME android_execution_contracts
            COMMAND mosaic_android_execution_test)

        add_executable(mosaic_android_execution_ui_test
            tests/unit/android_execution_ui_test.cpp)
        target_link_libraries(mosaic_android_execution_ui_test PRIVATE mosaic::android ZLIB::ZLIB)
        add_test(NAME android_execution_ui_contracts
            COMMAND mosaic_android_execution_ui_test)

        add_executable(mosaic_android_elf_test tests/unit/android_elf_test.cpp)
        target_link_libraries(mosaic_android_elf_test PRIVATE mosaic::android)
        add_test(NAME android_elf_contracts COMMAND mosaic_android_elf_test)

        add_executable(mosaic_android_platform_backend_test
            tests/unit/android_platform_backend_test.cpp)
        target_link_libraries(mosaic_android_platform_backend_test PRIVATE mosaic::android)
        add_test(NAME android_platform_backend_contracts
            COMMAND mosaic_android_platform_backend_test)

        add_executable(mosaic_android_activity_window_test
            tests/unit/android_activity_window_test.cpp)
        target_link_libraries(mosaic_android_activity_window_test PRIVATE mosaic::android)
        add_test(NAME android_activity_window_contracts
            COMMAND mosaic_android_activity_window_test)

        add_executable(mosaic_android_runtime_session_test
            tests/unit/android_runtime_session_test.cpp)
        target_link_libraries(mosaic_android_runtime_session_test PRIVATE mosaic::android)
        add_test(NAME android_runtime_session_contracts
            COMMAND mosaic_android_runtime_session_test)
    endif()
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/GraphicsBackendTests.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/IPCCompatibilityTests.cmake")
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