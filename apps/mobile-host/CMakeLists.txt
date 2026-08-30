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

if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
    if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
        message(FATAL_ERROR
            "MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS requires the Xcode generator")
    endif()
    # ExtensionFoundation's AppExtensionPoint definitions are emitted by the
    # Swift compiler into the host bundle. Keep Swift out of normal builds so
    # iOS 17-25 and nonexperimental CI retain the existing toolchain surface.
    enable_language(Swift)
endif()

set(MOSAIC_MOBILE_HOST_SOURCES
    main.mm
    ../../src/platform/ios/MosaicSharedVFSStorage.m
    MosaicZip.mm
    MosaicDiskImage.mm
    MosaicLibrary.mm
    MosaicRuntime.mm
    MosaicRuntimeUpdateService.mm
    MosaicRuntimeBundledBootstrap.mm
    MosaicSourceManagementController.mm
    MosaicRuntimeSettingsController.mm
    MosaicToolchainManager.mm
    MosaicToolchainBundledBootstrap.mm
    MosaicToolchainRefreshScheduler.mm
    MosaicStartupSetupController.mm
    MosaicMachO.mm
    MosaicSigner.mm
    MosaicCertificate.mm
    MosaicLaunch.mm
    MosaicRunnerExecutableLauncher.mm
    MosaicLegacyRunnerBenchmark.mm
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
    MosaicRemoteInputRouter.mm
    MosaicMetalSurfaceView.mm
    MosaicTerminalInputBridge.mm
    MosaicLogManager.mm
    MosaicLogFiltering.mm
    MosaicDiagnosticsManager.mm
    MosaicDiagnosticsController.mm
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
    MosaicAccountService.mm
    MosaicBuiltInAccountProviders.mm
    MosaicAccountController.mm
    MosaicRunnerSlotCoordinator.mm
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

add_executable(mosaic_mobile_host MACOSX_BUNDLE ${MOSAIC_MOBILE_HOST_SOURCES})

if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
    target_sources(mosaic_mobile_host PRIVATE MosaicTerminalExtensionProcessBridge.swift)
    target_compile_definitions(mosaic_mobile_host PRIVATE
        MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS=1)
    set_target_properties(mosaic_mobile_host PROPERTIES
        XCODE_ATTRIBUTE_EX_ENABLE_EXTENSION_POINT_GENERATION YES
        XCODE_ATTRIBUTE_SWIFT_VERSION "6.0"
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

set_target_properties(mosaic_mobile_host PROPERTIES
    OUTPUT_NAME "${MOSAIC_MOBILE_HOST_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicMobile-Info.plist"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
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
# Preserve the existing JSONL implementation as the slow/control-plane writer.
# MosaicInputTransport.mm owns the public symbol and routes hot input into the
# mmap ring before falling back to this renamed implementation.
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
