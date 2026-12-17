#!/usr/bin/env python3
"""Guard the mobile import ordering, recovery, and progress UI contracts."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1] / "apps" / "mobile-host" / "src"


class LibraryImportContract(unittest.TestCase):
    def test_import_validates_and_persists_before_optional_compaction(self):
        library = (ROOT / "library/core/MosaicLibrary.mm").read_text(encoding="utf-8")
        persistence = library.split("#pragma mark - Persistence", 1)[1].split("#pragma mark - Import", 1)[0]
        imports = library.split("#pragma mark - Import", 1)[1].split("#pragma mark - Mutations", 1)[0]
        import_app = imports.split("- (MOSAICLibraryEntry*)importAppBundleAtURL:", 1)[1].split(
            "- (BOOL)installStagedBundle:", 1
        )[0]
        commit = imports.split("- (BOOL)installStagedBundle:", 1)[1].split(
            "- (MOSAICLibraryEntry*)importArchiveAtURL:", 1
        )[0]

        self.assertIn("@synchronized (self)", persistence)
        self.assertIn("MOSAICRecoverLibraryTransactions(", persistence)
        self.assertLess(
            import_app.index("MOSAICInspectAppleBundle("),
            import_app.index("installStagedBundle:stagedBundle"),
        )
        self.assertLess(
            import_app.index("installStagedBundle:stagedBundle"),
            import_app.index("compactBundleAtURL:installedBundle"),
        )
        self.assertIn("MOSAICInstallAndCompactLibraryBundle(", commit)
        self.assertLess(
            commit.index("installStep(lockError)"),
            commit.index("_apps = entries;"),
        )
        self.assertIn("writeEntries:entries", commit)
        self.assertNotIn("compactBundleAtURL:", commit)

    def test_extraction_progress_cannot_round_up_to_import_completion(self):
        library = (ROOT / "library/core/MosaicLibrary.mm").read_text(encoding="utf-8")
        grid = (ROOT / "ui/shared/grid/MosaicGridController.mm").read_text(encoding="utf-8")
        self.assertIn("progress(itemIndex, urls.count, MIN(fraction, 0.99))", library)
        self.assertIn("if (progress && urls.count > 0 && failures.count == 0)", library)
        self.assertIn("if (completedItems < totalItems) percentage = MIN(percentage, 99);", grid)


if __name__ == "__main__":
    unittest.main()
