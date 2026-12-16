cmake_minimum_required(VERSION 3.28)

project(Mosaic
    VERSION 0.1.0
    DESCRIPTION "macOS Application Compatibility Runtime"
    LANGUAGES C CXX)

# Device Lab intentionally shares one Swift/CryptoKit protocol implementation
# between Compatibility Studio and the real iOS host. Swift is enabled only for
# iOS builds so non-Apple/core builds keep the existing toolchain surface.
if(APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    enable_language(Swift)
    set(CMAKE_Swift_LANGUAGE_VERSION 6)
endif()

# Mac Catalyst is reported by CMake as a Darwin/Apple build rather than as
# CMAKE_SYSTEM_NAME=iOS. Detect the actual target personality from
# TargetConditionals so shared runtime modules can select UIKit/iOSSupport
# without conflating Catalyst with iPhone/iPad device builds.
if(APPLE)
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles(
        "#include <TargetConditionals.h>\n#if !TARGET_OS_MACCATALYST\n#error not Mac Catalyst\n#endif\nint main() { return 0; }"
        MOSAIC_TARGET_MACCATALYST)
else()
    set(MOSAIC_TARGET_MACCATALYST OFF)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(MosaicModules)
include(MosaicTesting)

option(MOSAIC_BUILD_DBT
    "Build the external MosaicX86-64 translation backend from third_party" OFF)
if(WIN32 AND (CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64" OR CMAKE_GENERATOR_PLATFORM STREQUAL "x64"))
    set(_mosaic_arm64_dbt_default ON)
else()
    set(_mosaic_arm64_dbt_default OFF)
endif()
option(MOSAIC_ENABLE_ARM64_DBT
    "Execute AArch64 guests through Dynarmic on x86-64 desktop hosts" ${_mosaic_arm64_dbt_default})
set(MOSAIC_DYNARMIC_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dynarmic" CACHE PATH
    "Pinned Dynarmic source checkout for AArch64 guest execution")
set(MOSAIC_DYNARMIC_BOOST_ROOT "" CACHE PATH
    "Optional Boost headers root used by the Dynarmic subproject")
set(MOSAIC_LIBOBJC2_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libobjc2" CACHE PATH
    "CTRLZer0 libobjc2 source checkout used by the Windows Objective-C runtime bridge")
set(MOSAIC_TOOLCHAIN_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/MosaicToolchain" CACHE PATH
    "Pinned MosaicToolchain checkout providing the Dependency/Compatibility Engine")

# The vendored ANGLE headers are the source of truth for the guest graphics entry
# point signatures the Android runtime defers.
set(MOSAIC_ANGLE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ANGLE/include"
    CACHE PATH "ANGLE public headers used to derive Android graphics entry points")
option(MOSAIC_BUILD_TESTS "Build test targets" ON)
option(MOSAIC_BUILD_HOST_TOOLS "Build host-side Mosaic command-line tools" ON)
option(MOSAIC_BUILD_EXAMPLES "Build example macOS application bundles" ON)
set(_mosaic_legacy32_default OFF)
if(APPLE OR WIN32)
    find_package(ZLIB QUIET)
    find_package(SQLite3 QUIET)
    if(ZLIB_FOUND AND SQLite3_FOUND)
        set(_mosaic_legacy32_default ON)
    elseif(WIN32)
        message(STATUS
            "Legacy32 disabled by default: zlib and sqlite3 were not found. "
            "Install them (for example: vcpkg install zlib:x64-windows sqlite3:x64-windows) "
            "or pass -DMOSAIC_BUILD_LEGACY32=ON to require them.")
    endif()
endif()
option(MOSAIC_BUILD_LEGACY32
    "Build the ARMv7/ARMv7s Legacy32 compatibility runtime" ${_mosaic_legacy32_default})
unset(_mosaic_legacy32_default)
if(MOSAIC_BUILD_LEGACY32 AND (WIN32 OR (APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")))
    set(_mosaic_legacy32_dbt_default ON)
else()
    set(_mosaic_legacy32_dbt_default OFF)
endif()
option(MOSAIC_ENABLE_LEGACY32_DBT
    "Execute ARMv7/ARMv7s guests through the shared Dynarmic backend" ${_mosaic_legacy32_dbt_default})
unset(_mosaic_legacy32_dbt_default)
option(MOSAIC_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(MOSAIC_TEST_NATIVE_UI "Run native AppKit tests that require WindowServer" OFF)
option(MOSAIC_ENABLE_EXPERIMENTAL_JIT
    "Build the archived experimental device-JIT coordinator/provider path" OFF)
option(MOSAIC_ENABLE_STIKJIT
    "Embed the StikJIT runner activation framework in the iOS host" ON)
option(MOSAIC_ENABLE_SWIFTTERM
    "Build and link the SwiftTerm terminal runtime" ON)
option(MOSAIC_BUILD_QT_QPA_FACADES
    "Build and embed the native Qt QPA facade matrix" ON)
option(MOSAIC_ENABLE_XEC
    "Enable the external MosaicXEC execution backend contract" OFF)
option(MOSAIC_ENABLE_XEC_METAL
    "Enable MosaicXEC's optional Metal execution target" ${APPLE})
option(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID
    "Build the experimental external MosaicAndroid runtime" OFF)
if((WIN32 OR (UNIX AND NOT APPLE)) AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/apps/desktop-host/CMakeLists.txt")
    option(MOSAIC_DESKTOP_HOST "Build the SDL3 desktop host for Windows/Linux" ON)
else()
    option(MOSAIC_DESKTOP_HOST "Build the SDL3 desktop host for Windows/Linux" OFF)
endif()
set(MOSAIC_XEC_SOURCE_DIR "" CACHE PATH
    "Optional MosaicXEC source checkout; empty uses third_party/MosaicXEC when present or find_package(MosaicXEC CONFIG)")
set(MOSAIC_ANDROID_SOURCE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/MosaicAndroid" CACHE PATH
    "MosaicAndroid source checkout; defaults to the pinned private third-party submodule")
set(MOSAIC_DEVELOPMENT_TEAM "" CACHE STRING
    "Apple development team used to sign the optional iOS host")

# FastCi compiler/link cache. AUTO keeps ordinary builds unchanged when the
# tool is absent and accelerates them as soon as fastci is on PATH.
set(MOSAIC_USE_FASTCI "AUTO" CACHE STRING
    "Enable the FastCi compiler cache (AUTO, ON or OFF)")
set_property(CACHE MOSAIC_USE_FASTCI PROPERTY STRINGS AUTO ON OFF)
set(MOSAIC_FASTCI_EXECUTABLE "" CACHE FILEPATH
    "Explicit path to the fastci executable; empty uses PATH or FASTCI")
set(MOSAIC_FASTCI_CACHE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.fastci-cache" CACHE PATH
    "FastCi local CAS/statcache directory (shared by all build trees)")
set(MOSAIC_FASTCI_VERIFY_INPUTS "sample" CACHE STRING
    "FastCi statcache verification mode (fast, sample or strict)")
set_property(CACHE MOSAIC_FASTCI_VERIFY_INPUTS PROPERTY STRINGS fast sample strict)
set(MOSAIC_FASTCI_REMOTE_CACHE "" CACHE STRING
    "Optional FastCi Remote CAS URL (http://, https:// or file://)")
option(MOSAIC_FASTCI_REMOTE_READ_ONLY
    "Use the FastCi Remote CAS in read-only mode (recommended for PR builds)" OFF)
option(MOSAIC_FASTCI_LINK_CACHE
    "Cache linker steps through FastCi on GCC/Clang toolchains" ON)
option(MOSAIC_FASTCI_PP_CACHE
    "Allow FastCi to cache compilations with macro-computed includes" OFF)
include(MosaicFastCi)
mosaic_configure_fastci()

if(MOSAIC_ENABLE_XEC)
    include(MosaicXECDependency)
    mosaic_resolve_xec_dependency()
endif()

if(MOSAIC_BUILD_TESTS)
    enable_testing()
endif()

if(MSVC)
    add_link_options(/GUARD:NO)
endif()

# Windows host builds use the POSIX compatibility headers that ship with the
# platform module (unistd.h, pwd.h, grp.h, sys/*, ...). Keep them available to
# every target so host tools and contract tests do not each have to depend on
# the full platform library just to include a header.
if(WIN32)
    include_directories("${CMAKE_CURRENT_SOURCE_DIR}/src/platform/include/compat-win")
endif()

add_subdirectory(src/platform)
add_subdirectory(src/core)
add_subdirectory(src/codegen)
add_subdirectory(src/loader)
add_subdirectory(src/routing)
if(WIN32)
    if(NOT EXISTS "${MOSAIC_LIBOBJC2_SOURCE_DIR}/msvc/mosaic/CMakeLists.txt")
        message(FATAL_ERROR
            "CTRLZer0 libobjc2 is missing at ${MOSAIC_LIBOBJC2_SOURCE_DIR}. "
            "Initialize third_party/libobjc2 before configuring the Windows runtime.")
    endif()
    # libobjc2 owns its own contract suite. Mosaic validates this integration
    # through src/objc, so do not inherit the parent BUILD_TESTING value.
    set(BUILD_TESTING OFF)
    add_subdirectory(
        "${MOSAIC_LIBOBJC2_SOURCE_DIR}/msvc/mosaic"
        "${CMAKE_CURRENT_BINARY_DIR}/third_party/libobjc2"
        EXCLUDE_FROM_ALL)
    unset(BUILD_TESTING)
endif()
add_subdirectory(src/objc)
add_subdirectory(src/foundation)
add_subdirectory(src/appkit)
add_subdirectory(src/nib)
add_subdirectory(src/vfs)
if(MOSAIC_ENABLE_ARM64_DBT OR MOSAIC_ENABLE_LEGACY32_DBT)
    if(NOT EXISTS "${MOSAIC_DYNARMIC_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "Dynarmic source is missing at ${MOSAIC_DYNARMIC_SOURCE_DIR}")
    endif()
    if(MOSAIC_DYNARMIC_BOOST_ROOT)
        set(Boost_INCLUDE_DIR "${MOSAIC_DYNARMIC_BOOST_ROOT}" CACHE PATH "" FORCE)
    endif()
    # Developer checkouts keep Boost under .deps (ignored by git). Use it when
    # the caller did not provide an explicit Boost root so Dynarmic configure
    # works on a fresh Windows tree.
    if(NOT BOOST_ROOT AND NOT DEFINED ENV{BOOST_ROOT})
        file(GLOB _mosaic_local_boost_dirs
            LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/.deps/boost_*")
        if(_mosaic_local_boost_dirs)
            list(SORT _mosaic_local_boost_dirs COMPARE NATURAL ORDER DESCENDING)
            list(GET _mosaic_local_boost_dirs 0 _mosaic_local_boost_root)
            if(EXISTS "${_mosaic_local_boost_root}/boost/version.hpp")
                set(BOOST_ROOT "${_mosaic_local_boost_root}" CACHE PATH
                    "Boost headers used by the Dynarmic subproject")
            endif()
        endif()
        unset(_mosaic_local_boost_dirs)
        unset(_mosaic_local_boost_root)
    endif()
    set(_mosaic_dynarmic_frontends)
    if(MOSAIC_ENABLE_LEGACY32_DBT)
        list(APPEND _mosaic_dynarmic_frontends A32)
    endif()
    if(MOSAIC_ENABLE_ARM64_DBT)
        list(APPEND _mosaic_dynarmic_frontends A64)
    endif()
    list(JOIN _mosaic_dynarmic_frontends ";" _mosaic_dynarmic_frontends_value)
    set(DYNARMIC_FRONTENDS "${_mosaic_dynarmic_frontends_value}" CACHE STRING "" FORCE)
    unset(_mosaic_dynarmic_frontends)
    unset(_mosaic_dynarmic_frontends_value)
    set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
    set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
    set(DYNARMIC_USE_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
    set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
    add_subdirectory("${MOSAIC_DYNARMIC_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/third_party/dynarmic" EXCLUDE_FROM_ALL)
endif()

if(MOSAIC_BUILD_LEGACY32)
    add_subdirectory(src/legacy32)
endif()
add_subdirectory(src/packaging)
add_subdirectory(src/store)
add_subdirectory(src/process)
add_subdirectory(src/installer)
if(NOT EXISTS "${MOSAIC_TOOLCHAIN_SOURCE_DIR}/src/dependency/CMakeLists.txt")
    message(FATAL_ERROR "MosaicToolchain Dependency Engine is missing at ${MOSAIC_TOOLCHAIN_SOURCE_DIR}")
endif()
add_subdirectory("${MOSAIC_TOOLCHAIN_SOURCE_DIR}/src/dependency"
    "${CMAKE_CURRENT_BINARY_DIR}/src/dependency-engine")
if(MOSAIC_BUILD_LEGACY32 AND TARGET mosaic_legacy32)
    target_link_libraries(mosaic_legacy32 PUBLIC Mosaic::DependencyEngine)
endif()
if(NOT EXISTS "${MOSAIC_TOOLCHAIN_SOURCE_DIR}/src/compatibility/CMakeLists.txt")
    message(FATAL_ERROR
        "MosaicToolchain is missing at ${MOSAIC_TOOLCHAIN_SOURCE_DIR}. "
        "Run: git submodule update --init third_party/MosaicToolchain")
endif()
add_subdirectory("${MOSAIC_TOOLCHAIN_SOURCE_DIR}/src/compatibility"
    "${CMAKE_CURRENT_BINARY_DIR}/src/compatibility")
add_subdirectory(src/diagnostics)
add_subdirectory(src/xpc)
add_subdirectory(src/launchservices)
add_subdirectory(src/input)
add_subdirectory(src/windowserver)
add_subdirectory(src/graphics)
add_subdirectory(src/media)
add_subdirectory(src/exec)
if(MOSAIC_ENABLE_XEC)
    add_subdirectory(src/xec)
endif()
add_subdirectory(src/aot)
if(MOSAIC_ENABLE_EXPERIMENTAL_JIT)
    add_subdirectory(src/mosaicjit)
endif()
if(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID)
    # The external module also discovers zlib internally, but its imported target
    # is directory-scoped. Mosaic-owned integration tests are declared later in
    # the parent scope, so publish the dependency here as well.
    find_package(ZLIB REQUIRED)
    get_filename_component(_mosaic_android_source
        "${MOSAIC_ANDROID_SOURCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(NOT EXISTS "${_mosaic_android_source}/CMakeLists.txt")
        message(FATAL_ERROR
            "MosaicAndroid external source is missing at '${_mosaic_android_source}'. "
            "Initialize third_party/MosaicAndroid or set MOSAIC_ANDROID_SOURCE_DIR to a local checkout.")
    endif()

    # Mosaic owns integration tests. The external repository contributes only
    # the Android runtime target and consumes Mosaic's already-created host
    # contracts at the same build insertion point used by the original PR.
    set(MOSAIC_ANDROID_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(
        "${_mosaic_android_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/third_party/MosaicAndroid"
        EXCLUDE_FROM_ALL)
    if(NOT TARGET mosaic::android)
        message(FATAL_ERROR
            "MosaicAndroid was added but did not export the mosaic::android target")
    endif()
endif()
add_subdirectory(src/runtime)

# x86-64 translation is owned by CTRLZer0/MosaicX86-64. Mosaic keeps only the
# reusable host contracts consumed by that frontend and builds the pinned
# third-party checkout in-tree when requested.
if(MOSAIC_BUILD_DBT)
    set(MOSAIC_X86_SOURCE_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/MosaicX86-64")
    if(NOT EXISTS "${MOSAIC_X86_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR
            "MosaicX86-64 third-party source is missing. Run: git submodule update --init third_party/MosaicX86-64")
    endif()
    add_subdirectory("${MOSAIC_X86_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/third_party/MosaicX86-64" EXCLUDE_FROM_ALL)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    add_subdirectory(apps/mobile-host)
endif()

if(MOSAIC_DESKTOP_HOST)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/apps/desktop-host/CMakeLists.txt")
        add_subdirectory(apps/desktop-host)
    else()
        message(WARNING
            "MOSAIC_DESKTOP_HOST is ON but apps/desktop-host is not present; "
            "skipping the SDL3 desktop host")
    endif()
endif()

if(MOSAIC_BUILD_HOST_TOOLS)
    if(WIN32 OR UNIX)
        add_subdirectory(tools/mosaic-run)
        add_subdirectory(tools/mosaic-install)
        add_subdirectory("${MOSAIC_TOOLCHAIN_SOURCE_DIR}/tools/mosaic-compat"
            "${CMAKE_CURRENT_BINARY_DIR}/tools/mosaic-compat")
    endif()
    if(APPLE AND MOSAIC_ENABLE_EXPERIMENTAL_ANDROID)
        add_subdirectory(tools/mosaic-android-run)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        add_subdirectory(tools/mosaic-aot)
        add_subdirectory(tools/mosaic-signer-test)
        add_subdirectory(tools/mosaic-objc-oracle)
        add_subdirectory(tools/mosaic-macho-patch)
    endif()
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

if(MOSAIC_BUILD_TESTS)
    add_subdirectory(tests/unit)
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/GraphicsBackendTests.cmake")
    include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/IPCCompatibilityTests.cmake")
    if(MOSAIC_ENABLE_XEC)
        include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/XECIntegrationTests.cmake")
    endif()
    if(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID)
        include("${CMAKE_CURRENT_SOURCE_DIR}/tests/unit/AndroidIntegrationTests.cmake")
    endif()
    execute_process(
        COMMAND python3 -c "import json, plistlib, unittest"
        RESULT_VARIABLE _mosaic_python_probe
        OUTPUT_QUIET ERROR_QUIET)
    if(_mosaic_python_probe EQUAL 0)
        set(MOSAIC_PYTHON_TESTS_AVAILABLE TRUE)
        mosaic_add_python_contract(compatibility_audit_contracts
            third_party/MosaicToolchain/scripts/test_audit_guest_compatibility.py LABELS compatibility)
        mosaic_add_python_contract(opencl_loader_contracts
            scripts/test_opencl_loader.py LABELS compatibility graphics)
        set_tests_properties(opencl_loader_contracts PROPERTIES SKIP_RETURN_CODE 77)
        mosaic_add_python_contract(guest_stack_contracts
            scripts/test_guest_stack.py LABELS runtime regression)
        mosaic_add_python_contract(compatibility_workflow_contracts
            third_party/MosaicToolchain/scripts/test_compatibility_workflow.py LABELS compatibility)
        mosaic_add_python_contract(initialization_corpus_contracts
            third_party/MosaicToolchain/scripts/test_build_initialization_corpus.py LABELS compatibility initialization)
        mosaic_add_python_contract(shimgen_contracts
            third_party/MosaicToolchain/tools/shimgen/test_shimgen.py LABELS compatibility shimgen)
        mosaic_add_python_contract(runtime_cross_app_compat_contracts
            tests/runtime_cross_app_compat_contract.py LABELS compatibility regression)
        mosaic_add_python_contract(localization_catalog_contracts
            scripts/validate_locales.py LABELS localization)
        mosaic_add_python_contract(mobile_library_import_progress_contracts
            tests/mobile_library_import_contract.py LABELS library mobile regression)
        mosaic_add_python_contract(localization_source_audit_contracts
            scripts/audit_localization.py LABELS localization source-audit)
        mosaic_add_python_contract(plugin_reference_contracts
            tests/plugin_reference_contract.py LABELS plugins)
        mosaic_add_python_contract(runtime_provider_staging_contracts
            tests/runtime_provider_staging_contract.py LABELS runtime packaging)
        mosaic_add_python_contract(runner_output_security_contracts
            tests/runner_output_security_contract.py LABELS runtime security regression)
        mosaic_add_python_contract(qt_qpa_bundle_staging_contracts
            tests/qt_qpa_bundle_staging_contract.py LABELS compatibility graphics qt)
        mosaic_add_python_contract(opengl_provider_contracts
            tests/opengl_provider_contract.py LABELS compatibility graphics packaging source-audit)
        mosaic_add_python_contract(desktop_provider_contracts
            tests/desktop_provider_contract.py LABELS compatibility packaging source-audit)
    else()
        message(WARNING "python3 cannot import Mosaic's required standard-library modules; Python contracts are skipped")
    endif()
    mosaic_label_current_directory_tests(BASE_LABELS host)
endif()
