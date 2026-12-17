// Mosaic — Win32 CoreText provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CoreTextProvider.h"
#include "windows/Win32CoreFoundationRuntime.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/appkit/SceneGraphicsContext.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/graphics/SoftwareSceneRenderer.h>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

double bitsToDouble(uint64_t bits) {
    double value = 0.0;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

uint64_t doubleToBits(double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}
}

int main() {
    namespace runtime = mosaic::runtime::detail;

    require(runtime::isWin32CoreTextInstallName("CoreText"),
            "CoreText install name is recognized");
    require(runtime::isWin32CoreTextInstallName(
                "/System/Library/Frameworks/CoreText.framework/CoreText"),
            "absolute CoreText install name is recognized");
    require(runtime::isWin32CoreTextInstallName("@rpath/MX.framework/MX"),
            "MX compatibility install name is recognized");
    require(!runtime::isWin32CoreTextInstallName("Foundation"),
            "unrelated frameworks are not CoreText");

    uint64_t attributeSlot = 0;
    bool handled = false;
    auto status = runtime::resolveWin32CoreTextProviderSymbol(
        "_kCTFontAttributeName", attributeSlot, handled);
    require(status && handled && attributeSlot != 0,
            "kCTFontAttributeName data symbol resolves");
    const uint64_t attributeKey =
        *reinterpret_cast<const uint64_t*>(attributeSlot);
    std::string attributeText;
    mosaic::exec::AArch64GuestServiceCallFrame stringFrame;
    require(attributeKey != 0 &&
                runtime::win32CoreFoundationStringValue(
                    stringFrame, attributeKey, attributeText) &&
                attributeText == "NSFont",
            "kCTFontAttributeName is the NSFont attribute key");

    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    const auto cfData = runtime::win32CoreFoundationRuntimeData();
    require(cfData.arenaAddress != 0 && cfData.arenaSize != 0,
            "CoreFoundation guest arena is available");
    alignas(16) std::array<uint8_t, 256> scratch{};

    auto memoryFor = [&]() {
        std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
            bridge.memoryRegion(),
            {cfData.arenaAddress,
             reinterpret_cast<uint8_t*>(cfData.arenaAddress),
             cfData.arenaSize,
             mosaic::exec::GuestMemoryAccess::Read |
                 mosaic::exec::GuestMemoryAccess::Write},
            {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(),
             scratch.size(),
             mosaic::exec::GuestMemoryAccess::Read |
                 mosaic::exec::GuestMemoryAccess::Write}};
        return memory;
    };

    auto invoke = [&](std::string_view symbol,
                      std::array<uint64_t, 8> arguments,
                      size_t argumentCount,
                      std::array<double, 8> vectors = {},
                      size_t vectorCount = 0) {
        uint64_t entry = 0;
        bool callHandled = false;
        auto bindStatus = runtime::bindWin32CoreTextProviderSymbol(
            symbol, bridge, entry, callHandled);
        require(bindStatus && callHandled && entry != 0,
                "CoreText symbol binds");
        auto memory = memoryFor();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = arguments;
        call.argumentCount = argumentCount;
        for (size_t index = 0; index < vectorCount && index < 8; ++index) {
            call.vectorArguments[index][0] = doubleToBits(vectors[index]);
            call.vectorArguments[index][1] = 0;
        }
        call.vectorArgumentCount = vectorCount;
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        auto invokeStatus = executor->invoke(call, memory, result);
        if (!invokeStatus) {
            std::cerr << symbol << ": " << invokeStatus.message << '\n';
        }
        require(static_cast<bool>(invokeStatus),
                "CoreText trampoline executes");
        return result;
    };

    // Direct dispatcher helper for ABI results beyond x0/v0 (CFRange in
    // x0/x1 and CGRect in v0-v3). It binds the symbol as the first service on
    // a fresh bridge and dispatches the typed frame without JIT execution.
    const std::vector<mosaic::exec::AArch64GuestMemoryRegion> directMemory{
        {cfData.arenaAddress,
         reinterpret_cast<uint8_t*>(cfData.arenaAddress), cfData.arenaSize,
         mosaic::exec::GuestMemoryAccess::Read |
             mosaic::exec::GuestMemoryAccess::Write},
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(),
         scratch.size(),
         mosaic::exec::GuestMemoryAccess::Read |
             mosaic::exec::GuestMemoryAccess::Write}};
    auto dispatchDirect = [&](std::string_view symbol, uint64_t arg0,
                              uint64_t arg1) {
        mosaic::exec::AArch64HostCallBridge direct;
        uint64_t entry = 0;
        bool callHandled = false;
        auto bindStatus = runtime::bindWin32CoreTextProviderSymbol(
            symbol, direct, entry, callHandled);
        require(bindStatus && callHandled && entry != 0,
                "CoreText symbol binds for direct dispatch");
        mosaic::exec::AArch64GuestServiceCallFrame frame;
        frame.memory = std::span<
            const mosaic::exec::AArch64GuestMemoryRegion>(
            directMemory.data(), directMemory.size());
        frame.generalPurpose[0] = arg0;
        frame.generalPurpose[1] = arg1;
        auto dispatchStatus = direct.dispatch(
            mosaic::exec::AArch64HostCallBridge::kFirstService, frame);
        require(static_cast<bool>(dispatchStatus),
                "CoreText direct dispatch executes");
        return frame;
    };

    // ---- CTFont creation and queries ------------------------------------
    const uint64_t namedFontToken =
        runtime::win32CoreFoundationCreateString("Menlo-Bold", true);
    require(namedFontToken != 0, "font name string is allocated");
    const uint64_t namedFont = invoke(
        "_CTFontCreateWithName", {namedFontToken, 0, 0}, 1,
        {24.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}, 1).x0;
    require(namedFont != 0, "CTFontCreateWithName returns a font token");

    const auto sizeResult = invoke("_CTFontGetSize", {namedFont}, 1);
    require(std::abs(bitsToDouble(sizeResult.v0[0]) - 24.0) < 1e-9,
            "CTFontGetSize returns the requested point size");

    const double ascent = bitsToDouble(
        invoke("_CTFontGetAscent", {namedFont}, 1).v0[0]);
    const double descent = bitsToDouble(
        invoke("_CTFontGetDescent", {namedFont}, 1).v0[0]);
    const double leading = bitsToDouble(
        invoke("_CTFontGetLeading", {namedFont}, 1).v0[0]);
    const double capHeight = bitsToDouble(
        invoke("_CTFontGetCapHeight", {namedFont}, 1).v0[0]);
    const double xHeight = bitsToDouble(
        invoke("_CTFontGetXHeight", {namedFont}, 1).v0[0]);
    const double lineHeight = static_cast<double>(
        mosaic::graphics::SoftwareSceneRenderer::textLineHeight(24.0));
    require(ascent > 0.0 && descent > 0.0 && leading >= 0.0,
            "font ascender/descender/leading metrics are positive");
    require(std::abs((ascent + descent + leading) - lineHeight) < 1e-6,
            "font metrics span the portable scene line height");
    require(capHeight > 0.0 && capHeight <= ascent + 1e-9,
            "cap height is bounded by the ascender");
    require(xHeight > 0.0 && xHeight <= capHeight + 1e-9,
            "x-height is bounded by the cap height");

    const uint64_t namedTraits =
        invoke("_CTFontGetSymbolicTraits", {namedFont}, 1).x0;
    require((namedTraits & (1ULL << 1)) != 0,
            "Bold font name maps to the bold symbolic trait");

    const auto traitsCopy = invoke(
        "_CTFontCreateCopyWithSymbolicTraits",
        {namedFont, 0, 1ULL << 0, 1ULL << 0}, 4, {0.0}, 1).x0;
    require(traitsCopy != 0, "CTFontCreateCopyWithSymbolicTraits returns a font");
    require((invoke("_CTFontGetSymbolicTraits", {traitsCopy}, 1).x0 &
             (1ULL << 0)) != 0,
            "symbolic trait copy applies the requested trait");
    require(std::abs(bitsToDouble(
                        invoke("_CTFontGetSize", {traitsCopy}, 1).v0[0]) -
                    24.0) < 1e-9,
            "symbolic trait copy preserves size when size is zero");

    const uint64_t familyToken =
        runtime::win32CoreFoundationCreateString("Georgia", true);
    const uint64_t familyCopy = invoke(
        "_CTFontCreateCopyWithFamily", {namedFont, 0, familyToken}, 3,
        {0.0}, 1).x0;
    require(familyCopy != 0, "CTFontCreateCopyWithFamily returns a font");
    const uint64_t familyNameToken =
        invoke("_CTFontCopyFamilyName", {familyCopy}, 1).x0;
    std::string familyName;
    require(familyNameToken != 0 &&
                runtime::win32CoreFoundationStringValue(
                    stringFrame, familyNameToken, familyName) &&
                familyName == "Georgia",
            "family copy reports the requested family name");

    const uint64_t postScriptToken =
        invoke("_CTFontCopyPostScriptName", {namedFont}, 1).x0;
    std::string postScriptName;
    require(postScriptToken != 0 &&
                runtime::win32CoreFoundationStringValue(
                    stringFrame, postScriptToken, postScriptName) &&
                postScriptName == "Menlo-Bold",
            "postscript name is preserved on the font token");

    const uint64_t systemFont = invoke(
        "_CTFontCreateUIFontForLanguage", {3, 0}, 2, {0.0}, 1).x0;
    require(systemFont != 0, "CTFontCreateUIFontForLanguage returns a font");
    require(std::abs(bitsToDouble(
                        invoke("_CTFontGetSize", {systemFont}, 1).v0[0]) -
                    13.0) < 1e-9,
            "emphasized UI font defaults to the portable 13pt size");
    require((invoke("_CTFontGetSymbolicTraits", {systemFont}, 1).x0 &
             (1ULL << 1)) != 0,
            "emphasized UI font maps to a bold weight/trait");
    require(invoke("_CTFontCreateUIFontForLanguage", {0xFFFFFFFFULL, 0}, 2,
                   {12.0}, 1).x0 == 0,
            "kCTFontUIFontNone stays null");

    const uint64_t fallbackFont = invoke(
        "_CTFontCreateWithNameAndOptions", {0, 0, 0}, 3, {0.0}, 1).x0;
    require(fallbackFont != 0, "null font name still yields a font token");
    require(std::abs(bitsToDouble(
                        invoke("_CTFontGetSize", {fallbackFont}, 1).v0[0]) -
                    13.0) < 1e-9,
            "unknown font defaults to 13pt Helvetica");

    const uint64_t cascadeFont = invoke(
        "_CTFontCreateForString", {namedFont, 0, 0, 0}, 4).x0;
    require(cascadeFont != 0, "CTFontCreateForString returns a font token");
    require(std::abs(bitsToDouble(
                        invoke("_CTFontGetSize", {cascadeFont}, 1).v0[0]) -
                    24.0) < 1e-9,
            "CTFontCreateForString preserves the current font size");

    require(invoke("_CTFontGetTypeID", {}, 0).x0 != 0,
            "CTFontGetTypeID returns a stable type id");
    require(invoke("_CTLineGetTypeID", {}, 0).x0 != 0,
            "CTLineGetTypeID returns a stable type id");

    // ---- CTLine creation, metrics and drawing ---------------------------
    constexpr std::string_view kLineText = "Hello, CoreText";
    constexpr uint64_t kExpectedGlyphCount = 15;
    const uint64_t textToken =
        runtime::win32CoreFoundationCreateString(kLineText, true);
    require(textToken != 0, "text string is allocated");
    const uint64_t line = invoke(
        "_CTLineCreateWithAttributedString", {textToken}, 1).x0;
    require(line != 0, "CTLineCreateWithAttributedString returns a line token");
    require(invoke("_CTLineGetGlyphCount", {line}, 1).x0 ==
                kExpectedGlyphCount,
            "CTLineGetGlyphCount counts the line characters");

    const double expectedWidth = static_cast<double>(
        mosaic::graphics::SoftwareSceneRenderer::measureTextWidth(
            kLineText, 13.0));
    require(expectedWidth > 0.0, "portable scene text has a positive width");
    const uint64_t scratchAddress =
        reinterpret_cast<uint64_t>(scratch.data());
    std::memset(scratch.data(), 0, 32);
    const auto boundsResult = invoke(
        "_CTLineGetTypographicBounds",
        {line, scratchAddress, scratchAddress + 8, scratchAddress + 16}, 4);
    require(std::abs(bitsToDouble(boundsResult.v0[0]) - expectedWidth) < 1e-6,
            "CTLineGetTypographicBounds returns the portable line width");
    double outAscent = 0.0;
    double outDescent = 0.0;
    double outLeading = 0.0;
    std::memcpy(&outAscent, scratch.data(), sizeof(outAscent));
    std::memcpy(&outDescent, scratch.data() + 8, sizeof(outDescent));
    std::memcpy(&outLeading, scratch.data() + 16, sizeof(outLeading));
    const double expectedLineHeight = static_cast<double>(
        mosaic::graphics::SoftwareSceneRenderer::textLineHeight(13.0));
    require(outAscent > 0.0 && outDescent > 0.0 && outLeading >= 0.0,
            "CTLineGetTypographicBounds writes valid metrics");
    require(std::abs((outAscent + outDescent + outLeading) -
                     expectedLineHeight) < 1e-6,
            "line metrics span the portable scene line height");

    const auto rectFrame = dispatchDirect("_CTLineGetBoundsWithOptions",
                                          line, 0);
    const double rectX = bitsToDouble(rectFrame.vectors[0][0]);
    const double rectY = bitsToDouble(rectFrame.vectors[1][0]);
    const double rectWidth = bitsToDouble(rectFrame.vectors[2][0]);
    const double rectHeight = bitsToDouble(rectFrame.vectors[3][0]);
    require(rectX == 0.0 && rectY <= 0.0, "line bounds origin is at baseline");
    require(std::abs(rectWidth - expectedWidth) < 1e-6,
            "CTLineGetBoundsWithOptions reports the line width");
    require(rectHeight > 0.0,
            "CTLineGetBoundsWithOptions reports a positive line height");
    const auto invalidRectFrame =
        dispatchDirect("_CTLineGetBoundsWithOptions", 0, 0);
    require(std::isinf(bitsToDouble(invalidRectFrame.vectors[0][0])) &&
                bitsToDouble(invalidRectFrame.vectors[2][0]) == 0.0,
            "invalid line bounds return CGRectNull");

    const auto rangeFrame = dispatchDirect("_CTLineGetStringRange", line, 0);
    require(rangeFrame.generalPurpose[0] == 0 &&
                rangeFrame.generalPurpose[1] == kExpectedGlyphCount,
            "CTLineGetStringRange reports the UTF-16 line range");

    require(invoke("_CTLineCreateWithAttributedString", {0}, 1).x0 == 0,
            "null attributed string yields a null line");
    const uint64_t unreadableLine = invoke(
        "_CTLineCreateWithAttributedString", {0x12345678ULL}, 1).x0;
    require(unreadableLine != 0 &&
                invoke("_CTLineGetGlyphCount", {unreadableLine}, 1).x0 == 0,
            "unreadable attributed string yields a safe empty line");

    const auto context = mosaic::appkit::createSceneGraphicsContext();
    require(context != 0, "scene graphics context is created");
    require(invoke("_CTLineDraw", {line, context}, 2).x0 == 0,
            "CTLineDraw draws through a valid scene context");
    mosaic::appkit::setCurrentSceneGraphicsContext(context);
    require(invoke("_CTLineDraw", {line, 0}, 2).x0 == 0,
            "CTLineDraw falls back to the current scene context");
    require(invoke("_CTLineDraw", {0, context}, 2).x0 == 0,
            "CTLineDraw ignores a null line");
    mosaic::appkit::setCurrentSceneGraphicsContext(0);
    require(invoke("_CTLineDraw", {line, context}, 2).x0 == 0,
            "CTLineDraw without a current context stays safe");
    mosaic::appkit::releaseSceneGraphicsContext(context);

    require(invoke("_CTFontManagerRegisterFontsForURL", {0, 0, 0}, 3).x0 == 1,
            "font registration remains a successful no-op");

    uint64_t unknownAddress = 0;
    bool unknownHandled = true;
    status = runtime::bindWin32CoreTextProviderSymbol(
        "_DefinitelyMissingCoreTextSymbol", bridge, unknownAddress,
        unknownHandled);
    require(status && !unknownHandled && unknownAddress == 0,
            "unknown non-CoreText symbols stay fail-closed");

    std::cout << "Win32 CoreText provider contracts passed\n";
    return 0;
}
