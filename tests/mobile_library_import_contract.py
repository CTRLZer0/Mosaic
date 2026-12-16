#!/usr/bin/env python3
"""Guard the mobile import boundaries used by the app library and progress UI."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1] / "apps" / "mobile-host" / "src"


class LibraryImportContract(unittest.TestCase):
    def test_import_persists_before_publishing_and_leaves_compaction_to_maintenance(self):
        library = (ROOT / "library/core/MosaicLibrary.mm").read_text(encoding="utf-8")
        imports = library.split("#pragma mark - Import", 1)[1].split("#pragma mark - Mutations", 1)[0]
        commit = imports.split("- (BOOL)installStagedBundle:", 1)[1].split(
            "- (MOSAICLibraryEntry*)importArchiveAtURL:", 1
        )[0]
        self.assertIn("return [self installStagedBundle:stagedBundle", imports)
        self.assertLess(commit.index("writeEntries:entries"), commit.index("_apps = entries"))
        self.assertNotIn("compactBundleAtURL:", imports)
        self.assertNotIn("indexBundleAtURL:backup", imports)

    def test_extraction_progress_cannot_round_up_to_import_completion(self):
        library = (ROOT / "library/core/MosaicLibrary.mm").read_text(encoding="utf-8")
        grid = (ROOT / "ui/shared/grid/MosaicGridController.mm").read_text(encoding="utf-8")
        self.assertIn("progress(itemIndex, urls.count, MIN(fraction, 0.99))", library)
        self.assertIn("if (progress && urls.count > 0 && failures.count == 0)", library)
        self.assertIn("if (completedItems < totalItems) percentage = MIN(percentage, 99);", grid)


if __name__ == "__main__":
    unittest.main()
