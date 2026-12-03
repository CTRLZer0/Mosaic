cmake_minimum_required(VERSION 3.24)

project(MosaicQtQPA LANGUAGES CXX OBJCXX)

# Xcode 26 exports every platform deployment target to build phases. In a
# macOS host build this leaves both MACOSX_DEPLOYMENT_TARGET and the inherited
# IPHONEOS/TVOS/... values in the environment, and clang aborts the AutoMoc
# predefines probe with "conflicting deployment targets". The QPA facade is a
# macOS-only artifact, so clear the unrelated platform targets.
set(CMAKE_XCODE_ATTRIBUTE_IPHONEOS_DEPLOYMENT_TARGET "")
set(CMAKE_XCODE_ATTRIBUTE_TVOS_DEPLOYMENT_TARGET "")
set(CMAKE_XCODE_ATTRIBUTE_WATCHOS_DEPLOYMENT_TARGET "")
set(CMAKE_XCODE_ATTRIBUTE_XROS_DEPLOYMENT_TARGET "")
set(CMAKE_XCODE_ATTRIBUTE_DRIVERKIT_DEPLOYMENT_TARGET "")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

# Qt keeps the private Core/Gui package opt-in for consumers. This facade is
# deliberately built against that private ABI, so request the exact private
# targets before loading the public module packages.
set(QT_FIND_PRIVATE_MODULES ON)
find_package(Qt6 REQUIRED COMPONENTS Core Gui)

if(NOT TARGET Qt6::CorePrivate OR NOT TARGET Qt6::GuiPrivate)
    message(FATAL_ERROR
        "MosaicQtQPA requires the private Qt Core/Gui development targets from the exact guest Qt SDK")
endif()

# QPA is a private Qt ABI. Keep the implementation shared, but compile one
# facade for every supported Qt minor family. Never map an unknown minor to the
# nearest facade: a new family must be explicitly enabled and built against its
# own private headers.
set(MOSAIC_QT_QPA_SUPPORTED_FAMILIES "6.5;6.6;6.7;6.8;6.9;6.10;6.11" CACHE STRING
    "Qt minor families with an explicit Mosaic QPA ABI contract")
set(MOSAIC_QT_QPA_EXPECTED_FAMILY "" CACHE STRING
    "Optional exact Qt minor family expected by the build matrix")
set(MOSAIC_QT_QPA_ABI_PROFILE "standard" CACHE STRING
    "Stable ABI-profile key recorded in the generated QPA artifact")
set(MOSAIC_QT_QPA_DISABLE_FEATURES "" CACHE STRING
    "Semicolon-separated QPA vtable features disabled to mirror a guest QtGui")

set(MOSAIC_QT_QPA_FAMILY "${Qt6_VERSION_MAJOR}.${Qt6_VERSION_MINOR}")
list(FIND MOSAIC_QT_QPA_SUPPORTED_FAMILIES "${MOSAIC_QT_QPA_FAMILY}" _mosaic_family_index)
if(_mosaic_family_index EQUAL -1)
    message(FATAL_ERROR
        "Unsupported Qt private QPA ABI family ${MOSAIC_QT_QPA_FAMILY} (Qt ${Qt6_VERSION}). "
        "Supported families: ${MOSAIC_QT_QPA_SUPPORTED_FAMILIES}")
endif()

if(NOT MOSAIC_QT_QPA_EXPECTED_FAMILY STREQUAL "" AND
   NOT MOSAIC_QT_QPA_EXPECTED_FAMILY STREQUAL MOSAIC_QT_QPA_FAMILY)
    message(FATAL_ERROR
        "MosaicQtQPA expected Qt ${MOSAIC_QT_QPA_EXPECTED_FAMILY}.x but the selected SDK is Qt ${Qt6_VERSION}")
endif()

add_library(qmosaic_objects OBJECT
    MosaicQtQPA.mm
    MosaicQtInputPump.mm
    MosaicQtClipboardSync.mm
    ../../src/compatibility/shims/ios/shared/MosaicClipboardTransport.mm
    MosaicQtHostRequestBridge.mm
    metadata.json)
set_target_properties(qmosaic_objects PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Consume Qt's public/private usage requirements while compiling, but do not
# link the desktop Qt frameworks into the guest plugin. Older exact-minor SDKs
# may reference host frameworks removed by a newer macOS SDK (for example AGL
# in Qt 6.8). The guest already owns matching Qt libraries and all Qt symbols
# are intentionally resolved there through dynamic_lookup.
target_link_libraries(qmosaic_objects PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::CorePrivate
    Qt6::GuiPrivate)

add_library(qmosaic MODULE $<TARGET_OBJECTS:qmosaic_objects>)

set(MOSAIC_QT_QPA_OUTPUT_DIR
    "${CMAKE_BINARY_DIR}/MosaicQtQPA/${MOSAIC_QT_QPA_FAMILY}/platforms")
set_target_properties(qmosaic PROPERTIES
    OUTPUT_NAME "qmosaic"
    PREFIX "lib"
    SUFFIX ".dylib"
    LIBRARY_OUTPUT_DIRECTORY "${MOSAIC_QT_QPA_OUTPUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${MOSAIC_QT_QPA_OUTPUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${MOSAIC_QT_QPA_OUTPUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELWITHDEBINFO "${MOSAIC_QT_QPA_OUTPUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_MINSIZEREL "${MOSAIC_QT_QPA_OUTPUT_DIR}")

target_compile_definitions(qmosaic_objects PRIVATE
    MOSAIC_QT_QPA_FAMILY="${MOSAIC_QT_QPA_FAMILY}"
    MOSAIC_QT_QPA_BUILD_VERSION="${Qt6_VERSION}"
    MOSAIC_QT_QPA_ABI_PROFILE="${MOSAIC_QT_QPA_ABI_PROFILE}"
    MOSAIC_QT_QPA_VERSION_MAJOR=${Qt6_VERSION_MAJOR}
    MOSAIC_QT_QPA_VERSION_MINOR=${Qt6_VERSION_MINOR}
    # Keep deprecated Qt 6 QPA enumerators visible through 6.11. This is a
    # source-compatibility choice for our common implementation, not permission
    # to load the binary into a different Qt minor ABI.
    QT_DISABLE_DEPRECATED_UP_TO=0x000000)

foreach(_mosaic_qpa_feature IN ITEMS VULKAN OPENGL CLIPBOARD DRAGANDDROP ACCESSIBILITY SESSIONMANAGER)
    string(TOLOWER "${_mosaic_qpa_feature}" _mosaic_qpa_feature_lower)
    list(FIND MOSAIC_QT_QPA_DISABLE_FEATURES "${_mosaic_qpa_feature_lower}" _mosaic_qpa_disabled_index)
    if(NOT _mosaic_qpa_disabled_index EQUAL -1)
        target_compile_definitions(qmosaic_objects PRIVATE "MOSAIC_QPA_DISABLE_${_mosaic_qpa_feature}=1")
    endif()
endforeach()

target_include_directories(qmosaic_objects BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(qmosaic_objects PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/core/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/graphics/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/compatibility/shims/ios/shared")

target_compile_options(qmosaic_objects PRIVATE
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wall>
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wextra>
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wpedantic>)

target_link_libraries(qmosaic PRIVATE
    "-framework Foundation"
    "-framework CoreFoundation"
    "-framework CoreText"
    "-framework IOSurface")

# Mosaic runtime entry points are resolved after the guest plugin has been
# patched and loaded inside the runner. Keeping them dynamic also prevents the
# build host's copy of Mosaic from becoming an accidental link dependency.
if(APPLE)
    target_link_options(qmosaic PRIVATE "-Wl,-undefined,dynamic_lookup")
endif()

message(STATUS
    "MosaicQtQPA: Qt ${Qt6_VERSION}, ABI family ${MOSAIC_QT_QPA_FAMILY}, "
    "profile ${MOSAIC_QT_QPA_ABI_PROFILE}, disabled=${MOSAIC_QT_QPA_DISABLE_FEATURES}, "
    "output ${MOSAIC_QT_QPA_OUTPUT_DIR}/libqmosaic.dylib")
