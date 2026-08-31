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
    # App bootstrap
    src/app/bootstrap/main.mm
    src/app/bootstrap/MosaicStartupSetupController.mm
    ../../src/platform/ios/MosaicSharedVFSStorage.m
    # Packaging / archive
    src/packaging/archive/MosaicZip.mm
    src/packaging/archive/MosaicDiskImage.mm
    # Library / core
    src/library/core/MosaicLibrary.mm
    # Runtime / core
    src/runtime/core/MosaicRuntime.mm
    src/runtime/core/MosaicRuntimeUpdateService.mm
    # Compatibility / resources
    src/compatibility/resources/MosaicCompatibilityResourceSync.mm
    # Library / sources
    src/library/sources/MosaicSourceManagementController.mm
    # Settings / runtime
    src/settings/sections/runtime/MosaicRuntimeSettingsController.mm
    # Toolchain
    src/toolchain/MosaicToolchainManager.mm
    src/toolchain/MosaicToolchainRefreshScheduler.mm
    # Packaging / Mach-O
    src/packaging/macho/MosaicMachO.mm
    # Packaging / signing
    src/packaging/signing/MosaicSigner.mm
    src/packaging/signing/MosaicCertificate.mm
    # Runtime / launch
    src/runtime/launch/MosaicLaunch.mm
    src/runtime/launch/MosaicLaunchValidation.mm
    src/runtime/launch/MosaicGuestPreparation.mm
    src/runtime/launch/MosaicLocalGuestExecution.mm
    # Runtime / runner
    src/runtime/runner/MosaicRunnerExecution.mm
    src/runtime/runner/MosaicRunnerTransport.mm
    src/runtime/runner/MosaicRunnerControl.mm
    src/runtime/runner/MosaicRunnerResourceManager.mm
    src/runtime/runner/MosaicRunnerSlotCoordinator.mm
    # Runtime / graphics
    src/runtime/graphics/MosaicQtQPAStaging.mm
    src/runtime/graphics/MosaicMetalSurfaceView.mm
    # Runtime / input
    src/runtime/input/MosaicInputTransport.mm
    src/runtime/input/MosaicRemoteInputRouter.mm
    # Library / UI
    src/library/ui/MosaicAppDetailSheet.mm
    # Guest UI / console
    src/ui/guest/console/MosaicGuestConsoleController.mm
    src/ui/guest/console/MosaicGuestConsoleController+LiveConsole.mm
    src/ui/guest/console/MosaicGuestConsoleController+Lifecycle.mm
    src/ui/guest/console/MosaicGuestConsoleController+MenuBridge.mm
    src/ui/guest/console/MosaicGuestConsoleController+RemoteInput.mm
    src/ui/guest/console/MosaicGuestConsoleController+QtBridge.mm
    src/ui/guest/console/MosaicGuestConsoleController+QtWindows.mm
    # Terminal
    src/terminal/system/MosaicTerminalInputBridge.mm
    src/terminal/system/MosaicSystemTerminalController.mm
    # Diagnostics / logging
    src/diagnostics/logging/MosaicLogManager.mm
    src/diagnostics/logging/MosaicLogFiltering.mm
    src/diagnostics/logging/MosaicAppLogsController.mm
    src/diagnostics/logging/MosaicLogDetailController.mm
    src/diagnostics/logging/MosaicLogOverviewController.mm
    # Diagnostics / core
    src/diagnostics/core/MosaicDiagnosticsManager.mm
    # Diagnostics / UI
    src/diagnostics/ui/MosaicDiagnosticsController.mm
    # Diagnostics / graphics
    src/diagnostics/graphics/MosaicGraphicsRuntimeDiagnostics.mm
    # Shared UI / controls
    src/ui/shared/controls/MosaicOptionPickerController.mm
    # Settings / shell
    src/settings/shell/MosaicSettingsController.mm
    src/settings/shell/MosaicSettingsSidebarController.mm
    src/settings/shell/MosaicResponsiveSettingsController.mm
    # Settings / storage
    src/settings/sections/storage/MosaicStorageSettingsController.mm
    # Settings / library
    src/settings/sections/library/MosaicLibrarySettingsController.mm
    # Settings / appearance
    src/settings/sections/appearance/MosaicAppearanceSettingsController.mm
    # Diagnostics / performance
    src/diagnostics/performance/MosaicPerformanceHUD.mm
    src/diagnostics/performance/MosaicPerformanceCenterController.mm
    # Settings / performance
    src/settings/sections/performance/MosaicPerformanceSettingsController.mm
    # Accounts
    src/accounts/MosaicAccountService.mm
    src/accounts/MosaicBuiltInAccountProviders.mm
    src/accounts/MosaicAccountController.mm
    # Device Lab / bridge
    src/device-lab/bridge/MosaicDeviceLabBridge.mm
    src/device-lab/bridge/MosaicDeviceLabBootstrap.mm
    # Settings / Device Lab
    src/settings/sections/device-lab/MosaicDeviceLabSettingsController.mm
    # Desktop UI / appearance
    src/ui/desktop/appearance/MosaicDesktopAppearance.mm
    src/ui/desktop/appearance/MosaicDefaultWallpaperView.mm
    # Desktop UI / layout
    src/ui/desktop/layout/MosaicDesktopLayoutStore.mm
    src/ui/desktop/layout/MosaicDesktopIconGridView.mm
    src/ui/desktop/layout/MosaicDesktopCustomizeController.mm
    # Desktop UI / windowing
    src/ui/desktop/windowing/MosaicDesktopWindowView.mm
    src/ui/desktop/windowing/MosaicDesktopWindowView+WorkspaceState.mm
    src/ui/desktop/windowing/MosaicDesktopWindowView+MacChrome.mm
    src/ui/desktop/windowing/MosaicFullscreenGestureCoordinator.mm
    src/ui/desktop/windowing/MosaicWorkspaceCoordinator.mm
    src/ui/desktop/windowing/MosaicWorkspaceCoordinator+FullscreenSpaces.mm
    src/ui/desktop/windowing/MosaicWorkspaceCoordinator+AnimatedPaging.mm
    src/ui/desktop/windowing/MosaicExternalDisplayCoordinator.mm
    # Desktop UI / launch
    src/ui/desktop/launch/MosaicDesktopGuestLaunchCoordinator.mm
    # Desktop UI / shell
    src/ui/desktop/shell/MosaicDesktopController+GuestLifecycle.mm
    src/ui/desktop/shell/MosaicDesktopSystemWindowLifecycle.mm
    src/ui/desktop/shell/MosaicDesktopController+DockVisibility.mm
    src/ui/desktop/shell/MosaicDesktopController.mm
    src/ui/desktop/shell/MosaicDesktopExperienceController.mm
    src/ui/desktop/shell/MosaicDesktopExperienceController+SystemApps.mm
    # Shared UI / commands
    src/ui/shared/commands/MosaicCommandPaletteController.mm
    # Shared UI / activity
    src/ui/shared/activity/MosaicActivityCenter.mm
    # Compatibility / doctor
    src/compatibility/doctor/MosaicCompatibilityDoctor.mm
    src/compatibility/doctor/MosaicCompatibilityDoctorPickerController.mm
    # Filesystem / core
    src/filesystem/core/MosaicVirtualFileSystem.mm
    src/filesystem/core/MosaicVirtualFileSystem+Creation.mm
    # Filesystem / UI
    src/filesystem/ui/MosaicVFSDestinationPickerController.mm
    src/filesystem/ui/MosaicSystemFilesController.mm
    src/filesystem/ui/MosaicSystemFilesController+Enhancements.mm
    # Phone UI / files
    src/ui/phone/files/MosaicPhoneFilesController.mm
    # Phone UI / home
    src/ui/phone/home/MosaicPhoneHomeStore.mm
    src/ui/phone/home/MosaicPhoneHomeEditorController.mm
    # Desktop UI / dock
    src/ui/desktop/dock/MosaicDesktopDockView.mm
    src/ui/desktop/dock/MosaicDesktopDockView+VisibilityMenu.mm
    # Desktop UI / scene
    src/ui/desktop/scene/MosaicSceneDesktopExperienceController.mm
    src/ui/desktop/scene/MosaicSceneDesktopExperienceController+NativeFullscreen.mm
    # Phone UI / external control
    src/ui/phone/external-control/MosaicPhoneExternalControlController.mm
    # Phone UI / shell
    src/ui/phone/shell/MosaicPhoneController.mm
    src/ui/phone/shell/MosaicPhoneController+GuestLifecycle.mm
    src/ui/phone/shell/MosaicPhoneExperienceController.mm
    # Phone UI / scene
    src/ui/phone/scene/MosaicScenePhoneExperienceController.mm
    # Store / core
    src/store/core/MosaicStoreClient.mm
    # Store / UI
    src/store/ui/MosaicStoreAppDetailController.mm
    src/store/ui/MosaicStoreVisualPolish.mm
    src/store/ui/MosaicStoreController.mm
    # Shared UI / grid
    src/ui/shared/grid/MosaicGridController.mm
    src/ui/shared/grid/MosaicGridController+DesktopChrome.mm
    src/ui/shared/grid/MosaicGridController+ShortcutRouting.mm
    # Shared UI / shortcuts
    src/ui/shared/shortcuts/MosaicHomeShortcut.mm
    src/ui/shared/shortcuts/MosaicShortcutController.mm
)

set(MOSAIC_MOBILE_HOST_SWIFT_SOURCES
    ../../apple/MosaicShared/DeviceLabModels.swift
    ../../apple/MosaicShared/DeviceLabProtocol.swift
    ../../apple/MosaicShared/DeviceLabNetworking.swift
    ../../apple/MosaicShared/DeviceLabSession.swift
    src/device-lab/service/MosaicDeviceLabService.swift)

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
target_sources(mosaic_mobile_host PRIVATE
    src/runtime/runner/MosaicEmbeddedExit.c)

if(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
    target_sources(mosaic_mobile_host PRIVATE
        src/terminal/system/MosaicTerminalExtensionProcessBridge.swift)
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
        "${CMAKE_CURRENT_SOURCE_DIR}/include/device-lab/bridge/MosaicDeviceLab-Bridging-Header.h")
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
