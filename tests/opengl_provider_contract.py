#!/usr/bin/env python3
"""Architectural contracts for the canonical M8 OpenGL provider."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


class OpenGLProviderContracts(unittest.TestCase):
    def test_m8_owns_opengl_source_and_product_identity(self) -> None:
        project = (ROOT / "ios/MosaicAOT/project.yml").read_text()
        self.assertIn("MosaicOpenGLCompat:", project)
        self.assertIn("MosaicOpenGLCompat.m", project)
        self.assertIn("PRODUCT_NAME: M8", project)
        self.assertIn('LD_DYLIB_INSTALL_NAME: "@rpath/M8.framework/M8"', project)

    def test_mc_no_longer_owns_gl_or_cgl_exports(self) -> None:
        mc = (ROOT / "src/compatibility/shims/ios/appkit/MosaicMacOSCompat.m").read_text()
        self.assertNotIn("MOSAIC_GL_", mc)
        self.assertNotIn("CGLChoosePixelFormat", mc)
        self.assertNotIn("CGLReleasePixelFormat", mc)
        m8 = (ROOT / "src/compatibility/shims/ios/graphics/MosaicOpenGLCompat.m").read_text()
        self.assertIn("void glClear(", m8)
        self.assertIn("CGLChoosePixelFormat", m8)

    def test_mobile_packaging_does_not_replace_m8_with_mc_alias(self) -> None:
        packaging = (ROOT / "scripts/build_mobile_host.sh").read_text()
        self.assertNotIn('make_reexport_alias "$alias" MC com.apple.opengl', packaging)
        self.assertIn('if [ "$alias" = M8 ]; then', packaging)
        self.assertIn("M8 is an authoritative Xcode target", packaging)

    def test_shimgen_keeps_permanent_m8_generated_slot(self) -> None:
        shimgen = (ROOT / "tools/shimgen/shimgen.py").read_text()
        known_shims = shimgen.split("KNOWN_SHIMS = (", 1)[1].split(")", 1)[0]
        self.assertIn('"M8"', known_shims)


if __name__ == "__main__":
    unittest.main()
