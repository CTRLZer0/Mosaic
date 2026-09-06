/*
 * Mosaic — canonical IOBluetooth compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: M6.framework/M6 IOBluetooth fallback surface.
 */

#import <Foundation/Foundation.h>
#include <stdint.h>

#define MOSAIC_BLUETOOTH_STUB_CLASS(name) \
    @interface name : NSObject @end \
    @implementation name @end

MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothDevice)
MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothDeviceInquiry)
MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothHostController)
MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothL2CAPChannel)
MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothRFCOMMChannel)
MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothSDPServiceRecord)
MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothSDPUUID)

__attribute__((visibility("default")))
uintptr_t IOBluetoothPreferenceSetControllerPowerState(void) { return 0; }

#undef MOSAIC_BLUETOOTH_STUB_CLASS
