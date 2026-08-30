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

set(MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL
    "https://github.com/CTRLZer0/Mosaic-Packages/releases/download/runtime-catalog/catalog.txt"
    CACHE STRING "Default HTTPS Mosaic runtime/toolchain catalog")

if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    message(FATAL_ERROR
        "MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS requires the Xcode generator")
endif()

set(MOSAIC_MOBILE_HOST_SOURCES
    main.mm
    ../../src/platform/ios/MosaicSharedVFSStorage.m
    MosaicZip.mm
    MosaicDiskImage.mm
    MosaicLibrary.mm
    MosaicRuntime.mm
    MosaicRuntimeUpdateService.mm
    MosaicCompatibilityResourceSync.mm
    MosaicSourceManagementController.mm
    MosaicRuntimeSettingsController.mm
    MosaicToolchainManager.mm
    MosaicToolchainRefreshScheduler.mm
    MosaicStartupSetupController.mm
    MosaicMachO.mm
    MosaicSigner.mm
    MosaicCertificate.mm
    MosaicLaunch.mm
    MosaicLaunchValidation.mm
    MosaicGuestPreparation.mm
    MosaicRunnerExecution.mm
    MosaicLocalGuestExecution.mm
    MosaicLegacyInputTransport.mm
    MosaicQtQPAStaging.mm
    MosaicRunnerTransport.mm
    MosaicRunnerControl.mm
    MosaicRunnerResourceManager.mm
    MosaicInputTransport.mm
    MosaicAppDetailSheet.mm
    MosaicGuestConsoleController.mm
    MosaicGuestConsoleController+LiveConsole.mm
    MosaicGuestConsoleController+Lifecycle.mm
    MosaicGuestConsoleController+MenuBridge.mm
    MosaicGuestConsoleController+RemoteInput.mm
    MosaicGuestConsoleController+QtBridge.mm
    MosaicGuestConsoleController+QtWindows.mm
    MosaicRemoteInputRouter.mm
    MosaicMetalSurfaceView.mm
    MosaicTerminalInputBridge.mm
    MosaicLogManager.mm
    MosaicLogFiltering.mm
    MosaicDiagnosticsManager.mm
    MosaicDiagnosticsController.mm
    MosaicGraphicsRuntimeDiagnostics.mm
    MosaicAppLogsController.mm
    MosaicLogDetailController.mm
    MosaicLogOverviewController.mm
    MosaicOptionPickerController.mm
    MosaicSettingsController.mm
    MosaicSettingsSidebarController.mm
    MosaicResponsiveSettingsController.mm
    MosaicStorageSettingsController.mm
    MosaicLibrarySettingsController.mm
    MosaicAppearanceSettingsController.mm
    MosaicPerformanceHUD.mm
    MosaicPerformanceSettingsController.mm
    MosaicAccountService.mm
    MosaicBuiltInAccountProviders.mm
    MosaicAccountController.mm
    MosaicRunnerSlotCoordinator.mm
    MosaicDeviceLabBridge.mm
    MosaicDeviceLabBootstrap.mm
    MosaicDeviceLabSettingsController.mm
    MosaicDesktopAppearance.mm
    MosaicDefaultWallpaperView.mm
    MosaicDesktopLayoutStore.mm
    MosaicDesktopIconGridView.mm
    MosaicDesktopCustomizeController.mm
    MosaicDesktopWindowView.mm
    MosaicDesktopWindowView+WorkspaceState.mm
    MosaicDesktopWindowView+MacChrome.mm
    MosaicDesktopGuestLaunchCoordinator.mm
    MosaicDesktopController+GuestLifecycle.mm
    MosaicDesktopSystemWindowLifecycle.mm
    MosaicDesktopController+DockVisibility.mm
    MosaicFullscreenGestureCoordinator.mm
    MosaicWorkspaceCoordinator.mm
    MosaicWorkspaceCoordinator+FullscreenSpaces.mm
    MosaicWorkspaceCoordinator+AnimatedPaging.mm
    MosaicCommandPaletteController.mm
    MosaicActivityCenter.mm
    MosaicCompatibilityDoctor.mm
    MosaicCompatibilityDoctorPickerController.mm
    MosaicPerformanceCenterController.mm
    MosaicVirtualFileSystem.mm
    MosaicVirtualFileSystem+Creation.mm
    MosaicVFSDestinationPickerController.mm
    MosaicSystemFilesController.mm
    MosaicSystemFilesController+Enhancements.mm
    MosaicPhoneFilesController.mm
    MosaicPhoneHomeStore.mm
    MosaicPhoneHomeEditorController.mm
    MosaicSystemTerminalController.mm
    MosaicDesktopDockView.mm
    MosaicDesktopDockView+VisibilityMenu.mm
    MosaicDesktopController.mm
    MosaicDesktopExperienceController.mm
    MosaicDesktopExperienceController+SystemApps.mm
    MosaicSceneDesktopExperienceController.mm
    MosaicSceneDesktopExperienceController+NativeFullscreen.mm
    MosaicExternalDisplayCoordinator.mm
    MosaicPhoneExternalControlController.mm
    MosaicPhoneController.mm
    MosaicPhoneController+GuestLifecycle.mm
    MosaicPhoneExperienceController.mm
    MosaicScenePhoneExperienceController.mm
    MosaicStoreClient.mm
    MosaicStoreAppDetailController.mm
    MosaicStoreVisualPolish.mm
    MosaicStoreController.mm
    MosaicGridController.mm
    MosaicGridController+DesktopChrome.mm
    MosaicGridController+ShortcutRouting.mm
    MosaicHomeShortcut.mm
    MosaicShortcutController.mm)

set(MOSAIC_MOBILE_HOST_SWIFT_SOURCES
    ../../apple/MosaicShared/DeviceLabModels.swift
    ../../apple/MosaicShared/DeviceLabProtocol.swift
    ../../apple/MosaicShared/DeviceLabNetworking.swift
    ../../apple/MosaicShared/DeviceLabSession.swift
    MosaicDeviceLabService.swift)

add_executable(mosaic_mobile_host MACOSX_BUNDLE
    ${MOSAIC_MOBILE_HOST_SOURCES}
    ${MOSAIC_MOBILE_HOST_SWIFT_SOURCES})
target_sources(mosaic_mobile_host PRIVATE MosaicEmbeddedExit.c)

if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
    target_sources(mosaic_mobile_host PRIVATE MosaicTerminalExtensionProcessBridge.swift)
    target_compile_definitions(mosaic_mobile_host PRIVATE
        MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS=1)
    set_target_properties(mosaic_mobile_host PROPERTIES
        XCODE_ATTRIBUTE_EX_ENABLE_EXTENSION_POINT_GENERATION YES
        XCODE_ATTRIBUTE_SWIFT_STRICT_CONCURRENCY "minimal")
endif()

set(MOSAIC_MOBILE_HOST_RESOURCES
    Resources/credits-banner.png
    ${CMAKE_CURRENT_SOURCE_DIR}/../../assets/logo-nobg.png)
set_source_files_properties(${MOSAIC_MOBILE_HOST_RESOURCES}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

set(MOSAIC_MOBILE_HOST_PROFILE_RESOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../../db/compat/apps/memdbg.profile)
set_source_files_properties(${MOSAIC_MOBILE_HOST_PROFILE_RESOURCES}
    PROPERTIES MACOSX_PACKAGE_LOCATION Resources/CompatibilityProfiles)

# Qt's QPA is a private minor-version ABI. Build the host-side facade matrix as
# a first-class dependency of Mosaic instead of requiring a pre-generated
# package path. The builder discovers locally installed Qt 6.5–6.11 SDKs and
# fails if none are available; unsupported/missing families remain fail-closed
# when a guest is staged.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(MOSAIC_QT_QPA_BUILD_ROOT "${CMAKE_BINARY_DIR}/qt-qpa-host-build")
set(MOSAIC_QT_QPA_PACKAGE_ROOT "${CMAKE_BINARY_DIR}/qt-qpa-package")
set(MOSAIC_QT_QPA_MANIFEST
    "${MOSAIC_QT_QPA_PACKAGE_ROOT}/MosaicQtQPA/manifest.json")
set(MOSAIC_QT_QPA_TOOL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/mosaic-qt-qpa")

add_custom_command(
    OUTPUT "${MOSAIC_QT_QPA_MANIFEST}"
    COMMAND "${Python3_EXECUTABLE}"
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
        "${MOSAIC_QT_QPA_TOOL_ROOT}/MosaicQtHostRequestBridge.mm"
        "${MOSAIC_QT_QPA_TOOL_ROOT}/metadata.json"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../.."
    COMMENT "Building native Mosaic Qt QPA facade matrix"
    VERBATIM)
add_custom_target(mosaic_qt_qpa_facades DEPENDS "${MOSAIC_QT_QPA_MANIFEST}")
add_dependencies(mosaic_mobile_host mosaic_qt_qpa_facades)

add_custom_command(TARGET mosaic_mobile_host POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_BUNDLE_DIR:mosaic_mobile_host>/Resources"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf
        "$<TARGET_BUNDLE_DIR:mosaic_mobile_host>/Resources/MosaicQtQPA"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${MOSAIC_QT_QPA_PACKAGE_ROOT}/MosaicQtQPA"
        "$<TARGET_BUNDLE_DIR:mosaic_mobile_host>/Resources/MosaicQtQPA"
    COMMENT "Embedding native Mosaic Qt QPA facades"
    VERBATIM)

set_target_properties(mosaic_mobile_host PROPERTIES
    OUTPUT_NAME "${MOSAIC_MOBILE_HOST_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicMobile-Info.plist"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    XCODE_ATTRIBUTE_SWIFT_VERSION "6.0"
    XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER
        "${CMAKE_CURRENT_SOURCE_DIR}/MosaicDeviceLab-Bridging-Header.h")
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_RESOURCES})
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_PROFILE_RESOURCES})
if(MOSAIC_DEVELOPMENT_TEAM)
    set_target_properties(mosaic_mobile_host PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic
        XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${MOSAIC_DEVELOPMENT_TEAM}"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "dev.mosaic.Mobile"
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS
            "${CMAKE_CURRENT_SOURCE_DIR}/MosaicMobile.entitlements")
endif()
set_source_files_properties(${MOSAIC_MOBILE_HOST_SOURCES}
    PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
# Preserve the JSONL implementation as the slow/control-plane writer while the
# hot path uses the mmap transport owned by MosaicInputTransport.mm.
set_source_files_properties(MosaicLaunch.mm PROPERTIES
    COMPILE_DEFINITIONS "MOSAICSendGuestInputEvent=MOSAICSendGuestInputEventLegacy")
target_compile_definitions(mosaic_mobile_host PRIVATE
    MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL="${MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL}")

find_library(MOSAIC_MOBILE_HOST_UIKIT_FRAMEWORK UIKit REQUIRED)
find_library(MOSAIC_MOBILE_HOST_BACKGROUND_TASKS_FRAMEWORK BackgroundTasks REQUIRED)
find_library(MOSAIC_MOBILE_HOST_UTI_FRAMEWORK UniformTypeIdentifiers REQUIRED)
find_library(MOSAIC_MOBILE_HOST_QUARTZCORE_FRAMEWORK QuartzCore REQUIRED)
find_library(MOSAIC_MOBILE_HOST_METAL_FRAMEWORK Metal REQUIRED)
find_library(MOSAIC_MOBILE_HOST_IOSURFACE_FRAMEWORK IOSurface REQUIRED)
find_library(MOSAIC_MOBILE_HOST_SECURITY_FRAMEWORK Security REQUIRED)
find_library(MOSAIC_MOBILE_HOST_NETWORK_FRAMEWORK Network REQUIRED)
find_library(MOSAIC_MOBILE_HOST_SAFARISERVICES_FRAMEWORK SafariServices REQUIRED)
find_library(MOSAIC_MOBILE_HOST_QUICKLOOK_FRAMEWORK QuickLook REQUIRED)
find_library(MOSAIC_MOBILE_HOST_COMMONCRYPTO_FRAMEWORK CommonCrypto)
if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
    find_library(MOSAIC_MOBILE_HOST_EXTENSIONFOUNDATION_FRAMEWORK ExtensionFoundation REQUIRED)
endif()
target_link_libraries(mosaic_mobile_host PRIVATE
    mosaic::aot
    mosaic::appkit
    mosaic::compatibility
    mosaic::core
    mosaic::graphics
    mosaic::process
    mosaic::runtime
    mosaic::store
    "${MOSAIC_MOBILE_HOST_UIKIT_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_BACKGROUND_TASKS_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_UTI_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_QUARTZCORE_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_METAL_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_IOSURFACE_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_SECURITY_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_NETWORK_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_SAFARISERVICES_FRAMEWORK}"
    "${MOSAIC_MOBILE_HOST_QUICKLOOK_FRAMEWORK}"
    z)
if(MOSAIC_MOBILE_HOST_COMMONCRYPTO_FRAMEWORK)
    target_link_libraries(mosaic_mobile_host PRIVATE
        "${MOSAIC_MOBILE_HOST_COMMONCRYPTO_FRAMEWORK}")
endif()
if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
    target_link_libraries(mosaic_mobile_host PRIVATE
        "${MOSAIC_MOBILE_HOST_EXTENSIONFOUNDATION_FRAMEWORK}")
endif()
mosaic_enable_warnings(mosaic_mobile_host)
target_compile_options(mosaic_mobile_host PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-Wno-gnu-conditional-omitted-operand;-Wno-unused-parameter>")
target_link_options(mosaic_mobile_host PRIVATE
    "LINKER:-exported_symbol,_mosaic_embedded_exit_install"
    "LINKER:-exported_symbol,_mosaic_embedded_exit_run")