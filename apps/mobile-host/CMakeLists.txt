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

if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    message(FATAL_ERROR
        "MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS requires the Xcode generator")
endif()

set(MOSAIC_MOBILE_HOST_SOURCES
    # App bootstrap and onboarding.
    app/main.mm
    app/onboarding/MosaicStartupSetupController.mm

    # Shared iOS platform storage glue.
    ../../src/platform/ios/MosaicSharedVFSStorage.m

    # Accounts and source/catalog management.
    accounts/MosaicAccountService.mm
    accounts/MosaicBuiltInAccountProviders.mm
    accounts/MosaicAccountController.mm
    sources/MosaicSourceManagementController.mm
    toolchain/MosaicToolchainManager.mm
    toolchain/MosaicToolchainRefreshScheduler.mm

    # Storage and virtual filesystem.
    storage/MosaicZip.mm
    storage/MosaicDiskImage.mm
    storage/vfs/MosaicVirtualFileSystem.mm
    storage/vfs/MosaicVirtualFileSystem+Creation.mm
    storage/vfs/MosaicVFSDestinationPickerController.mm

    # Library and store surfaces.
    library/MosaicLibrary.mm
    library/MosaicAppDetailSheet.mm
    store/MosaicStoreClient.mm
    store/MosaicStoreAppDetailController.mm
    store/MosaicStoreVisualPolish.mm
    store/MosaicStoreController.mm

    # Runtime, launch, runner, input, and signing.
    runtime/MosaicRuntime.mm
    runtime/MosaicRuntimeUpdateService.mm
    runtime/execution/MosaicLaunch.mm
    runtime/execution/MosaicLaunchValidation.mm
    runtime/execution/MosaicGuestPreparation.mm
    runtime/execution/MosaicLocalGuestExecution.mm
    runtime/runner/MosaicRunnerExecution.mm
    runtime/runner/MosaicRunnerTransport.mm
    runtime/runner/MosaicRunnerControl.mm
    runtime/runner/MosaicRunnerResourceManager.mm
    runtime/runner/MosaicRunnerSlotCoordinator.mm
    runtime/input/MosaicInputTransport.mm
    runtime/input/MosaicRemoteInputRouter.mm
    runtime/signing/MosaicMachO.mm
    runtime/signing/MosaicSigner.mm
    runtime/signing/MosaicCertificate.mm

    # Compatibility and Qt staging.
    compatibility/MosaicCompatibilityResourceSync.mm
    compatibility/MosaicQtQPAStaging.mm
    compatibility/MosaicCompatibilityDoctor.mm
    compatibility/MosaicCompatibilityDoctorPickerController.mm

    # Guest presentation.
    ui/guest/MosaicGuestConsoleController.mm
    ui/guest/MosaicGuestConsoleController+LiveConsole.mm
    ui/guest/MosaicGuestConsoleController+Lifecycle.mm
    ui/guest/MosaicGuestConsoleController+MenuBridge.mm
    ui/guest/MosaicGuestConsoleController+RemoteInput.mm
    ui/guest/MosaicGuestConsoleController+QtBridge.mm
    ui/guest/MosaicGuestConsoleController+QtWindows.mm
    ui/guest/MosaicMetalSurfaceView.mm

    # Logging and diagnostics.
    logging/MosaicLogManager.mm
    logging/MosaicLogFiltering.mm
    logging/MosaicAppLogsController.mm
    logging/MosaicLogDetailController.mm
    logging/MosaicLogOverviewController.mm
    diagnostics/MosaicDiagnosticsManager.mm
    diagnostics/MosaicDiagnosticsController.mm
    diagnostics/MosaicGraphicsRuntimeDiagnostics.mm
    diagnostics/performance/MosaicPerformanceHUD.mm
    diagnostics/performance/MosaicPerformanceSettingsController.mm
    diagnostics/performance/MosaicPerformanceCenterController.mm

    # Settings.
    settings/MosaicOptionPickerController.mm
    settings/MosaicSettingsController.mm
    settings/MosaicSettingsSidebarController.mm
    settings/MosaicResponsiveSettingsController.mm
    settings/MosaicStorageSettingsController.mm
    settings/MosaicLibrarySettingsController.mm
    settings/MosaicAppearanceSettingsController.mm
    settings/MosaicRuntimeSettingsController.mm

    # Device Lab.
    device-lab/MosaicDeviceLabBridge.mm
    device-lab/MosaicDeviceLabBootstrap.mm
    device-lab/MosaicDeviceLabSettingsController.mm

    # Shared UI and home grid.
    ui/common/MosaicCommandPaletteController.mm
    ui/common/MosaicActivityCenter.mm
    ui/home/MosaicGridController.mm
    ui/home/MosaicGridController+DesktopChrome.mm
    ui/home/MosaicGridController+ShortcutRouting.mm
    ui/home/MosaicHomeShortcut.mm
    ui/home/MosaicShortcutController.mm

    # Desktop experience.
    ui/desktop/MosaicDesktopAppearance.mm
    ui/desktop/MosaicDefaultWallpaperView.mm
    ui/desktop/MosaicDesktopLayoutStore.mm
    ui/desktop/MosaicDesktopIconGridView.mm
    ui/desktop/MosaicDesktopCustomizeController.mm
    ui/desktop/MosaicDesktopWindowView.mm
    ui/desktop/MosaicDesktopWindowView+WorkspaceState.mm
    ui/desktop/MosaicDesktopWindowView+MacChrome.mm
    ui/desktop/MosaicDesktopGuestLaunchCoordinator.mm
    ui/desktop/MosaicDesktopController+GuestLifecycle.mm
    ui/desktop/MosaicDesktopSystemWindowLifecycle.mm
    ui/desktop/MosaicDesktopController+DockVisibility.mm
    ui/desktop/MosaicFullscreenGestureCoordinator.mm
    ui/desktop/MosaicWorkspaceCoordinator.mm
    ui/desktop/MosaicWorkspaceCoordinator+FullscreenSpaces.mm
    ui/desktop/MosaicWorkspaceCoordinator+AnimatedPaging.mm
    ui/desktop/MosaicDesktopDockView.mm
    ui/desktop/MosaicDesktopDockView+VisibilityMenu.mm
    ui/desktop/MosaicDesktopController.mm
    ui/desktop/MosaicDesktopExperienceController.mm
    ui/desktop/MosaicDesktopExperienceController+SystemApps.mm
    ui/desktop/MosaicSceneDesktopExperienceController.mm
    ui/desktop/MosaicSceneDesktopExperienceController+NativeFullscreen.mm
    ui/desktop/MosaicExternalDisplayCoordinator.mm

    # Phone experience.
    ui/phone/MosaicPhoneFilesController.mm
    ui/phone/MosaicPhoneHomeStore.mm
    ui/phone/MosaicPhoneHomeEditorController.mm
    ui/phone/MosaicPhoneExternalControlController.mm
    ui/phone/MosaicPhoneController.mm
    ui/phone/MosaicPhoneController+GuestLifecycle.mm
    ui/phone/MosaicPhoneExperienceController.mm
    ui/phone/MosaicScenePhoneExperienceController.mm

    # System files and terminal.
    system/files/MosaicSystemFilesController.mm
    system/files/MosaicSystemFilesController+Enhancements.mm
    system/terminal/MosaicSystemTerminalController.mm
    system/terminal/MosaicTerminalInputBridge.mm
    system/terminal/MosaicCLITrampoline.mm)

set(MOSAIC_MOBILE_HOST_SWIFT_SOURCES
    ../../apple/MosaicShared/DeviceLabModels.swift
    ../../apple/MosaicShared/DeviceLabProtocol.swift
    ../../apple/MosaicShared/DeviceLabNetworking.swift
    ../../apple/MosaicShared/DeviceLabSession.swift
    device-lab/MosaicDeviceLabService.swift)

add_executable(mosaic_mobile_host MACOSX_BUNDLE
    ${MOSAIC_MOBILE_HOST_SOURCES}
    ${MOSAIC_MOBILE_HOST_SWIFT_SOURCES})
target_sources(mosaic_mobile_host PRIVATE
    runtime/execution/MosaicEmbeddedExit.c)

# Keep Objective-C imports local and readable after splitting the host into
# feature modules. Headers continue to use their existing MosaicFoo.h names;
# only the build system owns knowledge of the physical module layout.
target_include_directories(mosaic_mobile_host PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/accounts
    ${CMAKE_CURRENT_SOURCE_DIR}/app
    ${CMAKE_CURRENT_SOURCE_DIR}/app/onboarding
    ${CMAKE_CURRENT_SOURCE_DIR}/compatibility
    ${CMAKE_CURRENT_SOURCE_DIR}/device-lab
    ${CMAKE_CURRENT_SOURCE_DIR}/diagnostics
    ${CMAKE_CURRENT_SOURCE_DIR}/diagnostics/performance
    ${CMAKE_CURRENT_SOURCE_DIR}/library
    ${CMAKE_CURRENT_SOURCE_DIR}/logging
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/execution
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/input
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/runner
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/signing
    ${CMAKE_CURRENT_SOURCE_DIR}/settings
    ${CMAKE_CURRENT_SOURCE_DIR}/sources
    ${CMAKE_CURRENT_SOURCE_DIR}/storage
    ${CMAKE_CURRENT_SOURCE_DIR}/storage/vfs
    ${CMAKE_CURRENT_SOURCE_DIR}/store
    ${CMAKE_CURRENT_SOURCE_DIR}/system/files
    ${CMAKE_CURRENT_SOURCE_DIR}/system/terminal
    ${CMAKE_CURRENT_SOURCE_DIR}/toolchain
    ${CMAKE_CURRENT_SOURCE_DIR}/ui/common
    ${CMAKE_CURRENT_SOURCE_DIR}/ui/desktop
    ${CMAKE_CURRENT_SOURCE_DIR}/ui/guest
    ${CMAKE_CURRENT_SOURCE_DIR}/ui/home
    ${CMAKE_CURRENT_SOURCE_DIR}/ui/phone)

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
set(MOSAIC_QT_QPA_STAGER
    "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/stage_qt_qpa_bundle.py")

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

set_target_properties(mosaic_mobile_host PROPERTIES
    OUTPUT_NAME "${MOSAIC_MOBILE_HOST_EXECUTABLE}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/MosaicMobile-Info.plist"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    XCODE_ATTRIBUTE_SWIFT_VERSION "6.0"
    XCODE_ATTRIBUTE_SWIFT_OBJC_BRIDGING_HEADER
        "${CMAKE_CURRENT_SOURCE_DIR}/device-lab/MosaicDeviceLab-Bridging-Header.h")
target_sources(mosaic_mobile_host PRIVATE ${MOSAIC_MOBILE_HOST_RESOURCES})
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