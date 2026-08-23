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
configure_file(Info.plist.in MosaicMobile-Info.plist @ONLY)

add_executable(mosaic_mobile_host MACOSX_BUNDLE main.mm)
set_target_properties(mosaic_mobile_host PROPERTIES
    OUTPUT_NAME "${MOSAIC_MOBILE_HOST_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicMobile-Info.plist"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
if(MOSAIC_DEVELOPMENT_TEAM)
    set_target_properties(mosaic_mobile_host PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic
        XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${MOSAIC_DEVELOPMENT_TEAM}"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "dev.mosaic.Mobile"
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS
            "${CMAKE_CURRENT_SOURCE_DIR}/MosaicMobile.entitlements")
endif()
set_source_files_properties(main.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

find_library(MOSAIC_MOBILE_HOST_UIKIT_FRAMEWORK UIKit REQUIRED)
find_library(MOSAIC_MOBILE_HOST_UTI_FRAMEWORK UniformTypeIdentifiers REQUIRED)
find_library(MOSAIC_MOBILE_HOST_REPLAYKIT_FRAMEWORK ReplayKit REQUIRED)
find_library(MOSAIC_MOBILE_HOST_NETWORK_FRAMEWORK Network REQUIRED)
target_link_libraries(mosaic_mobile_host PRIVATE
    mosaic::appkit
    mosaic::runtime
    "${MOSAIC_MOBILE_HOST_UIKIT_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_UTI_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_REPLAYKIT_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_NETWORK_FRAMEWORK}")
mosaic_enable_warnings(mosaic_mobile_host)
