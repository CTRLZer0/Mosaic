#!/usr/bin/env python3
"""Architectural contracts for desktop-service compatibility providers."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class DesktopProviderContracts(unittest.TestCase):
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

    def test_packaging_preserves_authoritative_me(self) -> None:
        packaging = (ROOT / "scripts/build_mobile_host.sh").read_text()
        self.assertIn('elif [ "$alias" = ME ]; then', packaging)
        self.assertIn("ME is the canonical libcups.2 target", packaging)

    def test_audit_and_shimgen_use_me_identity(self) -> None:
        audit = (ROOT / "scripts/audit_guest_compatibility.py").read_text()
        self.assertIn('"libcups": "ME"', audit)
        shimgen = (ROOT / "tools/shimgen/shimgen.py").read_text()
        self.assertIn('"MC", "ME", "MH"', shimgen)


if __name__ == "__main__":
    unittest.main()
