#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "idevice.h"

#define CHECK(expr, msg)                                                     \
    do {                                                                     \
        struct IdeviceFfiError *_err = (expr);                               \
        if (_err != NULL) {                                                  \
            fprintf(stderr, "%s: %s\n", (msg), _err->message);               \
            return 1;                                                        \
        }                                                                    \
    } while (0)

int main(int argc, char **argv) {
    struct UsbmuxdAddrHandle *addr = NULL;
    struct UsbmuxdConnectionHandle *conn = NULL;
    struct UsbmuxdDeviceHandle **devices = NULL;
    int device_count = 0;
    struct IdeviceProviderHandle *provider = NULL;
    struct IdevicePairingFile *pairing_file = NULL;
    uint8_t *data = NULL;
    uintptr_t size = 0;

    if (argc < 2) {
        fprintf(stderr, "usage: pairtool <output-plist>\n");
        return 64;
    }

    CHECK(idevice_usbmuxd_default_addr_new(&addr), "default usbmuxd addr");
    CHECK(idevice_usbmuxd_new_default_connection(1, &conn), "usbmuxd connect");
    CHECK(idevice_usbmuxd_get_devices(conn, &devices, &device_count),
          "usbmuxd devices");
    conn = NULL;
    if (device_count < 1) {
        fprintf(stderr, "nessun dispositivo USB collegato\n");
        return 1;
    }

    for (int i = 0; i < device_count; ++i) {
        char *udid = idevice_usbmuxd_device_get_udid(devices[i]);
        uint32_t device_id = idevice_usbmuxd_device_get_device_id(devices[i]);
        uint8_t over_usb = idevice_usbmuxd_device_get_connection_type(devices[i]);
        printf("device %d: udid=%s id=%u usb=%u\n", i,
               udid ? udid : "?", device_id, over_usb);
        free(udid);
    }

    char *target_udid = idevice_usbmuxd_device_get_udid(devices[0]);
    uint32_t target_id = idevice_usbmuxd_device_get_device_id(devices[0]);
    CHECK(usbmuxd_provider_new(addr, 1, target_udid, target_id, "mosaic-pairtool",
                               &provider),
          "provider");
    addr = NULL;

    CHECK(idevice_provider_get_pairing_file(provider, &pairing_file),
          "pairing");

    CHECK(idevice_pairing_file_serialize(pairing_file, &data, &size),
          "serialize");

    FILE *out = fopen(argv[1], "wb");
    if (!out) {
        fprintf(stderr, "impossibile aprire %s\n", argv[1]);
        return 1;
    }
    fwrite(data, 1, size, out);
    fclose(out);

    printf("pairing file scritto: %s (%zu byte) per UDID %s\n", argv[1],
           (size_t)size, target_udid);

    idevice_data_free(data, size);
    idevice_pairing_file_free(pairing_file);
    idevice_usbmuxd_device_list_free(devices, device_count);
    idevice_provider_free(provider);
    free(target_udid);
    return 0;
}
