#!/usr/bin/env python3
"""Architectural contracts for desktop-service compatibility providers."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class DesktopProviderContracts(unittest.TestCase):
    def test_m4_owns_disk_arbitration_surface_and_identity(self) -> None:
        project = (ROOT / "ios/MosaicAOT/project.yml").read_text()
        self.assertIn("MosaicDiskArbitrationCompat:", project)
        self.assertIn("MosaicDiskArbitrationCompat.c", project)
        self.assertIn("PRODUCT_NAME: M4", project)
        self.assertIn('LD_DYLIB_INSTALL_NAME: "@rpath/M4.framework/M4"', project)

        disk = (ROOT / "src/compatibility/shims/ios/storage/MosaicDiskArbitrationCompat.c").read_text()
        self.assertIn("MOSAIC_DA_STUB_FUNCTION(DASessionCreate)", disk)
        self.assertIn("MOSAIC_DA_STUB_FUNCTION(DADiskCopyDescription)", disk)
        self.assertIn("MOSAIC_DA_STUB_CONSTANT(kDADiskDescriptionVolumePathKey)", disk)

    def test_mc_does_not_own_disk_arbitration_exports(self) -> None:
        mc = (ROOT / "src/compatibility/shims/ios/appkit/MosaicMacOSCompat.m").read_text()
        self.assertNotIn("DASessionCreate", mc)
        self.assertNotIn("DADiskCopyDescription", mc)
        self.assertNotIn("kDADiskDescriptionVolumePathKey", mc)

    def test_m5_and_m6_own_input_hardware_surfaces(self) -> None:
        project = (ROOT / "ios/MosaicAOT/project.yml").read_text()
        self.assertIn("MosaicForceFeedbackCompat:", project)
        self.assertIn("PRODUCT_NAME: M5", project)
        self.assertIn('LD_DYLIB_INSTALL_NAME: "@rpath/M5.framework/M5"', project)
        self.assertIn("MosaicBluetoothCompat:", project)
        self.assertIn("PRODUCT_NAME: M6", project)
        self.assertIn('LD_DYLIB_INSTALL_NAME: "@rpath/M6.framework/M6"', project)

        force_feedback = (ROOT / "src/compatibility/shims/ios/input/MosaicForceFeedbackCompat.c").read_text()
        for symbol in (
            "FFCreateDevice", "FFDeviceGetForceFeedbackCapabilities",
            "FFDeviceGetForceFeedbackProperty", "FFDeviceGetForceFeedbackState",
            "FFDeviceSetForceFeedbackProperty", "FFEffectStart", "FFEffectStop",
        ):
            self.assertIn(f"{symbol}(", force_feedback)
        self.assertIn("MOSAIC_FF_NO_INTERFACE", force_feedback)
        bluetooth = (ROOT / "src/compatibility/shims/ios/hardware/MosaicBluetoothCompat.m").read_text()
        self.assertIn("MOSAIC_BLUETOOTH_STUB_CLASS(IOBluetoothDevice)", bluetooth)
        self.assertIn("IOBluetoothPreferenceSetControllerPowerState", bluetooth)

    def test_carbon_keyboard_layout_provider_exports_ansi_fallback(self) -> None:
        carbon = (ROOT / "src/compatibility/shims/ios/carbon/MosaicCarbonCompat.m").read_text()
        self.assertIn("KBGetLayoutType", carbon)
        self.assertIn("0x414E5349u", carbon)

    def test_mc_does_not_own_force_feedback_or_bluetooth(self) -> None:
        mc = (ROOT / "src/compatibility/shims/ios/appkit/MosaicMacOSCompat.m").read_text()
        self.assertNotIn("FFCreateDevice", mc)
        self.assertNotIn("FFEffectStart", mc)
        self.assertNotIn("IOBluetoothDevice", mc)
        self.assertNotIn("IOBluetoothPreferenceSetControllerPowerState", mc)

    def test_typed_desktop_services_have_dedicated_providers(self) -> None:
        providers = (
            ("MosaicApplicationServicesCompat", "M1", "appkit/MosaicApplicationServicesCompat.c", "AXObserverAddNotification", "ApplicationServices"),
            ("MosaicCoreWLANCompat", "M3", "network/MosaicCoreWLANCompat.m", "CWWiFiClient", "CoreWLAN"),
            ("MosaicOpenDirectoryCompat", "M7", "directory/MosaicOpenDirectoryCompat.m", "ODNode", "OpenDirectory"),
            ("MosaicScreenCaptureKitCompat", "MA", "media/MosaicScreenCaptureKitCompat.m", "SCStream", "ScreenCaptureKit"),
            ("MosaicSecurityInterfaceCompat", "MB", "security/MosaicSecurityInterfaceCompat.m", "SFCertificatePanel", "SecurityInterface"),
            ("MosaicServiceManagementCompat", "MD", "system/MosaicServiceManagementCompat.c", "SMJobBless", "ServiceManagement"),
            ("MosaicDiskManagementCompat", "MDM", "storage/MosaicDiskManagementCompat.m", "DMManager", "DiskManagement"),
            ("MosaicIconServicesCompat", "MIS", "icons/MosaicIconServicesCompat.m", "ISIcon", "IconServices"),
            ("MosaicOSAnalyticsCompat", "MOA", "diagnostics/MosaicOSAnalyticsCompat.m", "OSALegacyXform", "OSAnalytics"),
            ("MosaicPackageKitCompat", "MPK", "packages/MosaicPackageKitCompat.m", "PKInstallRequest", "PackageKit"),
            ("MosaicQuickLookCompat", "MQL", "quicklook/MosaicQuickLookCompat.m", "QLSeamlessDocumentOpener", "QuickLookUI"),
            ("MosaicSignpostSupportCompat", "MSP", "diagnostics/MosaicSignpostSupportCompat.m", "SignpostSupportObjectExtractor", "SignpostSupport"),
            ("MosaicViewBridgeCompat", "MVB", "viewbridge/MosaicViewBridgeCompat.m", "NSRemoteViewController", "ViewBridge"),
        )
        project = (ROOT / "ios/MosaicAOT/project.yml").read_text()
        packaging = (ROOT / "scripts/build_mobile_host.sh").read_text()
        audit = (ROOT / "scripts/audit_guest_compatibility.py").read_text()
        mc = (ROOT / "src/compatibility/shims/ios/appkit/MosaicMacOSCompat.m").read_text()
        shimgen = (ROOT / "tools/shimgen/shimgen.py").read_text()
        known_shims = shimgen.split("KNOWN_SHIMS = (", 1)[1].split(")", 1)[0]

        for target, provider, source, sentinel, component in providers:
            with self.subTest(provider=provider):
                self.assertIn(f"{target}:", project)
                self.assertIn(source, project)
                self.assertIn(f"PRODUCT_NAME: {provider}", project)
                self.assertIn(f'LD_DYLIB_INSTALL_NAME: "@rpath/{provider}.framework/{provider}"', project)
                self.assertIn(sentinel, (ROOT / "src/compatibility/shims/ios" / source).read_text())
                self.assertNotIn(sentinel, mc)
                self.assertIn(f'[ "$alias" = {provider} ]', packaging)
                self.assertIn(f'"{component}": "{provider}"', audit)
                self.assertIn(f'"{provider}"', known_shims)

    def test_me_owns_cups_surface_and_identity(self) -> None:
        project = (ROOT / "ios/MosaicAOT/project.yml").read_text()
        self.assertIn("MosaicCUPSCompat:", project)
        self.assertIn("MosaicCUPSCompat.c", project)
        self.assertIn("PRODUCT_NAME: ME", project)
        self.assertIn('LD_DYLIB_INSTALL_NAME: "@rpath/ME.framework/ME"', project)

        cups = (ROOT / "src/compatibility/shims/ios/printing/MosaicCUPSCompat.c").read_text()
        self.assertIn("MOSAIC_CUPS_STUB_FUNCTION(cupsLastError)", cups)
        self.assertIn("MOSAIC_CUPS_STUB_FUNCTION(ippNew)", cups)
        self.assertIn("MOSAIC_CUPS_STUB_FUNCTION(httpConnect2)", cups)

    def test_mc_does_not_own_cups_exports(self) -> None:
        mc = (ROOT / "src/compatibility/shims/ios/appkit/MosaicMacOSCompat.m").read_text()
        self.assertNotIn("cupsLastError", mc)
        self.assertNotIn("ippNew", mc)
        self.assertNotIn("httpConnect2", mc)

    def test_packaging_preserves_authoritative_m4(self) -> None:
        packaging = (ROOT / "scripts/build_mobile_host.sh").read_text()
        self.assertIn('if [ "$alias" = M4 ]; then', packaging)
        self.assertIn("M4 owns the DiskArbitration fallback ABI directly", packaging)

    def test_packaging_preserves_authoritative_m5_and_m6(self) -> None:
        packaging = (ROOT / "scripts/build_mobile_host.sh").read_text()
        self.assertIn('elif [ "$alias" = M5 ]; then', packaging)
        self.assertIn('elif [ "$alias" = M6 ]; then', packaging)

    def test_packaging_preserves_authoritative_me(self) -> None:
        packaging = (ROOT / "scripts/build_mobile_host.sh").read_text()
        self.assertIn('elif [ "$alias" = ME ]; then', packaging)
        self.assertIn("ME is the canonical libcups.2 target", packaging)

    def test_audit_and_shimgen_use_authoritative_identities(self) -> None:
        audit = (ROOT / "scripts/audit_guest_compatibility.py").read_text()
        self.assertIn('"DiskArbitration": "M4"', audit)
        self.assertIn('"ForceFeedback": "M5"', audit)
        self.assertIn('"IOBluetooth": "M6"', audit)
        self.assertIn('"OpenGL": "M8"', audit)
        self.assertIn('"libcups": "ME"', audit)
        for component, provider in (
            ("ApplicationServices", "M1"), ("Carbon", "M2"), ("CoreWLAN", "M3"),
            ("DiskArbitration", "M4"), ("ForceFeedback", "M5"), ("IOBluetooth", "M6"),
            ("OpenDirectory", "M7"), ("OpenGL", "M8"), ("ScreenCaptureKit", "MA"),
            ("SecurityInterface", "MB"), ("ServiceManagement", "MD"), ("libcups", "ME"),
        ):
            self.assertIn(f'"{component}": "{provider}"', audit)
            self.assertNotIn(f'"{provider}": "MC"', audit)

        shimgen = (ROOT / "tools/shimgen/shimgen.py").read_text()
        known_shims = shimgen.split("KNOWN_SHIMS = (", 1)[1].split(")", 1)[0]
        for provider in ("M1", "M2", "M3", "M4", "M5", "M6", "M7", "M8", "MA", "MB", "MD", "ME"):
            self.assertIn(f'"{provider}"', known_shims)


if __name__ == "__main__":
    unittest.main()
