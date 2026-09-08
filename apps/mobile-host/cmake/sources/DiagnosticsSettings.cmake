# Explicit diagnostics and settings sources.
list(APPEND MOSAIC_MOBILE_HOST_SOURCES
    src/diagnostics/logging/MosaicLogManager.mm
    src/diagnostics/logging/MosaicLogFiltering.mm
    src/diagnostics/logging/MosaicAppLogsController.mm
    src/diagnostics/logging/MosaicLogDetailController.mm
    src/diagnostics/logging/MosaicLogOverviewController.mm
    src/diagnostics/core/MosaicDiagnosticsManager.mm
    src/diagnostics/ui/MosaicDiagnosticsController.mm
    src/diagnostics/ui/MosaicGuestCrashReporter.mm
    src/diagnostics/graphics/MosaicGraphicsRuntimeDiagnostics.mm
    src/diagnostics/performance/MosaicPerformanceHUD.mm
    src/diagnostics/performance/MosaicPerformanceCenterController.mm

    src/settings/shell/MosaicSettingsController.mm
    src/settings/shell/MosaicSettingsSidebarController.mm
    src/settings/shell/MosaicSettingsIconStyle.mm
    src/settings/shell/MosaicResponsiveSettingsController.mm
    src/settings/sections/keyboard/MosaicKeyboardSettingsController.mm
    src/settings/sections/runtime/MosaicRuntimeSettingsController.mm
    src/settings/sections/storage/MosaicStorageSettingsController.mm
    src/settings/sections/library/MosaicLibrarySettingsController.mm
    src/settings/sections/legal/MosaicLegalNoticesController.mm
    src/settings/sections/appearance/MosaicAppearanceSettingsController.mm
    src/settings/sections/performance/MosaicPerformanceSettingsController.mm
    src/settings/sections/device-lab/MosaicDeviceLabSettingsController.mm
)
