// Draws the debug menu panel over the game with Direct3D 9, just before the frame is presented.
//
// The engine's own 2D path (sPrimitive / cPrim in the "SysMenu" draw layer) would need its
// packet format reversed, so this draws directly with the device instead (Jan 28 2025 build):
//  * sRender* at 0xE2D40C; its IDirect3DDevice9* at sRender+0x98.
//  * The game presents from sRender::flip (0x7201B0) on the main thread after the render thread
//    has finished the frame, so drawing in a Present hook doesn't race the game's own drawing.
// Present (vtable index 17) and Reset (16) are hooked in the device's vtable. Text uses a font
// atlas rendered with GDI into a texture at first use; everything else is plain quads.

#include "debugdraw.h"
#include "guard.h"
#include "hook.h"
#include "log.h"

#include <d3d9.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{
    using enhanced::debugdraw::Line;
    using enhanced::debugdraw::Style;
    using enhanced::debugdraw::kMaxColumns;
    using enhanced::debugdraw::kMaxLines;

    constexpr uintptr_t kRender = 0xE2D40C;  // sRender*
    constexpr size_t kRenderDevice = 0x98;   // IDirect3DDevice9*
    constexpr int kResetIndex = 16;
    constexpr int kPresentIndex = 17;

    // Font atlas: ASCII 32..127 in a 16 x 6 grid; 127 is a solid cell for filled quads.
    constexpr int kAtlasSize = 256;
    constexpr int kCellW = 16;
    constexpr int kCellH = 32;
    constexpr int kFirstChar = 32;
    constexpr int kSolidChar = 127;

    using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
    using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

    PresentFn s_realPresent;
    ResetFn s_realReset;
    bool s_installed;

    CRITICAL_SECTION s_lock;
    LONG s_lockInit;
    Line s_lines[kMaxLines];
    int s_lineCount;
    // The one-line status (co-op), drawn at the bottom left, apart from the panel. Wider than a menu
    // line: the co-op line (story state, the other player, sync, enemies) was cut at 64 columns.
    constexpr int kStatusColumns = 112;
    char s_status[kStatusColumns + 1];
    volatile LONG s_hasStatus;
    // The players' labels (SetOverlay).
    using enhanced::debugdraw::Anchor;
    using enhanced::debugdraw::kOverlayColumns;
    using enhanced::debugdraw::kOverlaySlots;
    struct Overlay
    {
        char text[kOverlayColumns + 1];
        Anchor anchor;
        float alpha;
        unsigned rgb;
        bool icon;
    };
    Overlay s_overlays[kOverlaySlots];
    volatile LONG s_overlayMask; // bit n: slot n is shown

    IDirect3DTexture9* s_font;
    bool s_fontManaged;
    bool s_fontFailed;
    int s_advance = 12;
    int s_glyphHeight = 24;

    struct Vertex
    {
        float x, y, z, rhw;
        DWORD color;
        float u, v;
    };
    constexpr DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
    // The icon: 12 quads; each overlay its box and text.
    constexpr int kIconQuads = 12;
    Vertex s_vertices[(kMaxLines * (kMaxColumns + 1) + 2 + kStatusColumns + 2 + kOverlaySlots * (kOverlayColumns + 2 + kIconQuads)) * 6];

    void InitLock()
    {
        if (InterlockedCompareExchange(&s_lockInit, 1, 0) == 0)
        {
            InitializeCriticalSection(&s_lock);
            InterlockedExchange(&s_lockInit, 2);
        }
        while (s_lockInit != 2)
            Sleep(0);
    }

    // Renders the glyphs with GDI into 32-bit white pixels with coverage as alpha.
    bool RenderAtlas(std::vector<uint32_t>& pixels)
    {
        HDC dc = CreateCompatibleDC(nullptr);
        if (dc == nullptr)
            return false;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = kAtlasSize;
        bi.bmiHeader.biHeight = -kAtlasSize; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HFONT font = CreateFontW(-22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
        bool ok = bmp != nullptr && font != nullptr;
        if (ok)
        {
            HGDIOBJ oldBmp = SelectObject(dc, bmp);
            HGDIOBJ oldFont = SelectObject(dc, font);
            std::memset(bits, 0, kAtlasSize * kAtlasSize * 4);
            SetTextColor(dc, RGB(255, 255, 255));
            SetBkMode(dc, TRANSPARENT);
            TEXTMETRICW tm{};
            GetTextMetricsW(dc, &tm);
            SIZE size{};
            GetTextExtentPoint32W(dc, L"M", 1, &size);
            s_advance = size.cx > 0 && size.cx <= kCellW ? size.cx : 12;
            s_glyphHeight = tm.tmHeight > 0 && tm.tmHeight <= kCellH ? tm.tmHeight : 24;
            for (int c = kFirstChar; c < kSolidChar; c++)
            {
                char ch = static_cast<char>(c);
                int i = c - kFirstChar;
                TextOutA(dc, (i % 16) * kCellW, (i / 16) * kCellH, &ch, 1);
            }
            GdiFlush();
            auto src = static_cast<const uint32_t*>(bits);
            pixels.assign(kAtlasSize * kAtlasSize, 0);
            for (int i = 0; i < kAtlasSize * kAtlasSize; i++)
            {
                uint32_t p = src[i];
                uint32_t r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
                uint32_t a = r > g ? (r > b ? r : b) : (g > b ? g : b);
                pixels[i] = (a << 24) | 0xFFFFFF;
            }
            int solid = kSolidChar - kFirstChar;
            for (int y = 0; y < kCellH; y++)
                for (int x = 0; x < kCellW; x++)
                    pixels[((solid / 16) * kCellH + y) * kAtlasSize + (solid % 16) * kCellW + x] = 0xFFFFFFFF;
            SelectObject(dc, oldFont);
            SelectObject(dc, oldBmp);
        }
        if (font != nullptr)
            DeleteObject(font);
        if (bmp != nullptr)
            DeleteObject(bmp);
        DeleteDC(dc);
        return ok;
    }

    bool CreateFontTexture(IDirect3DDevice9* device)
    {
        std::vector<uint32_t> pixels;
        if (!RenderAtlas(pixels))
            return false;
        IDirect3DTexture9* tex = nullptr;
        s_fontManaged = true;
        if (FAILED(device->CreateTexture(kAtlasSize, kAtlasSize, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex,
                                         nullptr)))
        {
            // Direct3D 9Ex devices have no managed pool.
            s_fontManaged = false;
            if (FAILED(device->CreateTexture(kAtlasSize, kAtlasSize, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8,
                                             D3DPOOL_DEFAULT, &tex, nullptr)))
                return false;
        }
        D3DLOCKED_RECT rect;
        if (FAILED(tex->LockRect(0, &rect, nullptr, s_fontManaged ? 0 : D3DLOCK_DISCARD)))
        {
            tex->Release();
            return false;
        }
        for (int y = 0; y < kAtlasSize; y++)
            std::memcpy(static_cast<uint8_t*>(rect.pBits) + y * rect.Pitch, &pixels[y * kAtlasSize], kAtlasSize * 4);
        tex->UnlockRect(0);
        s_font = tex;
        return true;
    }

    int AddQuad(int n, float x0, float y0, float x1, float y1, DWORD color, int ch)
    {
        int i = ch - kFirstChar;
        float u0 = static_cast<float>((i % 16) * kCellW) / kAtlasSize;
        float v0 = static_cast<float>((i / 16) * kCellH) / kAtlasSize;
        float u1 = u0 + static_cast<float>(kCellW) / kAtlasSize;
        float v1 = v0 + static_cast<float>(kCellH) / kAtlasSize;
        if (ch == kSolidChar)
        {
            // Sample the middle of the solid cell so filtering never reaches its edges.
            u0 = u1 = (u0 + u1) / 2;
            v0 = v1 = (v0 + v1) / 2;
        }
        // -0.5: Direct3D 9 pixel centres.
        x0 -= 0.5f;
        y0 -= 0.5f;
        x1 -= 0.5f;
        y1 -= 0.5f;
        Vertex q[4] = {
            {x0, y0, 0, 1, color, u0, v0},
            {x1, y0, 0, 1, color, u1, v0},
            {x0, y1, 0, 1, color, u0, v1},
            {x1, y1, 0, 1, color, u1, v1},
        };
        s_vertices[n++] = q[0];
        s_vertices[n++] = q[1];
        s_vertices[n++] = q[2];
        s_vertices[n++] = q[2];
        s_vertices[n++] = q[1];
        s_vertices[n++] = q[3];
        return n;
    }

    // A horizontal arrow from x0 to x1 (the head at x1) around yc: a shaft and a stepped head, 6 quads.
    int AddArrow(int n, float x0, float x1, float yc, float t, DWORD color)
    {
        float dir = x1 > x0 ? 1.0f : -1.0f;
        float head = 2.5f * t;
        float shaftEnd = x1 - dir * head;
        n = AddQuad(n, (std::min)(x0, shaftEnd), yc - t / 2, (std::max)(x0, shaftEnd), yc + t / 2, color, kSolidChar);
        for (int i = 0; i < 5; i++)
        {
            float a = shaftEnd + dir * head * i / 5.0f, b = shaftEnd + dir * head * (i + 1) / 5.0f;
            float half = t * 1.4f * (5 - i) / 5.0f;
            n = AddQuad(n, (std::min)(a, b), yc - half, (std::max)(a, b), yc + half, color, kSolidChar);
        }
        return n;
    }

    // Text with alpha `alpha` (0..1) and colour rgb in a translucent box; returns the quad count. x, y: the box's top left.
    int AddLabel(int n, const Overlay& o, float x, float y, float s, float boxW, float boxH, float textX)
    {
        auto a = static_cast<unsigned>(o.alpha * 255.0f + 0.5f);
        a = a > 255 ? 255 : a;
        DWORD box = (static_cast<DWORD>(a * 0x90 / 255) << 24) | 0x101018;
        DWORD color = (static_cast<DWORD>(a) << 24) | (o.rgb & 0xFFFFFF);
        n = AddQuad(n, x, y, x + boxW, y + boxH, box, kSolidChar);
        if (o.icon)
        {
            float h = boxH * 0.5f, t = boxH * 0.09f;
            float ix = x + boxH * 0.3f, iw = boxH * 0.9f;
            n = AddArrow(n, ix, ix + iw, y + boxH / 2 - h / 4, t, color);
            n = AddArrow(n, ix + iw, ix, y + boxH / 2 + h / 4, t, color);
        }
        float advance = s_advance * s;
        float top = y + (boxH - kCellH * s) / 2 + 2 * s;
        float cx = textX;
        for (const char* p = o.text; *p != '\0'; p++, cx += advance)
        {
            int ch = static_cast<unsigned char>(*p);
            if (ch <= kFirstChar || ch >= kSolidChar)
                continue;
            n = AddQuad(n, cx, top, cx + kCellW * s, top + kCellH * s, color, ch);
        }
        return n;
    }

    DWORD TextColor(Style style)
    {
        switch (style)
        {
        case Style::Title:
            return 0xFFFFD27F;
        case Style::Selected:
            return 0xFFFFFFFF;
        case Style::Dim:
            return 0xFF9A9AA6;
        case Style::Status:
            return 0xFF8CE68C;
        default:
            return 0xFFDCDCDC;
        }
    }

    void SetStates(IDirect3DDevice9* d)
    {
        d->SetPixelShader(nullptr);
        d->SetVertexShader(nullptr);
        d->SetFVF(kFvf);
        d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d->SetRenderState(D3DRS_LIGHTING, FALSE);
        d->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        d->SetRenderState(D3DRS_CLIPPING, TRUE);
        d->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        d->SetTexture(0, s_font);
        d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    }

    void DrawPanel(IDirect3DDevice9* device)
    {
        Line lines[kMaxLines];
        int count;
        char status[kStatusColumns + 1];
        Overlay overlays[kOverlaySlots];
        LONG overlayMask;
        EnterCriticalSection(&s_lock);
        count = s_lineCount;
        std::memcpy(lines, s_lines, sizeof(Line) * count);
        std::memcpy(status, s_status, sizeof(status));
        std::memcpy(overlays, s_overlays, sizeof(overlays));
        overlayMask = s_overlayMask;
        LeaveCriticalSection(&s_lock);
        if (count == 0 && status[0] == '\0' && overlayMask == 0)
            return;

        if (s_font == nullptr && !s_fontFailed && !CreateFontTexture(device))
        {
            s_fontFailed = true;
            enhanced::Log("debug menu: could not create the font texture; the menu is not drawn");
        }
        if (s_font == nullptr)
            return;

        IDirect3DSurface9* backBuffer = nullptr;
        if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
            return;
        D3DSURFACE_DESC desc;
        backBuffer->GetDesc(&desc);

        IDirect3DStateBlock9* state = nullptr;
        if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)))
        {
            backBuffer->Release();
            return;
        }
        // Not part of a state block.
        IDirect3DSurface9* oldTarget = nullptr;
        IDirect3DSurface9* oldDepth = nullptr;
        device->GetRenderTarget(0, &oldTarget);
        device->GetDepthStencilSurface(&oldDepth);
        device->SetRenderTarget(0, backBuffer);
        device->SetDepthStencilSurface(nullptr);
        D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
        device->SetViewport(&vp);

        // Sized for the back buffer: about 17 px text at 720p.
        float scale = static_cast<float>(desc.Height) / 1000.0f;
        if (scale < 0.6f)
            scale = 0.6f;
        float advance = s_advance * scale;
        float lineHeight = (s_glyphHeight + 6) * scale;
        float pad = 12 * scale;
        size_t longest = 0;
        for (int i = 0; i < count; i++)
            longest = (std::max)(longest, std::strlen(lines[i].text));
        float x0 = 24 * scale, y0 = 24 * scale;
        float width = longest * advance + 2 * pad;
        float height = count * lineHeight + 2 * pad;

        int n = 0;
        if (count > 0)
            n = AddQuad(n, x0, y0, x0 + width, y0 + height, 0xD0101018, kSolidChar);
        // The status line: smaller, at the bottom left.
        if (status[0] != '\0')
        {
            float ss = scale * 0.75f;
            float sAdvance = s_advance * ss;
            float sHeight = (s_glyphHeight + 4) * ss;
            float sx = 8 * scale, sy = desc.Height - sHeight - 8 * scale - 4 * ss;
            n = AddQuad(n, sx, sy, sx + std::strlen(status) * sAdvance + 8 * ss, sy + sHeight + 4 * ss, 0xB0101018,
                        kSolidChar);
            float x = sx + 4 * ss;
            float top = sy + 2 * ss + (sHeight - kCellH * ss) / 2 + 2 * ss;
            for (const char* p = status; *p != '\0'; p++, x += sAdvance)
            {
                int ch = static_cast<unsigned char>(*p);
                if (ch <= kFirstChar || ch >= kSolidChar)
                    continue;
                n = AddQuad(n, x, top, x + kCellW * ss, top + kCellH * ss, 0xFF8CE68C, ch);
            }
        }
        // The players' labels: the top centre one below the screen's top edge, the top-right ones stacked.
        {
            float os = scale * 0.9f;
            float oAdvance = s_advance * os;
            float oHeight = (s_glyphHeight + 10) * os;
            float margin = 22 * scale;
            float rightY = margin;
            for (int i = 0; i < kOverlaySlots; i++)
            {
                if ((overlayMask & (1 << i)) == 0)
                    continue;
                const Overlay& o = overlays[i];
                float textW = std::strlen(o.text) * oAdvance;
                float iconW = o.icon ? oHeight * 1.5f : 0.0f;
                float boxW = textW + iconW + 16 * os;
                float x, y;
                if (o.anchor == Anchor::TopCentre)
                {
                    x = (desc.Width - boxW) / 2;
                    y = margin * 2.5f;
                }
                else
                {
                    x = desc.Width - boxW - margin;
                    y = rightY;
                    rightY += oHeight + 6 * os;
                }
                n = AddLabel(n, o, x, y, os, boxW, oHeight, x + iconW + 8 * os);
            }
        }
        for (int i = 0; i < count; i++)
        {
            float y = y0 + pad + i * lineHeight;
            if (lines[i].style == Style::Selected)
                n = AddQuad(n, x0 + pad / 2, y, x0 + width - pad / 2, y + lineHeight, 0xE0305A9A, kSolidChar);
            DWORD color = TextColor(lines[i].style);
            float x = x0 + pad;
            float top = y + (lineHeight - kCellH * scale) / 2 + 3 * scale;
            for (const char* p = lines[i].text; *p != '\0'; p++, x += advance)
            {
                int ch = static_cast<unsigned char>(*p);
                if (ch <= kFirstChar || ch >= kSolidChar)
                    continue;
                n = AddQuad(n, x, top, x + kCellW * scale, top + kCellH * scale, color, ch);
            }
        }

        if (SUCCEEDED(device->BeginScene()))
        {
            SetStates(device);
            device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, s_vertices, sizeof(Vertex));
            device->EndScene();
        }

        device->SetRenderTarget(0, oldTarget);
        device->SetDepthStencilSurface(oldDepth);
        if (oldTarget != nullptr)
            oldTarget->Release();
        if (oldDepth != nullptr)
            oldDepth->Release();
        state->Apply();
        state->Release();
        backBuffer->Release();
    }

    // The drawing runs under enhanced::Guarded, because a fault must not take the game down. Keep C++
    // objects with destructors out of DrawPanel: a fault jumps past them without running their destructors.
    void DrawGuarded(IDirect3DDevice9* device)
    {
        bool ok = enhanced::Guarded([&]
        {
            DrawPanel(device);
        });
        if (!ok)
        {
            s_fontFailed = true;
        }
    }

    HRESULT STDMETHODCALLTYPE Hook_Present(IDirect3DDevice9* device, const RECT* src, const RECT* dst, HWND window,
                                           const RGNDATA* dirty)
    {
        if (s_lineCount > 0 || s_hasStatus != 0 || s_overlayMask != 0)
            DrawGuarded(device);
        return s_realPresent(device, src, dst, window, dirty);
    }

    HRESULT STDMETHODCALLTYPE Hook_Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params)
    {
        // A default-pool texture must be released before Reset; a managed one survives it.
        if (s_font != nullptr && !s_fontManaged)
        {
            s_font->Release();
            s_font = nullptr;
        }
        return s_realReset(device, params);
    }
}

namespace enhanced::debugdraw
{
    void SetLines(const Line* lines, int count)
    {
        InitLock();
        if (count > kMaxLines)
            count = kMaxLines;
        EnterCriticalSection(&s_lock);
        std::memcpy(s_lines, lines, sizeof(Line) * count);
        for (int i = 0; i < count; i++)
            s_lines[i].text[kMaxColumns] = '\0';
        s_lineCount = count;
        LeaveCriticalSection(&s_lock);
    }

    void SetStatus(const char* text)
    {
        InitLock();
        EnterCriticalSection(&s_lock);
        size_t n = 0;
        while (text != nullptr && n < kStatusColumns && text[n] != '\0')
        {
            s_status[n] = text[n];
            n++;
        }
        s_status[n] = '\0';
        InterlockedExchange(&s_hasStatus, n != 0 ? 1 : 0);
        LeaveCriticalSection(&s_lock);
    }

    void SetOverlay(int slot, const char* text, Anchor anchor, float alpha, unsigned rgb, bool icon)
    {
        if (slot < 0 || slot >= kOverlaySlots)
            return;
        InitLock();
        EnterCriticalSection(&s_lock);
        Overlay& o = s_overlays[slot];
        size_t n = 0;
        while (text != nullptr && n < static_cast<size_t>(kOverlayColumns) && text[n] != '\0')
        {
            o.text[n] = text[n];
            n++;
        }
        o.text[n] = '\0';
        o.anchor = anchor;
        o.alpha = alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha;
        o.rgb = rgb;
        o.icon = icon;
        LONG bit = 1L << slot;
        LONG mask = (n != 0 && o.alpha > 0.0f) ? (s_overlayMask | bit) : (s_overlayMask & ~bit);
        InterlockedExchange(&s_overlayMask, mask);
        LeaveCriticalSection(&s_lock);
    }

    bool TryInstall()
    {
        if (s_installed)
            return true;
        InitLock();
        auto render = *reinterpret_cast<uint8_t**>(kRender);
        if (render == nullptr)
            return false;
        auto device = *reinterpret_cast<IDirect3DDevice9**>(render + kRenderDevice);
        if (device == nullptr)
            return false;
        s_installed = true;
        auto vtable = *reinterpret_cast<void***>(device);
        s_realPresent = reinterpret_cast<PresentFn>(vtable[kPresentIndex]);
        s_realReset = reinterpret_cast<ResetFn>(vtable[kResetIndex]);
        void* present = reinterpret_cast<void*>(&Hook_Present);
        void* reset = reinterpret_cast<void*>(&Hook_Reset);
        // Reset first: once Present is hooked the texture may exist.
        bool ok = enhanced::WriteMemory(&vtable[kResetIndex], &reset, sizeof(reset)) &&
                  enhanced::WriteMemory(&vtable[kPresentIndex], &present, sizeof(present));
        enhanced::Log("debug menu: hook IDirect3DDevice9::Present/Reset: %s", ok ? "ok" : "failed");
        return true;
    }
}
