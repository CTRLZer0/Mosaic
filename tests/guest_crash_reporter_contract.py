#!/usr/bin/env python3
"""Source contracts for Mosaic guest crash capture and presentation."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1]


def source(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


class GuestCrashReporterContracts(unittest.TestCase):
    def test_reporter_consumes_runner_fatal_signal_records(self) -> None:
        reporter = source(
            "apps/mobile-host/src/diagnostics/ui/MosaicGuestCrashReporter.mm"
        )
        self.assertIn('[MosaicRunner] guest fatal signal:', reporter)
        self.assertIn('[MosaicRunner] guest fault signal=', reporter)
        self.assertIn('[MosaicRunner] crash backtrace:', reporter)
        self.assertIn('MOSAIC_GUEST_EXECUTABLE_PATH=', reporter)
        self.assertIn('MOSAIC_RUNNER_SLOT=', reporter)
        self.assertIn('MOSAIC_RUNNER_GENERATION=', reporter)

    def test_report_is_classic_apple_style_but_identified_as_mosaic(self) -> None:
        reporter = source(
            "apps/mobile-host/src/diagnostics/ui/MosaicGuestCrashReporter.mm"
        )
        self.assertIn('Mosaic Guest Crash Report (Apple-style)', reporter)
        self.assertIn('Process:               ', reporter)
        self.assertIn('Exception Type:        ', reporter)
        self.assertIn('Termination Reason:    SIGNAL', reporter)
        self.assertIn('Guest Faulting Thread Crashed:', reporter)
        self.assertIn('Binary Images:', reporter)
        self.assertIn('Raw Mosaic fatal-signal record', reporter)
        self.assertIn('stringByAppendingPathComponent:@"CrashReports"', reporter)
        self.assertIn('@"%@-%@.crash"', reporter)

    def test_crash_dialog_is_shareable_and_ipad_safe(self) -> None:
        reporter = source(
            "apps/mobile-host/src/diagnostics/ui/MosaicGuestCrashReporter.mm"
        )
        self.assertIn('si è chiusa inaspettatamente', reporter)
        self.assertIn('@"Mostra dettagli"', reporter)
        self.assertIn('@"Copia report"', reporter)
        self.assertIn('@"Condividi…"', reporter)
        self.assertIn('UIActivityViewController', reporter)
        self.assertIn('popoverPresentationController.sourceView', reporter)
        self.assertIn('UIPasteboard.generalPasteboard.string = reportText', reporter)

    def test_reporter_reuses_log_and_diagnostics_infrastructure(self) -> None:
        cmake = source("apps/mobile-host/cmake/sources/DiagnosticsSettings.cmake")
        reporter = source(
            "apps/mobile-host/src/diagnostics/ui/MosaicGuestCrashReporter.mm"
        )
        self.assertIn('src/diagnostics/ui/MosaicGuestCrashReporter.mm', cmake)
        self.assertIn('MOSAICLogSessionDidEndNotification', reporter)
        self.assertIn('MOSAICDiagnosticsManager.sharedManager', reporter)
        self.assertIn('recordBreadcrumb:', reporter)


if __name__ == "__main__":
    unittest.main()
