// SPDX-License-Identifier: GPL-3.0-only
#include "system_font.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <map>
#include <memory>
#include <vector>

namespace port {
namespace {
    constexpr wchar_t kFace[] = L"Bahnschrift SemiBold Condensed";

    struct Glyph {
        int x = 0, y = 0, w = 0, h = 0, advance = 0; // (y: its top above the line)
        std::vector<uint8_t> cover;                  // 0 to 64
    };

    class GdiFont final : public recomp::MenuFont {
    public:
        GdiFont() {
            m_dc = CreateCompatibleDC(nullptr);
            m_found = m_dc && Pick(1000);
            if (m_found) {
                wchar_t face[LF_FACESIZE] = {};
                GetTextFaceW(m_dc, LF_FACESIZE, face);
                m_found = wcscmp(face, kFace) == 0;
                m_capital = m_found ? Make(L'H').h / 1000.0f : 0;
                m_found = m_found && m_capital > 0.4f;
            }
        }
        bool Found() const {
            return m_found;
        }
        float Width(const char *s, float size) const override {
            int width = 0;
            Each(s, size, [&](const Glyph &glyph) { width += glyph.advance; });
            return static_cast<float>(width);
        }
        void Draw(uint32_t *pixels, int width, int height, float x, float y, float size, uint32_t color, const char *s) const override {
            int at = static_cast<int>(std::lround(x));
            const int line = static_cast<int>(std::lround(y + size));
            const uint32_t strength = color >> 24;
            Each(s, size, [&](const Glyph &glyph) {
                const int left = at + glyph.x, top = line - glyph.y;
                for (int gy = std::max(0, -top); gy < glyph.h && top + gy < height; gy++) {
                    for (int gx = std::max(0, -left); gx < glyph.w && left + gx < width; gx++) {
                        const uint32_t a = glyph.cover[static_cast<size_t>(gy) * glyph.w + gx] * strength / 64;
                        if (a) {
                            uint32_t &to = pixels[static_cast<size_t>(top + gy) * width + left + gx];
                            to = Over(to, color, a);
                        }
                    }
                }
                at += glyph.advance;
            });
        }

    private:
        // (onto a picture that may itself be partly clear: the menu's scrolling words are drawn apart first)
        static uint32_t Over(uint32_t under, uint32_t color, uint32_t a) {
            const uint32_t below = (under >> 24) * (255 - a) / 255, all = a + below;
            uint32_t out = all << 24;
            for (int shift = 0; shift < 24; shift += 8) {
                out |= (((color >> shift) & 0xFF) * a + ((under >> shift) & 0xFF) * below) / all << shift;
            }
            return out;
        }
        bool Pick(int em) const {
            HFONT &font = m_fonts[em];
            if (!font) {
                font = CreateFontW(-em, 0, 0, 0, FW_DONTCARE, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, 0, kFace);
            }
            return font && SelectObject(m_dc, font);
        }
        Glyph Make(wchar_t code) const {
            const MAT2 same = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
            GLYPHMETRICS size{};
            Glyph glyph;
            const DWORD bytes = GetGlyphOutlineW(m_dc, code, GGO_GRAY8_BITMAP, &size, 0, nullptr, &same);
            if (bytes == GDI_ERROR) {
                return glyph;
            }
            glyph.advance = size.gmCellIncX;
            if (bytes) {
                std::vector<uint8_t> rows(bytes);
                GetGlyphOutlineW(m_dc, code, GGO_GRAY8_BITMAP, &size, bytes, rows.data(), &same);
                glyph.x = size.gmptGlyphOrigin.x;
                glyph.y = size.gmptGlyphOrigin.y;
                glyph.w = static_cast<int>(size.gmBlackBoxX);
                glyph.h = static_cast<int>(size.gmBlackBoxY);
                const size_t pitch = (static_cast<size_t>(glyph.w) + 3) & ~size_t{3};
                for (int y = 0; y < glyph.h; y++) {
                    glyph.cover.insert(glyph.cover.end(), rows.begin() + static_cast<ptrdiff_t>(y * pitch), rows.begin() + static_cast<ptrdiff_t>(y * pitch + glyph.w));
                }
            }
            return glyph;
        }
        template <typename Take>
        void Each(const char *s, float size, Take take) const {
            const int em = std::max(6, static_cast<int>(std::lround(size / m_capital)));
            std::map<wchar_t, Glyph> &glyphs = m_glyphs[em];
            wchar_t wide[1024];
            const int count = MultiByteToWideChar(CP_UTF8, 0, s, -1, wide, 1024) - 1;
            for (int i = 0; i < count; i++) {
                auto found = glyphs.find(wide[i]);
                if (found == glyphs.end()) {
                    Pick(em);
                    found = glyphs.emplace(wide[i], Make(wide[i])).first;
                }
                take(found->second);
            }
        }
        HDC m_dc = nullptr;
        bool m_found = false;
        float m_capital = 0;
        mutable std::map<int, HFONT> m_fonts;
        mutable std::map<int, std::map<wchar_t, Glyph>> m_glyphs;
    };
} // namespace

const recomp::MenuFont *SystemFont() {
    static const GdiFont *const font = new GdiFont; // (kept until the program ends)
    return font->Found() ? font : nullptr;
}
} // namespace port
#else
namespace port {
const recomp::MenuFont *SystemFont() {
    return nullptr;
}
} // namespace port
#endif
