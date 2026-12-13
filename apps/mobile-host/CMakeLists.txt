set(MOSAIC_MOBILE_HOST_EXECUTABLE MosaicMobile)
if(CMAKE_GENERATOR STREQUAL "Xcode")
    set(MOSAIC_MOBILE_DEVICE_FAMILY_PLIST "")
else()
    set(MOSAIC_MOBILE_DEVICE_FAMILY_PLIST
"    <key>UIDeviceFamily</key>
    <array>
        <integer>1</integer>
        <integer>2</integer>
    </array>")
endif()
configure_file(config/Info.plist.in MosaicMobile-Info.plist @ONLY)

set(MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL
    "https://github.com/CTRLZer0/Mosaic-Packages/releases/download/runtime-catalog/catalog.txt"
    CACHE STRING "Default HTTPS Mosaic runtime/toolchain catalog")

# Keep source registration explicit, but split the manifest by functional owner
# so adding or reviewing a component does not require editing one monolithic list.
set(MOSAIC_MOBILE_HOST_SOURCES "")
set(MOSAIC_MOBILE_HOST_SWIFT_SOURCES "")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/sources/Application.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/sources/Runtime.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/sources/Data.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/sources/DiagnosticsSettings.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/cmake/sources/UI.cmake")
if(MOSAIC_ENABLE_SWIFTTERM)
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/SwiftTerm.cmake")
else()
    list(FILTER MOSAIC_MOBILE_HOST_SWIFT_SOURCES EXCLUDE
        REGEX "MosaicSwiftTermView\\.swift$")
endif()

file(GLOB_RECURSE MOSAIC_MOBILE_HOST_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*.h")
set(MOSAIC_MOBILE_HOST_INCLUDE_DIRS "")
foreach(_mosaic_mobile_header IN LISTS MOSAIC_MOBILE_HOST_HEADERS)
    get_filename_component(_mosaic_mobile_header_dir "${_mosaic_mobile_header}" DIRECTORY)
    list(APPEND MOSAIC_MOBILE_HOST_INCLUDE_DIRS "${_mosaic_mobile_header_dir}")
endforeach()
list(REMOVE_DUPLICATES MOSAIC_MOBILE_HOST_INCLUDE_DIRS)

add_executable(mosaic_mobile_host MACOSX_BUNDLE
    ${MOSAIC_MOBILE_HOST_SOURCES}
    ${MOSAIC_MOBILE_HOST_SWIFT_SOURCES}
    ${MOSAIC_MOBILE_HOST_HEADERS})
target_include_directories(mosaic_mobile_host PRIVATE
    ${MOSAIC_MOBILE_HOST_INCLUDE_DIRS})
if(MOSAIC_ENABLE_STIKJIT)
    target_compile_definitions(mosaic_mobile_host PRIVATE MOSAIC_ENABLE_STIKJIT=1)
else()
    target_compile_definitions(mosaic_mobile_host PRIVATE MOSAIC_ENABLE_STIKJIT=0)
endif()
if(MOSAIC_BUILD_LEGACY32)
    target_compile_definitions(mosaic_mobile_host PRIVATE MOSAIC_BUILD_LEGACY32=1)
else()
    target_compile_definitions(mosaic_mobile_host PRIVATE MOSAIC_BUILD_LEGACY32=0)
endif()
if(MOSAIC_ENABLE_SWIFTTERM)
    target_link_libraries(mosaic_mobile_host PRIVATE mosaic_swiftterm)
endif()
target_sources(mosaic_mobile_host PRIVATE
    src/runtime/runner/MosaicEmbeddedExit.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/compatibility/shims/ios/system/MosaicSpawnCompat.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/compatibility/shims/ios/shared/MosaicClipboardTransport.mm)
target_include_directories(mosaic_mobile_host PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/compatibility/shims/ios/shared)

set(MOSAIC_MOBILE_HOST_RESOURCES
    Resources/credits-banner.png
    Resources/settings-brand-opengl.png
    Resources/settings-brand-vulkan.png
    Resources/settings-brand-patreon.png
    ${CMAKE_CURRENT_SOURCE_DIR}/../../assets/logo-nobg.png)
set_source_files_properties(${MOSAIC_MOBILE_HOST_RESOURCES}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

# Settings localization catalogs are bundled offline with the application.
set(MOSAIC_LOCALES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../locales")
file(GLOB MOSAIC_MOBILE_HOST_LOCALIZATION_RESOURCES CONFIGURE_DEPENDS
    "${MOSAIC_LOCALES_DIR}/*.json")
set_source_files_properties(${MOSAIC_MOBILE_HOST_LOCALIZATION_RESOURCES}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources/locales)

set(MOSAIC_MOBILE_HOST_LEGAL_INDEX_RESOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../../docs/LICENSING.md
    ${CMAKE_CURRENT_SOURCE_DIR}/../../THIRD_PARTY_NOTICES.md)
file(GLOB MOSAIC_MOBILE_HOST_LEGAL_LICENSE_RESOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/licenses/*")
set_source_files_properties(${MOSAIC_MOBILE_HOST_LEGAL_INDEX_RESOURCES}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources/Legal)
set_source_files_properties(${MOSAIC_MOBILE_HOST_LEGAL_LICENSE_RESOURCES}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources/Legal/licenses)

set(MOSAIC_MOBILE_HOST_PROFILE_RESOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../../db/compat/apps/memdbg.profile)
set_source_files_properties(${MOSAIC_MOBILE_HOST_PROFILE_RESOURCES}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources/CompatibilityProfiles)

# Qt's QPA is a private minor-version ABI. Build the host-side facade matrix as
# a first-class dependency of Mosaic instead of requiring a pre-generated
# package path. The builder discovers locally installed Qt 6.5–6.11 SDKs and
# fails if none are available; unsupported/missing families remain fail-closed
# when a guest is staged.
if(MOSAIC_BUILD_QT_QPA_FACADES)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(MOSAIC_QT_QPA_BUILD_ROOT "${CMAKE_BINARY_DIR}/qt-qpa-host-build")
set(MOSAIC_QT_QPA_PACKAGE_ROOT "${CMAKE_BINARY_DIR}/qt-qpa-package")
set(MOSAIC_QT_QPA_MANIFEST
    "${MOSAIC_QT_QPA_PACKAGE_ROOT}/MosaicQtQPA/manifest.json")
set(MOSAIC_QT_QPA_TOOL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/mosaic-qt-qpa")
set(MOSAIC_QT_QPA_STAGER
    "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/stage_qt_qpa_bundle.py")

add_custom_command(
    OUTPUT "${MOSAIC_QT_QPA_MANIFEST}"
    # The enclosing iOS Xcode build exports its platform deployment targets.
    # The nested QPA build is a macOS host build, so leaking those values makes
    # clang reject the AutoMoc predefines probe with conflicting targets.
    COMMAND "${CMAKE_COMMAND}" -E env
        --unset=MACOSX_DEPLOYMENT_TARGET
        --unset=IPHONEOS_DEPLOYMENT_TARGET
        --unset=TVOS_DEPLOYMENT_TARGET
        --unset=WATCHOS_DEPLOYMENT_TARGET
        --unset=XROS_DEPLOYMENT_TARGET
        --unset=DRIVERKIT_DEPLOYMENT_TARGET
        "${Python3_EXECUTABLE}"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/build_matrix.py"
        --discover
        --generator Xcode
        --configuration Release
        --build-root "${MOSAIC_QT_QPA_BUILD_ROOT}"
        --output "${MOSAIC_QT_QPA_PACKAGE_ROOT}"
    DEPENDS
        "${MOSAIC_QT_QPA_TOOL_ROOT}/build_matrix.py"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/CMakeLists.txt"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/MosaicQtQPA.mm"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/MosaicQtInputPump.mm"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/MosaicQtInputPump.h"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/MosaicQtClipboardSync.mm"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../src/compatibility/shims/ios/shared/MosaicClipboardTransport.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../src/compatibility/shims/ios/shared/MosaicClipboardTransport.mm"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/MosaicQtHostRequestBridge.mm"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/metadata.json"
        "${MOSAIC_QT_QPA_STAGER}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../.."
    COMMENT "Building native Mosaic Qt QPA facade matrix"
    VERBATIM)
add_custom_target(mosaic_qt_qpa_facades DEPENDS "${MOSAIC_QT_QPA_MANIFEST}")
add_dependencies(mosaic_mobile_host mosaic_qt_qpa_facades)

# TARGET_BUNDLE_DIR still contains a literal ${EFFECTIVE_PLATFORM_NAME} with
# the Xcode generator. The stager resolves TARGET_BUILD_DIR/WRAPPER_NAME and
# writes MosaicQtQPA at the iOS .app root, not into a ghost Resources/ folder.
add_custom_command(TARGET mosaic_mobile_host POST_BUILD
    COMMAND "${Python3_EXECUTABLE}" "${MOSAIC_QT_QPA_STAGER}"
        --package "${MOSAIC_QT_QPA_PACKAGE_ROOT}/MosaicQtQPA"
        --app "$<TARGET_BUNDLE_DIR:mosaic_mobile_host>"
    COMMENT "Embedding native Mosaic Qt QPA facades"
    VERBATIM)
endif()

set_target_properties(mosaic_mobile_host PROPERTIES
    OUTPUT_NAME "${MOSAIC_MOBILE_HOST_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicMobile-Info.plist"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    XCODE_ATTRIBUTE_SWIFT_VERSION "6.0"
    XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER
        "${CMAKE_CURRENT_SOURCE_DIR}/include/device-lab/bridge/MosaicDeviceLab-Bridging-Header.h")
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_RESOURCES})
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_LOCALIZATION_RESOURCES})
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_LEGAL_INDEX_RESOURCES})
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_LEGAL_LICENSE_RESOURCES})
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_PROFILE_RESOURCES})
if(MOSAIC_DEVELOPMENT_TEAM)
    set_target_properties(mosaic_mobile_host PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic
        XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${MOSAIC_DEVELOPMENT_TEAM}"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "dev.mosaic.Mobile"
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS
            "${CMAKE_CURRENT_SOURCE_DIR}/config/MosaicMobile.entitlements")
endif()
set_source_files_properties(${MOSAIC_MOBILE_HOST_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_compile_definitions(mosaic_mobile_host PRIVATE
    MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL="${MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL}")

if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND MOSAIC_ENABLE_STIKJIT)
    set(MOSAIC_STIKJIT_ROOT "${CMAKE_SOURCE_DIR}/third_party/staged")
    set(MOSAIC_STIKJIT_FRAMEWORK "${MOSAIC_STIKJIT_ROOT}/StikJIT.framework")
    set(MOSAIC_STIKJIT_BINARY "${MOSAIC_STIKJIT_FRAMEWORK}/StikJIT")
    if(NOT EXISTS "${MOSAIC_STIKJIT_BINARY}")
        message(FATAL_ERROR "StikJIT.framework missing; run scripts/build_stikjit.sh")
    endif()
    set_target_properties(mosaic_mobile_host PROPERTIES
        XCODE_ATTRIBUTE_FRAMEWORK_SEARCH_PATHS "${MOSAIC_STIKJIT_ROOT}"
        XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks /usr/lib/swift")
    target_link_libraries(mosaic_mobile_host PRIVATE "${MOSAIC_STIKJIT_BINARY}")
    add_custom_command(TARGET mosaic_mobile_host POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "$<TARGET_BUNDLE_DIR:mosaic_mobile_host>/Frameworks"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${MOSAIC_STIKJIT_FRAMEWORK}"
            "$<TARGET_BUNDLE_DIR:mosaic_mobile_host>/Frameworks/StikJIT.framework"
        COMMENT "Embedding StikJIT runner activation framework")
endif()

find_library(MOSAIC_MOBILE_HOST_UIKIT_FRAMEWORK UIKit REQUIRED)
find_library(MOSAIC_MOBILE_HOST_BACKGROUND_TASKS_FRAMEWORK BackgroundTasks REQUIRED)
find_library(MOSAIC_MOBILE_HOST_UTI_FRAMEWORK UniformTypeIdentifiers REQUIRED)
find_library(MOSAIC_MOBILE_HOST_QUARTZCORE_FRAMEWORK QuartzCore REQUIRED)
find_library(MOSAIC_MOBILE_HOST_METAL_FRAMEWORK Metal REQUIRED)
find_library(MOSAIC_MOBILE_HOST_IOSURFACE_FRAMEWORK IOSurface REQUIRED)
find_library(MOSAIC_MOBILE_HOST_SECURITY_FRAMEWORK Security REQUIRED)
find_library(MOSAIC_MOBILE_HOST_COMPRESSION_FRAMEWORK Compression REQUIRED)
find_library(MOSAIC_MOBILE_HOST_NETWORK_FRAMEWORK Network REQUIRED)
find_library(MOSAIC_MOBILE_HOST_SAFARISERVICES_FRAMEWORK SafariServices REQUIRED)
find_library(MOSAIC_MOBILE_HOST_AUTHENTICATIONSERVICES_FRAMEWORK AuthenticationServices REQUIRED)
find_library(MOSAIC_MOBILE_HOST_QUICKLOOK_FRAMEWORK QuickLook REQUIRED)
find_library(MOSAIC_MOBILE_HOST_COMMONCRYPTO_FRAMEWORK CommonCrypto)
target_link_libraries(mosaic_mobile_host PRIVATE
    mosaic::aot
    mosaic::appkit
    mosaic::compatibility
    mosaic::core
    mosaic::graphics
    mosaic::process
    mosaic::platform
    mosaic::runtime
    mosaic::store
    mosaic::windowserver
    "${MOSAIC_MOBILE_HOST_UIKIT_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_BACKGROUND_TASKS_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_UTI_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_QUARTZCORE_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_METAL_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_IOSURFACE_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_SECURITY_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_COMPRESSION_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_NETWORK_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_SAFARISERVICES_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_AUTHENTICATIONSERVICES_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_QUICKLOOK_FRAMEWORK}"
    z)
if(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID)
    target_link_libraries(mosaic_mobile_host PRIVATE mosaic::android mosaic::vfs)
    target_compile_definitions(mosaic_mobile_host PRIVATE MOSAIC_WITH_ANDROID_RUNTIME=1)
endif()

if(MOSAIC_BUILD_LEGACY32)
    target_link_libraries(mosaic_mobile_host PRIVATE mosaic::legacy32)
endif()
if(MOSAIC_ENABLE_XEC)
    target_link_libraries(mosaic_mobile_host PRIVATE mosaic::xec)
endif()
if(MOSAIC_BUILD_LEGACY32)
    target_link_libraries(mosaic_mobile_host PRIVATE mosaic::legacy32)
endif()
if(MOSAIC_ENABLE_XEC AND TARGET mosaicxec::benchmark)
    target_link_libraries(mosaic_mobile_host PRIVATE mosaicxec::benchmark)
    target_compile_definitions(mosaic_mobile_host PRIVATE MOSAIC_ENABLE_XEC_BENCHMARK=1)
endif()
if(MOSAIC_MOBILE_HOST_COMMONCRYPTO_FRAMEWORK)
    target_link_libraries(mosaic_mobile_host PRIVATE
        "${MOSAIC_MOBILE_HOST_COMMONCRYPTO_FRAMEWORK}")
endif()

# Apple's SecPKCS12Import cannot decode modern PBES2/AES or RC2 PKCS#12
# containers that other signing tools create with OpenSSL. Build libcrypto for
# the iOS host and use it only as a PKCS#12 conversion fallback before handing
# the resulting legacy container back to Security.framework.
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(MOSAIC_OPENSSL_IOS_ROOT "${CMAKE_BINARY_DIR}/openssl-ios")
    set(MOSAIC_OPENSSL_IOS_LIB "${MOSAIC_OPENSSL_IOS_ROOT}/lib/libcrypto.a")
    add_custom_command(
        OUTPUT "${MOSAIC_OPENSSL_IOS_LIB}"
        COMMAND "${CMAKE_COMMAND}" -E env
            "MOSAIC_OPENSSL_OUT=${MOSAIC_OPENSSL_IOS_ROOT}"
            "MOSAIC_IOS_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
            bash "${CMAKE_SOURCE_DIR}/scripts/build_openssl_ios.sh"
        DEPENDS "${CMAKE_SOURCE_DIR}/scripts/build_openssl_ios.sh"
        COMMENT "Building OpenSSL libcrypto for PKCS#12 fallback"
        VERBATIM)
    add_custom_target(mosaic_openssl_ios DEPENDS "${MOSAIC_OPENSSL_IOS_LIB}")
    add_dependencies(mosaic_mobile_host mosaic_openssl_ios)
    target_include_directories(mosaic_mobile_host PRIVATE
        "${MOSAIC_OPENSSL_IOS_ROOT}/include")
    target_link_libraries(mosaic_mobile_host PRIVATE "${MOSAIC_OPENSSL_IOS_LIB}")
    target_compile_definitions(mosaic_mobile_host PRIVATE
        MOSAIC_HAVE_OPENSSL_PKCS12=1)
endif()
mosaic_enable_warnings(mosaic_mobile_host)
target_compile_options(mosaic_mobile_host PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Wno-gnu-conditional-omitted-operand;-Wno-unused-parameter>")
target_link_options(mosaic_mobile_host PRIVATE
    "LINKER:-exported_symbol,_mosaic_embedded_exit_install"
    "LINKER:-exported_symbol,_mosaic_embedded_exit_run"
    "LINKER:-exported_symbol,_mosaic_command_broker_set_current"
    "LINKER:-exported_symbol,_mosaic_command_broker_current"
    "LINKER:-exported_symbol,_mosaic_command_broker_run_current")
