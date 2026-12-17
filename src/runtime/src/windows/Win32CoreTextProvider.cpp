// Mosaic — Win32 CoreText/MX provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreTextProvider.h"

#if defined(_WIN32)
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/appkit/SceneGraphicsContext.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/graphics/SoftwareSceneRenderer.h>
#include <mosaic/objc/RuntimeBridge.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr std::array<std::pair<std::string_view, std::string_view>, 16> kConstants{{
    {"kCTFontCopyrightNameKey", "CTFontCopyrightName"},
    {"kCTFontDescriptorTextStyleAttribute", "NSCTFontUIUsageAttribute"},
    {"kCTFontDescriptorTextStyleRegular", "CTFontRegularUsage"},
    {"kCTFontAttributeName", "NSFont"},
    {"kCTRunDelegateAttributeName", "CTRunDelegate"},
    {"kCTFontFamilyNameAttribute", "NSFontFamilyAttribute"},
    {"kCTFontLanguagesAttribute", "NSCTFontLanguagesAttribute"},
    {"kCTFontSizeAttribute", "NSFontSizeAttribute"},
    {"kCTFontSlantTrait", "NSCTFontSlantTrait"},
    {"kCTFontStyleNameAttribute", "NSFontFaceAttribute"},
    {"kCTFontSymbolicTrait", "NSCTFontSymbolicTrait"},
    {"kCTFontTraitsAttribute", "NSCTFontTraitsAttribute"},
    {"kCTFontURLAttribute", "NSFontFileURLAttribute"},
    {"kCTFontUniqueNameKey", "CTFontUniqueName"},
    {"kCTFontVariationAttribute", "NSCTFontVariationAttribute"},
    {"kCTFontWeightTrait", "NSCTFontWeightTrait"},
}};

// CoreText public API symbols are confirmed by the SDK CoreText.tbd export
// list. The fixture SDK headers are sanitized placeholders, so the ABI below
// follows the documented declarations from CoreText/CTFont.h, CTFontTraits.h
// and CTLine.h:
//   CTFontRef CTFontCreateWithName(CFStringRef name, CGFloat size,
//                                  const CGAffineTransform *matrix);
//   CTFontRef CTFontCreateWithNameAndOptions(CFStringRef name, CGFloat size,
//                                  const CGAffineTransform *matrix,
//                                  CTFontOptions options);
//   CTFontRef CTFontCreateUIFontForLanguage(CTFontUIFontType uiType,
//                                  CGFloat size, CFStringRef language);
//   CGFloat CTFontGetSize/Ascent/Descent/Leading/CapHeight/XHeight(CTFontRef);
//   CTLineRef CTLineCreateWithAttributedString(CFAttributedStringRef);
//   void CTLineDraw(CTLineRef line, CGContextRef context);
//   double CTLineGetTypographicBounds(CTLineRef line, CGFloat *ascent,
//                                  CGFloat *descent, CGFloat *leading);
//   CGRect CTLineGetBoundsWithOptions(CTLineRef, CTLineBoundsOptions);
//   CFRange CTLineGetStringRange(CTLineRef);
//   CFIndex CTLineGetGlyphCount(CTLineRef);
// CGFloat is double and CGFloat* out-parameters use guest writable memory on
// Darwin arm64; CGRect is a homogeneous 4-double aggregate returned in v0-v3.

constexpr uint64_t kCoreTextFontTypeId = 0x4d5343540001ULL;
constexpr uint64_t kCoreTextLineTypeId = 0x4d5343540002ULL;
constexpr uint64_t kFirstFontToken = 0x4354464f00000001ULL;
constexpr uint64_t kFirstLineToken = 0x43544c4e00000001ULL;
constexpr double kDefaultFontSize = 13.0;

// CTFontSymbolicTraits values from CoreText/CTFontTraits.h.
constexpr uint32_t kCTFontTraitItalic = 1U << 0;
constexpr uint32_t kCTFontTraitBold = 1U << 1;
constexpr uint32_t kCTFontTraitMonoSpace = 1U << 10;

// CTFontUIFontType values from CoreText/CTFont.h.
constexpr uint32_t kCTFontUIFontNone = 0xFFFFFFFFu;

struct FontRecord {
    std::string postScriptName = "Helvetica";
    std::string familyName = "Helvetica";
    double size = kDefaultFontSize;
    int weight = 400;
    uint32_t traits = 0;
};

struct LineRecord {
    std::string text;
    double fontSize = kDefaultFontSize;
    std::string fontFamily = "Helvetica";
    int fontWeight = 400;
    double color[4] = {0.0, 0.0, 0.0, 1.0};
    uint64_t glyphCount = 0;
    uint64_t stringLength = 0;
};

struct FontMetrics {
    double ascent = 0.0;
    double descent = 0.0;
    double leading = 0.0;
    double capHeight = 0.0;
    double xHeight = 0.0;
};

struct State {
    std::once_flag once;
    std::array<uint64_t, kConstants.size()> slots{};
    bool ready = false;

    std::mutex registryMutex;
    std::unordered_map<uint64_t, FontRecord> fonts;
    std::unordered_map<uint64_t, LineRecord> lines;
    uint64_t nextFont = kFirstFontToken;
    uint64_t nextLine = kFirstLineToken;
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
core::Status ensureState() {
    auto& value = state();
    std::call_once(value.once, [&] {
        value.ready = true;
        for (size_t index = 0; index < kConstants.size(); ++index) {
            value.slots[index] = win32CoreFoundationCreateString(
                kConstants[index].second, true);
            value.ready = value.ready && value.slots[index] != 0;
        }
    });
    return value.ready ? core::Status::ok() :
        core::Status::error(core::StatusCode::ResourceExhausted,
                            "CoreText data-symbol allocation failed");
}

core::Status unsupportedCoreText(std::string_view symbol) {
    return core::Status::error(
        core::StatusCode::Unsupported,
        "Win32 CoreText semantic backend is not implemented for " +
            std::string(symbol));
}

double vectorDouble(const exec::AArch64GuestServiceCallFrame& frame,
                    size_t index) {
    double value = 0.0;
    if (index < frame.vectors.size()) {
        std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    }
    return value;
}

void setVectorDouble(exec::AArch64GuestServiceCallFrame& frame, size_t index,
                     double value) {
    if (index >= frame.vectors.size()) return;
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    frame.vectors[index][0] = bits;
    frame.vectors[index][1] = 0;
}

bool writeGuestDouble(exec::AArch64GuestServiceCallFrame& frame,
                      uint64_t address, double value) {
    if (address == 0) return false;
    auto* bytes = writableGuestBytes(frame, address, sizeof(double));
    if (bytes == nullptr) return false;
    std::memcpy(bytes, &value, sizeof(value));
    return true;
}

std::string lowercaseAscii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
        result.push_back(ch >= 'A' && ch <= 'Z'
            ? static_cast<char>(ch - 'A' + 'a') : ch);
    }
    return result;
}

std::string trimFontName(std::string_view raw) {
    size_t start = 0;
    size_t end = raw.size();
    while (start < end &&
           (raw[start] == ' ' || raw[start] == '\t' ||
            raw[start] == '\r' || raw[start] == '\n')) {
        ++start;
    }
    while (end > start &&
           (raw[end - 1] == ' ' || raw[end - 1] == '\t' ||
            raw[end - 1] == '\r' || raw[end - 1] == '\n')) {
        --end;
    }
    if (start == end) return "Helvetica";
    return std::string(raw.substr(start, end - start));
}

int fontWeightForName(std::string_view name) {
    const std::string lower = lowercaseAscii(name);
    const auto contains = [&](std::string_view needle) {
        return lower.find(needle) != std::string::npos;
    };
    if (contains("ultralight")) return 100;
    if (contains("extralight") || contains("thin")) return 200;
    if (contains("semibold") || contains("demibold")) return 600;
    if (contains("extrabold") || contains("ultrabold")) return 800;
    if (contains("black") || contains("heavy")) return 900;
    if (contains("bold")) return 700;
    if (contains("medium")) return 500;
    if (contains("light")) return 300;
    return 400;
}

std::string familyNameFromFontName(const std::string& name) {
    if (name.empty() || name.front() == '.') return "Helvetica";
    const auto dash = name.find('-');
    if (dash != std::string::npos && dash > 0) {
        return name.substr(0, dash);
    }
    return name;
}

uint32_t traitsForFontName(const std::string& name, int weight) {
    const std::string lower = lowercaseAscii(name);
    uint32_t traits = 0;
    if (lower.find("italic") != std::string::npos ||
        lower.find("oblique") != std::string::npos) {
        traits |= kCTFontTraitItalic;
    }
    if (weight >= 700) traits |= kCTFontTraitBold;
    if (lower.find("mono") != std::string::npos ||
        lower.find("courier") != std::string::npos ||
        lower.find("menlo") != std::string::npos ||
        lower.find("consolas") != std::string::npos) {
        traits |= kCTFontTraitMonoSpace;
    }
    return traits;
}

FontRecord makeNamedFont(std::string_view rawName, double size) {
    FontRecord font;
    font.postScriptName = trimFontName(rawName);
    font.familyName = familyNameFromFontName(font.postScriptName);
    font.weight = fontWeightForName(font.postScriptName);
    font.traits = traitsForFontName(font.postScriptName, font.weight);
    font.size = (std::isfinite(size) && size > 0.0) ? size : kDefaultFontSize;
    return font;
}

FontRecord makeUIFont(uint32_t uiType, double size) {
    double defaultSize = kDefaultFontSize;
    int weight = 400;
    std::string family = "Helvetica";
    switch (uiType) {
        case 1:  // kCTFontUIFontUserFixedPitch
            family = "Courier New";
            break;
        case 3:  // kCTFontUIFontEmphasizedSystem
        case 5:  // kCTFontUIFontSmallEmphasizedSystem
        case 7:  // kCTFontUIFontMiniEmphasizedSystem
        case 18:  // kCTFontUIFontAlertHeader
        case 20:  // kCTFontUIFontEmphasizedSystemDetail
            weight = 700;
            break;
        case 4:  // kCTFontUIFontSmallSystem
        case 17:  // kCTFontUIFontUtilityWindowTitle
        case 19:  // kCTFontUIFontSystemDetail
        case 22:  // kCTFontUIFontSmallToolbar
        case 24:  // kCTFontUIFontPalette
        case 25:  // kCTFontUIFontToolTip
            defaultSize = 11.0;
            break;
        case 6:  // kCTFontUIFontMiniSystem
            defaultSize = 9.0;
            break;
        case 8:  // kCTFontUIFontViews
            defaultSize = 12.0;
            break;
        case 11:  // kCTFontUIFontMenuTitle
            weight = 600;
            break;
        default:
            break;
    }
    if (uiType == 5 || uiType == 7 || uiType == 20) {
        defaultSize = uiType == 7 ? 9.0 : 11.0;
    }
    FontRecord font;
    font.postScriptName = family;
    font.familyName = family;
    font.weight = weight;
    font.traits = weight >= 700 ? kCTFontTraitBold : 0U;
    if (family == "Courier New") font.traits |= kCTFontTraitMonoSpace;
    font.size = (std::isfinite(size) && size > 0.0) ? size : defaultSize;
    return font;
}

// The portable scene text rasterizer exposes only a measured line height and
// width, not native font ascent/descent metrics. Derive deterministic metrics
// from the same line height so CTFontGetAscent + Descent + Leading matches the
// height used by SoftwareSceneRenderer and Foundation string drawing.
FontMetrics metricsForSize(double size) {
    if (!std::isfinite(size) || size <= 0.0) size = kDefaultFontSize;
    const double lineHeight = std::max(
        1.0, static_cast<double>(
                 graphics::SoftwareSceneRenderer::textLineHeight(size)));
    FontMetrics metrics;
    metrics.ascent = lineHeight * 0.8;
    metrics.descent = lineHeight - metrics.ascent;
    metrics.leading = 0.0;
    metrics.capHeight = std::min(metrics.ascent, size * 0.7);
    metrics.xHeight = std::min(metrics.ascent, size * 0.5);
    return metrics;
}

void countTextUnits(std::string_view utf8, uint64_t& glyphs,
                    uint64_t& utf16Units) {
    glyphs = 0;
    utf16Units = 0;
    size_t index = 0;
    while (index < utf8.size()) {
        const auto first = static_cast<unsigned char>(utf8[index]);
        uint32_t codepoint = first;
        size_t width = 1;
        if ((first & 0xE0u) == 0xC0u && index + 1 < utf8.size()) {
            codepoint = ((static_cast<uint32_t>(first) & 0x1Fu) << 6) |
                        (static_cast<unsigned char>(utf8[index + 1]) & 0x3Fu);
            width = 2;
        } else if ((first & 0xF0u) == 0xE0u && index + 2 < utf8.size()) {
            codepoint = ((static_cast<uint32_t>(first) & 0x0Fu) << 12) |
                        ((static_cast<unsigned char>(utf8[index + 1]) & 0x3Fu) << 6) |
                        (static_cast<unsigned char>(utf8[index + 2]) & 0x3Fu);
            width = 3;
        } else if ((first & 0xF8u) == 0xF0u && index + 3 < utf8.size()) {
            codepoint = ((static_cast<uint32_t>(first) & 0x07u) << 18) |
                        ((static_cast<unsigned char>(utf8[index + 1]) & 0x3Fu) << 12) |
                        ((static_cast<unsigned char>(utf8[index + 2]) & 0x3Fu) << 6) |
                        (static_cast<unsigned char>(utf8[index + 3]) & 0x3Fu);
            width = 4;
        }
        index += width;
        ++glyphs;
        utf16Units += codepoint > 0xFFFFu ? 2U : 1U;
    }
}

uint64_t registerFont(FontRecord record) {
    auto& value = state();
    std::lock_guard lock(value.registryMutex);
    if (value.nextFont == 0) return 0;
    const uint64_t token = value.nextFont++;
    value.fonts.emplace(token, std::move(record));
    return token;
}

bool copyFont(uint64_t token, FontRecord& out) {
    auto& value = state();
    std::lock_guard lock(value.registryMutex);
    const auto found = value.fonts.find(token);
    if (found == value.fonts.end()) return false;
    out = found->second;
    return true;
}

uint64_t registerLine(LineRecord record) {
    auto& value = state();
    std::lock_guard lock(value.registryMutex);
    if (value.nextLine == 0) return 0;
    const uint64_t token = value.nextLine++;
    value.lines.emplace(token, std::move(record));
    return token;
}

bool copyLine(uint64_t token, LineRecord& out) {
    auto& value = state();
    std::lock_guard lock(value.registryMutex);
    const auto found = value.lines.find(token);
    if (found == value.lines.end()) return false;
    out = found->second;
    return true;
}

appkit::AppKitCompat& appKitCompatibility() {
    static auto* value = new appkit::AppKitCompat;
    return *value;
}

bool extractAppKitAttributedStringText(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token,
    std::string& out) {
    // NSAttributedString host objects in the Win32 AppKit bridge keep their
    // backing NSString token and respond to -string. The CoreFoundation
    // surface has no CFAttributedString object type yet, and AppKit currently
    // discards attribute dictionaries (addAttribute:value:range: is a no-op),
    // so the readable text is all that can be recovered without cross-module
    // layout changes.
    exec::AArch64GuestServiceCallFrame lookup = frame;
    lookup.generalPurpose.fill(0);
    for (auto& vector : lookup.vectors) vector = {};
    lookup.indirectResult = 0;
    lookup.generalPurpose[0] = token;
    lookup.generalPurpose[1] = objc::internSelector("string");
    bool handled = false;
    const auto status =
        appKitCompatibility().dispatchCompatibilityMessage(lookup, handled);
    if (!status || !handled) return false;
    const uint64_t stringToken = lookup.generalPurpose[0];
    if (stringToken == 0 || stringToken == token) return false;
    return win32CoreFoundationStringValue(frame, stringToken, out);
}

bool extractAttributedStringText(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token,
    std::string& out) {
    if (token == 0) return false;
    // Direct CFString/NSString/constant-string tokens are accepted so callers
    // that bridge a plain string through CTLineCreateWithAttributedString keep
    // working, and CFAttributedStringRef inputs created by AppKit resolve via
    // -string below.
    if (win32CoreFoundationStringValue(frame, token, out)) return true;
    return extractAppKitAttributedStringText(frame, token, out);
}

core::Status bindWin32CoreTextFunction(
    std::string_view symbolName, std::string_view symbol,
    exec::AArch64HostCallBridge& bridge, uint64_t& guestAddress) {
    return bindWin32ProviderCall(
        "CoreText", symbolName, bridge,
        [symbol = std::string(symbol)](auto& frame) -> core::Status {
            const uint64_t arg0 = frame.generalPurpose[0];
            const auto arg = [&](size_t index) -> uint64_t {
                return index < frame.generalPurpose.size()
                    ? frame.generalPurpose[index] : 0;
            };
            const auto done = [&](uint64_t result = 0) {
                frame.generalPurpose[0] = result;
                return core::Status::ok();
            };
            const auto doneDouble = [&](double value) {
                setVectorDouble(frame, 0, value);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            };

            if (symbol == "CTFontGetTypeID") return done(kCoreTextFontTypeId);
            if (symbol == "CTLineGetTypeID") return done(kCoreTextLineTypeId);

            // ---- CTFont creation -----------------------------------------
            if (symbol == "CTFontCreateWithName" ||
                symbol == "CTFontCreateWithNameAndOptions") {
                std::string name;
                (void)win32CoreFoundationStringValue(frame, arg0, name);
                const double size = vectorDouble(frame, 0);
                return done(registerFont(makeNamedFont(name, size)));
            }
            if (symbol == "CTFontCreateUIFontForLanguage") {
                const auto uiType = static_cast<uint32_t>(arg0);
                if (uiType == kCTFontUIFontNone) return done(0);
                const double size = vectorDouble(frame, 0);
                return done(registerFont(makeUIFont(uiType, size)));
            }
            if (symbol == "CTFontCreateCopyWithAttributes") {
                FontRecord font;
                if (!copyFont(arg0, font)) {
                    font = makeNamedFont("Helvetica", vectorDouble(frame, 0));
                }
                const double size = vectorDouble(frame, 0);
                if (std::isfinite(size) && size > 0.0) font.size = size;
                // CTFontDescriptorRef attributes are not modeled; preserve the
                // source font and apply the requested size.
                return done(registerFont(std::move(font)));
            }
            if (symbol == "CTFontCreateCopyWithSymbolicTraits") {
                FontRecord font;
                if (!copyFont(arg0, font)) {
                    font = makeNamedFont("Helvetica", vectorDouble(frame, 0));
                }
                const double size = vectorDouble(frame, 0);
                if (std::isfinite(size) && size > 0.0) font.size = size;
                const auto value = static_cast<uint32_t>(arg(2));
                const auto mask = static_cast<uint32_t>(arg(3));
                font.traits = (font.traits & ~mask) | (value & mask);
                if ((mask & kCTFontTraitBold) != 0) {
                    if ((value & kCTFontTraitBold) != 0) {
                        font.weight = std::max(font.weight, 700);
                    } else if (font.weight >= 600) {
                        font.weight = 400;
                    }
                }
                return done(registerFont(std::move(font)));
            }
            if (symbol == "CTFontCreateCopyWithFamily") {
                FontRecord font;
                if (!copyFont(arg0, font)) {
                    font = makeNamedFont("Helvetica", vectorDouble(frame, 0));
                }
                const double size = vectorDouble(frame, 0);
                if (std::isfinite(size) && size > 0.0) font.size = size;
                std::string family;
                if (win32CoreFoundationStringValue(frame, arg(2), family) &&
                    !family.empty()) {
                    font.familyName = family;
                    font.postScriptName = family;
                }
                return done(registerFont(std::move(font)));
            }
            if (symbol == "CTFontCreateForString") {
                // No cascade list is available in the portable rasterizer;
                // conservatively return a copy of the current font.
                FontRecord font;
                if (!copyFont(arg0, font)) {
                    font = makeNamedFont("Helvetica", 0.0);
                }
                return done(registerFont(std::move(font)));
            }

            // ---- CTFont queries ------------------------------------------
            if (symbol == "CTFontGetSize" ||
                symbol == "CTFontGetAscent" ||
                symbol == "CTFontGetDescent" ||
                symbol == "CTFontGetLeading" ||
                symbol == "CTFontGetCapHeight" ||
                symbol == "CTFontGetXHeight") {
                FontRecord font;
                if (!copyFont(arg0, font)) return doneDouble(0.0);
                if (symbol == "CTFontGetSize") return doneDouble(font.size);
                const FontMetrics metrics = metricsForSize(font.size);
                if (symbol == "CTFontGetAscent") return doneDouble(metrics.ascent);
                if (symbol == "CTFontGetDescent") return doneDouble(metrics.descent);
                if (symbol == "CTFontGetLeading") return doneDouble(metrics.leading);
                if (symbol == "CTFontGetCapHeight") return doneDouble(metrics.capHeight);
                return doneDouble(metrics.xHeight);
            }
            if (symbol == "CTFontCopyPostScriptName" ||
                symbol == "CTFontCopyFamilyName" ||
                symbol == "CTFontCopyFullName" ||
                symbol == "CTFontCopyDisplayName") {
                FontRecord font;
                if (!copyFont(arg0, font)) font = FontRecord{};
                const std::string& name =
                    symbol == "CTFontCopyFamilyName"
                        ? font.familyName
                        : font.postScriptName;
                const uint64_t token =
                    win32CoreFoundationCreateString(name, true);
                if (token == 0) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "CoreText font name allocation failed");
                }
                return done(token);
            }
            if (symbol == "CTFontGetSymbolicTraits") {
                FontRecord font;
                if (!copyFont(arg0, font)) font = FontRecord{};
                return done(font.traits);
            }

            // ---- CTLine creation and metrics -----------------------------
            if (symbol == "CTLineCreateWithAttributedString") {
                if (arg0 == 0) return done(0);
                LineRecord line;
                std::string text;
                if (extractAttributedStringText(frame, arg0, text)) {
                    line.text = std::move(text);
                }
                // The Win32 NSAttributedString host object does not retain
                // attribute dictionaries, so attributed-string font/color
                // lookup falls back to the portable default (Helvetica 13,
                // opaque black).
                line.fontSize = kDefaultFontSize;
                line.fontFamily = "Helvetica";
                line.fontWeight = 400;
                countTextUnits(line.text, line.glyphCount, line.stringLength);
                return done(registerLine(std::move(line)));
            }
            if (symbol == "CTLineGetGlyphCount") {
                LineRecord line;
                if (!copyLine(arg0, line)) return done(0);
                return done(line.glyphCount);
            }
            if (symbol == "CTLineGetStringRange") {
                LineRecord line;
                frame.generalPurpose[0] = 0;
                frame.generalPurpose[1] = copyLine(arg0, line)
                    ? line.stringLength : 0;
                return core::Status::ok();
            }
            if (symbol == "CTLineGetTypographicBounds") {
                LineRecord line;
                if (!copyLine(arg0, line)) {
                    (void)writeGuestDouble(frame, arg(1), 0.0);
                    (void)writeGuestDouble(frame, arg(2), 0.0);
                    (void)writeGuestDouble(frame, arg(3), 0.0);
                    return doneDouble(0.0);
                }
                const FontMetrics metrics = metricsForSize(line.fontSize);
                const double width = static_cast<double>(
                    graphics::SoftwareSceneRenderer::measureTextWidth(
                        line.text, line.fontSize));
                (void)writeGuestDouble(frame, arg(1), metrics.ascent);
                (void)writeGuestDouble(frame, arg(2), metrics.descent);
                (void)writeGuestDouble(frame, arg(3), metrics.leading);
                return doneDouble(width);
            }
            if (symbol == "CTLineGetBoundsWithOptions" ||
                symbol == "CTLineGetImageBounds") {
                LineRecord line;
                double x = 0.0;
                double y = 0.0;
                double width = 0.0;
                double height = 0.0;
                if (!copyLine(arg0, line)) {
                    const double infinity =
                        std::numeric_limits<double>::infinity();
                    x = infinity;
                    y = infinity;
                } else {
                    const FontMetrics metrics = metricsForSize(line.fontSize);
                    width = static_cast<double>(
                        graphics::SoftwareSceneRenderer::measureTextWidth(
                            line.text, line.fontSize));
                    const bool excludeLeading =
                        symbol == "CTLineGetBoundsWithOptions" &&
                        (arg(1) & 1ULL) != 0ULL;
                    height = metrics.ascent + metrics.descent +
                             (excludeLeading ? 0.0 : metrics.leading);
                    y = -metrics.descent;
                }
                setVectorDouble(frame, 0, x);
                setVectorDouble(frame, 1, y);
                setVectorDouble(frame, 2, width);
                setVectorDouble(frame, 3, height);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CTLineGetTrailingWhitespaceWidth") {
                LineRecord line;
                if (!copyLine(arg0, line)) return doneDouble(0.0);
                size_t end = line.text.size();
                while (end > 0) {
                    const char ch = line.text[end - 1];
                    if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
                        break;
                    }
                    --end;
                }
                const double full = static_cast<double>(
                    graphics::SoftwareSceneRenderer::measureTextWidth(
                        line.text, line.fontSize));
                const double trimmed = static_cast<double>(
                    graphics::SoftwareSceneRenderer::measureTextWidth(
                        std::string_view(line.text).substr(0, end),
                        line.fontSize));
                return doneDouble(std::max(0.0, full - trimmed));
            }
            if (symbol == "CTLineGetPenOffsetForFlush") {
                LineRecord line;
                if (!copyLine(arg0, line)) return doneDouble(0.0);
                const double flushFactor = vectorDouble(frame, 0);
                const double flushWidth = vectorDouble(frame, 1);
                const double lineWidth = static_cast<double>(
                    graphics::SoftwareSceneRenderer::measureTextWidth(
                        line.text, line.fontSize));
                const double factor = std::clamp(flushFactor, 0.0, 1.0);
                return doneDouble((flushWidth - lineWidth) * factor);
            }
            if (symbol == "CTLineDraw") {
                uint64_t sceneContext = 0;
                const uint64_t context = arg(1);
                if (context != 0 &&
                    appkit::sceneGraphicsContextExists(context)) {
                    sceneContext = context;
                } else {
                    const auto current = appkit::currentSceneGraphicsContext();
                    if (current != 0 &&
                        appkit::sceneGraphicsContextExists(current)) {
                        sceneContext = current;
                    }
                }
                LineRecord line;
                if (sceneContext != 0 && copyLine(arg0, line) &&
                    !line.text.empty()) {
                    // Text position/baseline tracking is not available from
                    // CoreGraphics on this host, so draw at the scene origin.
                    appkit::drawSceneGraphicsText(
                        sceneContext, line.text, 0.0, 0.0, line.fontSize,
                        line.color[0], line.color[1], line.color[2],
                        line.color[3], line.fontFamily, line.fontWeight);
                }
                return done(0);
            }

            return unsupportedCoreText(symbol);
        },
        guestAddress);
}

}  // namespace

bool isWin32CoreTextInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "CoreText" || base == "MX";
}
Win32CoreTextRuntimeData win32CoreTextRuntimeData() noexcept {
    if (!ensureState()) return {};
    return {reinterpret_cast<uint64_t>(state().slots.data()),
            state().slots.size() * sizeof(uint64_t)};
}

core::Status resolveWin32CoreTextProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    guestAddress = 0;
    handled = true;
    auto status = ensureState();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    for (size_t index = 0; index < kConstants.size(); ++index) {
        if (symbol == kConstants[index].first) {
            guestAddress = reinterpret_cast<uint64_t>(&state().slots[index]);
            return core::Status::ok();
        }
    }
    handled = false;
    return core::Status::ok();
}
core::Status bindWin32CoreTextProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32CoreTextProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;

    const std::string symbol(bareSymbol(symbolName));
    if (!std::string_view(symbol).starts_with("CT")) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    if (symbol == "CTFontManagerRegisterFontsForURL" ||
        symbol == "CTFontManagerRegisterFontsForURLs" ||
        symbol == "CTFontManagerRegisterGraphicsFont" ||
        symbol == "CTFontManagerUnregisterFontsForURL" ||
        symbol == "CTFontManagerUnregisterFontsForURLs" ||
        symbol == "CTFontManagerUnregisterGraphicsFont") {
        return bindWin32ProviderCall("CoreText", symbolName, bridge,
            [](auto& frame) {
                // UI font registration is a no-op on Win32; report success
                // so startup continues to the menu/welcome window path.
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }, guestAddress);
    }
    return bindWin32CoreTextFunction(symbolName, symbol, bridge, guestAddress);
}

}  // namespace mosaic::runtime::detail
#endif
