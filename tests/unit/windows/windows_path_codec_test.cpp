#include <mosaic/vfs/WindowsPathCodec.h>

#include <array>
#include <cassert>
#include <string_view>

int main() {
    using mosaic::vfs::decodeWindowsFilenameForDarwin;
    using mosaic::vfs::encodeDarwinFilenameForWindows;
    using mosaic::vfs::encodeDarwinRelativePathForWindows;
    using mosaic::vfs::requiresWindowsFilenameEncoding;

    constexpr std::array<std::string_view, 7> encodedNames = {
        "APR::Base64.3pm", "CON", "name.", "name ", "a?b", "~m~literal", "NUL.txt"};
    for (const auto name : encodedNames) {
        assert(requiresWindowsFilenameEncoding(name));
        const auto physical = encodeDarwinFilenameForWindows(name);
        assert(physical.starts_with("~m~"));
        const auto decoded = decodeWindowsFilenameForDarwin(physical);
        assert(decoded && *decoded == name);
    }

    assert(!requiresWindowsFilenameEncoding("Info.plist"));
    assert(encodeDarwinFilenameForWindows("Info.plist") == "Info.plist");

    const auto relative = encodeDarwinRelativePathForWindows(
        "../SDK/APR::Base64.3pm/./CON");
    assert(relative);
    assert(relative->starts_with("../SDK/~m~"));
    assert(relative->find("/./~m~") != std::string::npos);

    assert(!decodeWindowsFilenameForDarwin("~m~broken"));
    assert(!encodeDarwinRelativePathForWindows("/absolute/path"));
    return 0;
}
