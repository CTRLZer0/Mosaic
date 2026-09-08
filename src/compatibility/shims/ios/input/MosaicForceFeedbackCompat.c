/*
 * Mosaic — canonical ForceFeedback compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: M5.framework/M5 ForceFeedback fallback surface.
 *
 * iOS has no desktop ForceFeedback.framework. Expose the complete public
 * macOS API with ABI-correct signatures and report E_NOINTERFACE instead of
 * pretending unsupported haptics succeeded. Callers such as SDL/Chromium can
 * then fall back to GameController/CoreHaptics without reading fake outputs.
 */

#include <stddef.h>
#include <stdint.h>

typedef int32_t HRESULT;
typedef uint32_t io_service_t;
typedef void* FFDeviceObjectReference;
typedef void* FFEffectObjectReference;
typedef const void* CFUUIDRef;
typedef uint32_t FFProperty;
typedef uint32_t FFState;
typedef uint32_t FFCommandFlag;
typedef uint32_t FFCooperativeLevelFlag;
typedef uint32_t FFEffectParameterFlag;
typedef uint32_t FFEffectStartFlag;
typedef uint32_t FFEffectStatusFlag;
typedef size_t IOByteCount;
typedef struct FFCAPABILITIES FFCAPABILITIES;
typedef struct FFEFFECT FFEFFECT;
typedef struct FFEFFESCAPE FFEFFESCAPE;

#define MOSAIC_FF_EXPORT __attribute__((visibility("default")))
#define MOSAIC_FF_NO_INTERFACE ((HRESULT)(int32_t)0x80004002u)
#define MOSAIC_FF_OK ((HRESULT)0)

MOSAIC_FF_EXPORT HRESULT FFIsForceFeedback(io_service_t hidDevice) {
    (void)hidDevice;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFCreateDevice(
    io_service_t hidDevice, FFDeviceObjectReference* deviceReference) {
    (void)hidDevice;
    if (deviceReference != NULL) *deviceReference = NULL;
    return MOSAIC_FF_NO_INTERFACE;
}
MOSAIC_FF_EXPORT HRESULT FFReleaseDevice(FFDeviceObjectReference deviceReference) {
    (void)deviceReference;
    return MOSAIC_FF_OK;
}

MOSAIC_FF_EXPORT HRESULT FFDeviceGetForceFeedbackCapabilities(
    FFDeviceObjectReference deviceReference, FFCAPABILITIES* capabilities) {
    (void)deviceReference; (void)capabilities;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFDeviceGetForceFeedbackProperty(
    FFDeviceObjectReference deviceReference, FFProperty property,
    void* value, IOByteCount valueSize) {
    (void)deviceReference; (void)property; (void)value; (void)valueSize;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFDeviceSetForceFeedbackProperty(
    FFDeviceObjectReference deviceReference, FFProperty property, void* value) {
    (void)deviceReference; (void)property; (void)value;
    return MOSAIC_FF_NO_INTERFACE;
}
MOSAIC_FF_EXPORT HRESULT FFDeviceGetForceFeedbackState(
    FFDeviceObjectReference deviceReference, FFState* state) {
    (void)deviceReference; (void)state;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFDeviceSendForceFeedbackCommand(
    FFDeviceObjectReference deviceReference, FFCommandFlag flags) {
    (void)deviceReference; (void)flags;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFDeviceSetCooperativeLevel(
    FFDeviceObjectReference deviceReference, void* taskIdentifier,
    FFCooperativeLevelFlag flags) {
    (void)deviceReference; (void)taskIdentifier; (void)flags;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFDeviceEscape(
    FFDeviceObjectReference deviceReference, FFEFFESCAPE* escape) {
    (void)deviceReference; (void)escape;
    return MOSAIC_FF_NO_INTERFACE;
}
MOSAIC_FF_EXPORT HRESULT FFDeviceCreateEffect(
    FFDeviceObjectReference deviceReference, CFUUIDRef effectType,
    FFEFFECT* effectDefinition, FFEffectObjectReference* effectReference) {
    (void)deviceReference; (void)effectType; (void)effectDefinition;
    if (effectReference != NULL) *effectReference = NULL;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFDeviceReleaseEffect(
    FFDeviceObjectReference deviceReference, FFEffectObjectReference effectReference) {
    (void)deviceReference; (void)effectReference;
    return MOSAIC_FF_OK;
}

MOSAIC_FF_EXPORT HRESULT FFEffectDownload(FFEffectObjectReference effectReference) {
    (void)effectReference;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFEffectUnload(FFEffectObjectReference effectReference) {
    (void)effectReference;
    return MOSAIC_FF_OK;
}
MOSAIC_FF_EXPORT HRESULT FFEffectEscape(
    FFEffectObjectReference effectReference, FFEFFESCAPE* escape) {
    (void)effectReference; (void)escape;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFEffectGetEffectStatus(
    FFEffectObjectReference effectReference, FFEffectStatusFlag* flags) {
    (void)effectReference; (void)flags;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFEffectGetParameters(
    FFEffectObjectReference effectReference, FFEFFECT* effect,
    FFEffectParameterFlag flags) {
    (void)effectReference; (void)effect; (void)flags;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFEffectSetParameters(
    FFEffectObjectReference effectReference, FFEFFECT* effect,
    FFEffectParameterFlag flags) {
    (void)effectReference; (void)effect; (void)flags;
    return MOSAIC_FF_NO_INTERFACE;
}
MOSAIC_FF_EXPORT HRESULT FFEffectStart(
    FFEffectObjectReference effectReference, uint32_t iterations,
    FFEffectStartFlag flags) {
    (void)effectReference; (void)iterations; (void)flags;
    return MOSAIC_FF_NO_INTERFACE;
}

MOSAIC_FF_EXPORT HRESULT FFEffectStop(FFEffectObjectReference effectReference) {
    (void)effectReference;
    return MOSAIC_FF_OK;
}

// Present on older SDKs/documentation as the effect-object disposal entrypoint.
MOSAIC_FF_EXPORT HRESULT FFReleaseEffect(FFEffectObjectReference effectReference) {
    (void)effectReference;
    return MOSAIC_FF_OK;
}

#undef MOSAIC_FF_OK
#undef MOSAIC_FF_NO_INTERFACE
#undef MOSAIC_FF_EXPORT
