# Explicit runtime sources. MosaicEmbeddedExit.c remains outside this list so
# Objective-C ARC options are not applied to the C translation unit.
list(APPEND MOSAIC_MOBILE_HOST_SOURCES
    src/runtime/core/MosaicRuntime.mm
    src/runtime/core/MosaicCompatibilityEngineBridge.mm
    src/runtime/core/MosaicRuntimeUpdateService.mm

    src/runtime/launch/MosaicLaunch.mm
    src/runtime/launch/MosaicLaunchValidation.mm
    src/runtime/launch/MosaicGuestPreparation.mm
    src/runtime/launch/MosaicLocalGuestExecution.mm
    src/runtime/launch/MosaicInstalledExecutableLauncher.mm

    src/runtime/runner/MosaicRunnerExecution.mm
    src/runtime/runner/MosaicRunnerTransport.mm
    src/runtime/runner/MosaicRunnerControl.mm
    src/runtime/runner/MosaicRunnerResourceManager.mm
    src/runtime/runner/MosaicRunnerSlotCoordinator.mm

    src/runtime/graphics/MosaicQtQPAStaging.mm
    src/runtime/graphics/MosaicQtQPAResolver.mm
    src/runtime/graphics/MosaicMetalSurfaceView.mm

    src/runtime/input/MosaicGuestInputView.mm
    src/runtime/input/MosaicInputTransport.mm
    src/runtime/input/MosaicRemoteInputRouter.mm
)

if(MOSAIC_BUILD_LEGACY32)
    list(APPEND MOSAIC_MOBILE_HOST_SOURCES
        src/runtime/legacy32/MosaicLegacy32Runtime.mm
        src/runtime/legacy32/MosaicLegacy32GuestPreparation.mm
        src/runtime/legacy32/MosaicObjC32HostRuntime.mm)
endif()

if(MOSAIC_ENABLE_EXPERIMENTAL_ANDROID)
    list(APPEND MOSAIC_MOBILE_HOST_SOURCES
        src/runtime/android/MosaicAndroidGuestSession.mm)
endif()

if(MOSAIC_ENABLE_STIKJIT)
    list(APPEND MOSAIC_MOBILE_HOST_SWIFT_SOURCES
        src/runtime/jit/MosaicStikJITBridge.swift)
endif()
