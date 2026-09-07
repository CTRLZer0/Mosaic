#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../src/runtime/providers/archive-tools/ArchiveToolsProvider.cpp"
#include <cassert>
#include <iostream>
static void archiveAt(const fs::path& path, const char* name, const char* link = nullptr) {
    auto* output = archive_write_new();
    assert(archive_write_set_format_pax_restricted(output) == ARCHIVE_OK);
    assert(archive_write_add_filter_gzip(output) == ARCHIVE_OK);
    assert(archive_write_open_filename(output, path.c_str()) == ARCHIVE_OK);
    auto* item = archive_entry_new();
    archive_entry_set_pathname(item, name);
    archive_entry_set_filetype(item, link ? AE_IFLNK : AE_IFREG);
    archive_entry_set_perm(item, 0755);
    archive_entry_set_size(item, link ? 0 : 5);
    if (link) archive_entry_set_symlink(item, link);
    assert(archive_write_header(output, item) == ARCHIVE_OK);
    if (!link) assert(archive_write_data(output, "hello", 5) == 5);
    archive_entry_free(item);
    assert(archive_write_close(output) == ARCHIVE_OK);
    archive_write_free(output);
}
int main() {
    char name[] = "/tmp/mosaic-archive-test.XXXXXX";
    assert(mkdtemp(name));
    const fs::path root = fs::canonical(name), before = fs::current_path();
    fs::create_directory(root / "out");
    archiveAt(root / "ok.tgz", "bin/tool");
    setenv("MOSAIC_CLI_ROOT", root.c_str(), 1);
    assert(extractArchive("/ok.tgz", "/out", false) == 0);
    assert(fs::file_size(root / "out/bin/tool") == 5);
    assert((fs::status(root / "out/bin/tool").permissions() & fs::perms::owner_exec) != fs::perms::none);
    archiveAt(root / "bad.tgz", "../escape");
    assert(extractArchive("/bad.tgz", "/out", false) != 0);
    assert(!fs::exists(root / "escape"));
    archiveAt(root / "link.tgz", "escape", "../../outside");
    assert(extractArchive("/link.tgz", "/out", false) != 0);
    { std::ofstream invalid(root / "invalid.tgz"); invalid << "invalid"; }
    assert(extractArchive("/invalid.tgz", "/out", false) != 0);
    assert(fs::current_path() == before);
    fs::remove_all(root);
    std::cout << "Archive provider: gzip extraction, VFS paths, permissions and unsafe entries passed\n";
}
