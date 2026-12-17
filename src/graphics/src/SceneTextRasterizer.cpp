/*
 * Mosaic - single-line text shaping/rasterization for the scene renderer.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "SceneTextRasterizer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#include "SoftwareSceneFont.inc"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dwrite.h>
#include <wrl/client.h>
#endif

namespace mosaic::graphics::detail {
namespace {

double sanitizeFontSize(double fontSize) {
    if (!(fontSize > 0.0) || !std::isfinite(fontSize)) return 13.0;
    return std::clamp(fontSize, 1.0, 512.0);
}

#if defined(_WIN32)

using Microsoft::WRL::ComPtr;

DWRITE_FONT_WEIGHT dwriteWeight(int weight) {
    if (weight >= 900) return DWRITE_FONT_WEIGHT_BLACK;
    if (weight >= 800) return DWRITE_FONT_WEIGHT_EXTRA_BOLD;
    if (weight >= 700) return DWRITE_FONT_WEIGHT_BOLD;
    if (weight >= 600) return DWRITE_FONT_WEIGHT_SEMI_BOLD;
    if (weight >= 500) return DWRITE_FONT_WEIGHT_MEDIUM;
    if (weight >= 350) return DWRITE_FONT_WEIGHT_NORMAL;
    if (weight >= 300) return DWRITE_FONT_WEIGHT_LIGHT;
    if (weight >= 200) return DWRITE_FONT_WEIGHT_EXTRA_LIGHT;
    return DWRITE_FONT_WEIGHT_THIN;
}

std::wstring utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        wide.data(), length);
    return wide;
}

// Collects shaped glyph runs from IDWriteTextLayout into a grayscale coverage
// buffer. IDWriteGlyphRunAnalysis supplies subpixel alpha textures without
// requiring a display DC, which keeps headless tests and off-screen rendering
// deterministic.
class CoverageTextRenderer final : public IDWriteTextRenderer {
public:
    CoverageTextRenderer(IDWriteFactory* factory, std::vector<uint8_t>& alpha,
                         uint32_t width, uint32_t height)
        : factory_(factory),
          alpha_(alpha),
          width_(width),
          height_(height) {
        factory_->AddRef();
    }

    ~CoverageTextRenderer() { factory_->Release(); }

    bool ok() const { return ok_; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,
                                             void** object) override {
        if (object == nullptr) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWritePixelSnapping) ||
            iid == __uuidof(IDWriteTextRenderer)) {
            *object = static_cast<IDWriteTextRenderer*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(
        void* clientDrawingContext, BOOL* disabled) override {
        (void)clientDrawingContext;
        if (disabled == nullptr) return E_POINTER;
        *disabled = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentTransform(
        void* clientDrawingContext, DWRITE_MATRIX* transform) override {
        (void)clientDrawingContext;
        if (transform == nullptr) return E_POINTER;
        *transform = DWRITE_MATRIX{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(
        void* clientDrawingContext, FLOAT* pixelsPerDip) override {
        (void)clientDrawingContext;
        if (pixelsPerDip == nullptr) return E_POINTER;
        *pixelsPerDip = 1.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(
        void* clientDrawingContext, FLOAT baselineOriginX,
        FLOAT baselineOriginY, DWRITE_MEASURING_MODE measuringMode,
        const DWRITE_GLYPH_RUN* glyphRun,
        const DWRITE_GLYPH_RUN_DESCRIPTION* glyphRunDescription,
        IUnknown* clientDrawingEffect) override {
        (void)clientDrawingContext;
        (void)glyphRunDescription;
        (void)clientDrawingEffect;
        if (glyphRun == nullptr) return E_POINTER;
        ComPtr<IDWriteGlyphRunAnalysis> analysis;
        HRESULT result = factory_->CreateGlyphRunAnalysis(
            glyphRun, 1.0f, nullptr, DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL,
            DWRITE_MEASURING_MODE_NATURAL, baselineOriginX, baselineOriginY,
            analysis.GetAddressOf());
        if (FAILED(result) || analysis == nullptr) {
            result = factory_->CreateGlyphRunAnalysis(
                glyphRun, 1.0f, nullptr, DWRITE_RENDERING_MODE_NATURAL,
                DWRITE_MEASURING_MODE_NATURAL, baselineOriginX, baselineOriginY,
                analysis.GetAddressOf());
        }
        if (FAILED(result) || analysis == nullptr) {
            ok_ = false;
            return S_OK;
        }
        RECT bounds{};
        result = analysis->GetAlphaTextureBounds(
            DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds);
        if (FAILED(result)) {
            ok_ = false;
            return S_OK;
        }
        const int32_t left = bounds.left;
        const int32_t top = bounds.top;
        const int32_t pixelWidth = bounds.right - bounds.left;
        const int32_t pixelHeight = bounds.bottom - bounds.top;
        if (pixelWidth <= 0 || pixelHeight <= 0) return S_OK;
        const int32_t textureWidth = pixelWidth * 3;
        const size_t byteCount = static_cast<size_t>(textureWidth) *
                                 static_cast<size_t>(pixelHeight);
        std::vector<uint8_t> texture(byteCount, 0);
        result = analysis->CreateAlphaTexture(
            DWRITE_TEXTURE_CLEARTYPE_3x1, &bounds, texture.data(),
            static_cast<UINT32>(byteCount));
        if (FAILED(result)) {
            ok_ = false;
            return S_OK;
        }
        for (int32_t y = 0; y < pixelHeight; ++y) {
            const int32_t targetY = top + y;
            if (targetY < 0 || targetY >= static_cast<int32_t>(height_)) {
                continue;
            }
            const uint8_t* source =
                texture.data() + static_cast<size_t>(y) * textureWidth;
            uint8_t* destination =
                alpha_.data() + static_cast<size_t>(targetY) * width_;
            for (int32_t x = 0; x < pixelWidth; ++x) {
                const int32_t targetX = left + x;
                if (targetX < 0 || targetX >= static_cast<int32_t>(width_)) {
                    continue;
                }
                // Collapse ClearType's three horizontal subpixel samples into
                // one linear coverage value for the RGBA scene surface.
                const uint32_t coverage =
                    (static_cast<uint32_t>(source[x * 3u + 0u]) +
                     static_cast<uint32_t>(source[x * 3u + 1u]) +
                     static_cast<uint32_t>(source[x * 3u + 2u]) + 1u) / 3u;
                const uint8_t value = static_cast<uint8_t>(coverage);
                uint8_t& cell = destination[targetX];
                if (value > cell) cell = value;
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(
        void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawStrikethrough(
        void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawInlineObject(
        void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL,
        IUnknown*) override {
        return E_NOTIMPL;
    }

private:
    IDWriteFactory* factory_ = nullptr;
    std::vector<uint8_t>& alpha_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    std::atomic<ULONG> references_{1};
    bool ok_ = true;
};

struct DirectWriteEngine {
    std::mutex mutex;
    ComPtr<IDWriteFactory> factory;
    bool initialized = false;

    bool ensureInitialized() {
        if (initialized) return factory != nullptr;
        initialized = true;
        HRESULT result = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
        if (FAILED(result)) {
            result = DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
        }
        return SUCCEEDED(result) && factory != nullptr;
    }

    ComPtr<IDWriteTextFormat> createFormatLocked(
        double fontSize, std::string_view fontFamily, int fontWeight) {
        std::wstring family = utf8ToWide(fontFamily);
        if (family.empty()) family = L"Segoe UI";
        ComPtr<IDWriteTextFormat> format;
        const HRESULT result = factory->CreateTextFormat(
            family.c_str(), nullptr, dwriteWeight(fontWeight),
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            static_cast<FLOAT>(fontSize), L"en-us", format.GetAddressOf());
        if (FAILED(result) || format == nullptr) return {};
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return format;
    }

    ComPtr<IDWriteTextLayout> createLayoutLocked(
        std::string_view utf8, double fontSize, std::string_view fontFamily,
        int fontWeight, DWRITE_TEXT_METRICS& metrics) {
        metrics = {};
        const std::wstring wide = utf8ToWide(utf8);
        if (wide.empty()) return {};
        auto format = createFormatLocked(fontSize, fontFamily, fontWeight);
        if (format == nullptr) return {};
        ComPtr<IDWriteTextLayout> layout;
        const HRESULT result = factory->CreateTextLayout(
            wide.c_str(), static_cast<UINT32>(wide.size()), format.Get(),
            1.0e6f, 1.0e6f, layout.GetAddressOf());
        if (FAILED(result) || layout == nullptr) return {};
        (void)layout->GetMetrics(&metrics);
        return layout;
    }

    double measureWidthLocked(std::string_view utf8, double fontSize,
                              std::string_view fontFamily, int fontWeight) {
        DWRITE_TEXT_METRICS metrics{};
        auto layout = createLayoutLocked(utf8, fontSize, fontFamily, fontWeight,
                                         metrics);
        if (layout == nullptr) return 0.0;
        return static_cast<double>(metrics.widthIncludingTrailingWhitespace);
    }

    double lineHeightLocked(double fontSize, std::string_view fontFamily,
                            int fontWeight) {
        DWRITE_TEXT_METRICS metrics{};
        auto layout = createLayoutLocked("Ag", fontSize, fontFamily, fontWeight,
                                         metrics);
        if (layout == nullptr) return 0.0;
        return static_cast<double>(metrics.height);
    }

    bool rasterizeLocked(std::string_view utf8, double fontSize,
                         std::string_view fontFamily, int fontWeight,
                         RasterizedTextLine& out) {
        DWRITE_TEXT_METRICS metrics{};
        auto layout = createLayoutLocked(utf8, fontSize, fontFamily, fontWeight,
                                         metrics);
        if (layout == nullptr) return false;
        const double advance = static_cast<double>(
            metrics.widthIncludingTrailingWhitespace);
        const double lineHeight = static_cast<double>(metrics.height);
        if (!(advance > 0.0) || !(lineHeight > 0.0)) return false;
        constexpr int padding = 4;
        const uint32_t targetWidth =
            static_cast<uint32_t>(std::ceil(advance)) + padding * 2U;
        const uint32_t targetHeight =
            static_cast<uint32_t>(std::ceil(lineHeight)) + padding * 2U;
        if (targetWidth == 0 || targetHeight == 0 || targetWidth > 8192 ||
            targetHeight > 4096) {
            return false;
        }
        std::vector<uint8_t> alpha(
            static_cast<size_t>(targetWidth) * targetHeight, 0);
        auto* renderer = new (std::nothrow)
            CoverageTextRenderer(factory.Get(), alpha, targetWidth,
                                 targetHeight);
        if (renderer == nullptr) return false;
        const HRESULT drawn = layout->Draw(
            renderer, static_cast<IDWriteTextRenderer*>(renderer),
            static_cast<FLOAT>(padding), static_cast<FLOAT>(padding));
        const bool rendererOk = renderer->ok();
        renderer->Release();
        if (FAILED(drawn) || !rendererOk) return false;
        bool anyCoverage = false;
        for (const uint8_t value : alpha) {
            if (value != 0) {
                anyCoverage = true;
                break;
            }
        }
        if (!anyCoverage) return false;
        out = {};
        out.width = targetWidth;
        out.height = targetHeight;
        out.originX = -padding;
        out.originY = -padding;
        out.advance = advance;
        out.lineHeight = lineHeight;
        out.alpha = std::move(alpha);
        return true;
    }
};

DirectWriteEngine& directWriteEngine() {
    static DirectWriteEngine* engine = new DirectWriteEngine;
    return *engine;
}

#endif  // _WIN32

struct BitmapFallback {
    uint32_t advance = 0;
    uint32_t lineHeight = 0;
    uint32_t glyphCount = 0;
    uint32_t scale = 1;
};

BitmapFallback bitmapMetrics(std::string_view text, double fontSize) {
    BitmapFallback metrics;
    metrics.scale = static_cast<uint32_t>(
        std::clamp(std::lround(sanitizeFontSize(fontSize) / 7.0), 1L, 12L));
    metrics.lineHeight = 7U * metrics.scale;
    for (size_t index = 0; index < text.size();) {
        const unsigned char byte = static_cast<unsigned char>(text[index]);
        if (byte >= 0x80) {
            do {
                ++index;
            } while (index < text.size() &&
                     (static_cast<unsigned char>(text[index]) & 0xC0u) == 0x80u);
        } else {
            ++index;
        }
        ++metrics.glyphCount;
    }
    metrics.advance = metrics.glyphCount == 0
        ? 0U
        : metrics.glyphCount * 6U * metrics.scale - metrics.scale;
    return metrics;
}

int32_t glyphCodeAt(std::string_view text, size_t& index) {
    const unsigned char byte = static_cast<unsigned char>(text[index]);
    if (byte >= 0x80) {
        do {
            ++index;
        } while (index < text.size() &&
                 (static_cast<unsigned char>(text[index]) & 0xC0u) == 0x80u);
        return '?';
    }
    ++index;
    return byte >= 32 && byte <= 126 ? byte : ' ';
}

}  // namespace

double measureTextLineWidth(std::string_view utf8, double fontSize,
                            std::string_view fontFamily, int fontWeight) {
    if (utf8.empty()) return 0.0;
    const double size = sanitizeFontSize(fontSize);
#if defined(_WIN32)
    auto& engine = directWriteEngine();
    std::lock_guard lock(engine.mutex);
    if (engine.ensureInitialized()) {
        const double width =
            engine.measureWidthLocked(utf8, size, fontFamily, fontWeight);
        if (width > 0.0) return width;
    }
#endif
    const BitmapFallback legacy = bitmapMetrics(utf8, size);
    return static_cast<double>(legacy.advance);
}

double textLineHeightForFont(double fontSize, std::string_view fontFamily,
                             int fontWeight) {
    const double size = sanitizeFontSize(fontSize);
#if defined(_WIN32)
    auto& engine = directWriteEngine();
    std::lock_guard lock(engine.mutex);
    if (engine.ensureInitialized()) {
        const double height =
            engine.lineHeightLocked(size, fontFamily, fontWeight);
        if (height > 0.0) return height;
    }
#endif
    const BitmapFallback legacy = bitmapMetrics("Ag", size);
    return static_cast<double>(legacy.lineHeight);
}

bool rasterizeTextLine(std::string_view utf8, double fontSize,
                       RasterizedTextLine& out,
                       std::string_view fontFamily, int fontWeight) {
    out = {};
    if (utf8.empty()) return false;
    const double size = sanitizeFontSize(fontSize);
#if defined(_WIN32)
    auto& engine = directWriteEngine();
    std::lock_guard lock(engine.mutex);
    if (engine.ensureInitialized()) {
        if (engine.rasterizeLocked(utf8, size, fontFamily, fontWeight, out)) {
            return true;
        }
    }
#endif
    const BitmapFallback legacy = bitmapMetrics(utf8, size);
    if (legacy.glyphCount == 0 || legacy.advance == 0) return false;
    const int32_t scale = static_cast<int32_t>(legacy.scale);
    const int32_t lineHeight = static_cast<int32_t>(legacy.lineHeight);
    const int32_t advance = static_cast<int32_t>(legacy.advance);
    out.width = static_cast<uint32_t>(advance + 2 * scale);
    out.height = static_cast<uint32_t>(lineHeight + 2 * scale);
    out.originX = -scale;
    out.originY = -scale;
    out.advance = static_cast<double>(advance);
    out.lineHeight = static_cast<double>(lineHeight);
    out.alpha.assign(static_cast<size_t>(out.width) *
                         static_cast<size_t>(out.height),
                     0);
    int32_t glyphColumn = 0;
    for (size_t index = 0; index < utf8.size();) {
        const int32_t code = glyphCodeAt(utf8, index);
        const uint8_t* rows = kSceneFontGlyphs[code - 32];
        for (int32_t gy = 0; gy < 7; ++gy) {
            const uint8_t row = rows[gy];
            if (row == 0) continue;
            for (int32_t gx = 0; gx < 5; ++gx) {
                if ((row & (1u << (4 - gx))) == 0) continue;
                for (int32_t sy = 0; sy < scale; ++sy) {
                    for (int32_t sx = 0; sx < scale; ++sx) {
                        const int32_t px = scale +
                            (glyphColumn * 6 + gx) * scale + sx;
                        const int32_t py = scale + gy * scale + sy;
                        if (px < 0 || py < 0 ||
                            px >= static_cast<int32_t>(out.width) ||
                            py >= static_cast<int32_t>(out.height)) {
                            continue;
                        }
                        out.alpha[static_cast<size_t>(py) * out.width +
                                  static_cast<size_t>(px)] = 255;
                    }
                }
            }
        }
        ++glyphColumn;
    }
    return true;
}

}  // namespace mosaic::graphics::detail
