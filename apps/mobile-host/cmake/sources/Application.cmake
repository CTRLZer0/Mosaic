# Explicit application, terminal, tooling, account, and Device Lab sources.
list(APPEND MOSAIC_MOBILE_HOST_SOURCES
    src/app/bootstrap/main.mm
    src/app/bootstrap/MosaicStartupSetupController.mm
    src/diagnostics/storage/MosaicCompactStorageDeviceProbe.mm
    ../../src/platform/ios/MosaicSharedVFSStorage.m
    src/localization/MosaicLocalization.mm
    src/localization/MosaicLocalizationUI.mm

    src/browser/MosaicBrowserService.mm

    src/toolchain/MosaicToolchainManager.mm
    src/toolchain/MosaicToolchainRefreshScheduler.mm

    src/terminal/system/MosaicTerminalInputBridge.mm
    src/terminal/system/MosaicSystemTerminalController.mm

    src/accounts/MosaicAccountService.mm
    src/accounts/MosaicBuiltInAccountProviders.mm
    src/accounts/MosaicAccountController.mm

    src/device-lab/bridge/MosaicDeviceLabBridge.mm
    src/device-lab/bridge/MosaicDeviceLabBootstrap.mm
)

if(MOSAIC_ENABLE_XEC AND TARGET mosaicxec::benchmark)
    list(APPEND MOSAIC_MOBILE_HOST_SOURCES
        src/diagnostics/performance/MosaicXECDeviceBenchmark.mm)
endif()

list(APPEND MOSAIC_MOBILE_HOST_SWIFT_SOURCES
    ../../apple/MosaicShared/DeviceLabModels.swift
    ../../apple/MosaicShared/DeviceLabProtocol.swift
    ../../apple/MosaicShared/DeviceLabNetworking.swift
    ../../apple/MosaicShared/DeviceLabSession.swift
    src/device-lab/service/MosaicDeviceLabService.swift
    src/terminal/swiftterm/MosaicSwiftTermView.swift
)
