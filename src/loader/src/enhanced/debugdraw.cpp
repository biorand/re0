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
    Vertex s_vertices[(kMaxLines * (kMaxColumns + 1) + 2) * 6];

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
        EnterCriticalSection(&s_lock);
        count = s_lineCount;
        std::memcpy(lines, s_lines, sizeof(Line) * count);
        LeaveCriticalSection(&s_lock);
        if (count == 0)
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
        n = AddQuad(n, x0, y0, x0 + width, y0 + height, 0xD0101018, kSolidChar);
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

    enhanced::debugdraw::OverlayProvider s_overlay;
    constexpr int kMaxShapes = 16;

    // The provider's shapes: untextured triangles in back-buffer pixels.
    void DrawShapes(IDirect3DDevice9* device)
    {
        IDirect3DSurface9* backBuffer = nullptr;
        if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
            return;
        D3DSURFACE_DESC desc;
        backBuffer->GetDesc(&desc);
        enhanced::debugdraw::OverlayShape shapes[kMaxShapes];
        int count = s_overlay(shapes, kMaxShapes, static_cast<int>(desc.Width), static_cast<int>(desc.Height));
        if (count <= 0)
        {
            backBuffer->Release();
            return;
        }
        if (count > kMaxShapes)
            count = kMaxShapes;
        IDirect3DStateBlock9* state = nullptr;
        if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &state)))
        {
            backBuffer->Release();
            return;
        }
        IDirect3DSurface9* oldTarget = nullptr;
        IDirect3DSurface9* oldDepth = nullptr;
        device->GetRenderTarget(0, &oldTarget);
        device->GetDepthStencilSurface(&oldDepth);
        device->SetRenderTarget(0, backBuffer);
        device->SetDepthStencilSurface(nullptr);
        D3DVIEWPORT9 vp{0, 0, desc.Width, desc.Height, 0.0f, 1.0f};
        device->SetViewport(&vp);

        Vertex v[kMaxShapes * 6];
        int n = 0;
        float w = static_cast<float>(desc.Width), h = static_cast<float>(desc.Height);
        auto put = [&](float x, float y, DWORD c) { v[n++] = {x * w - 0.5f, y * h - 0.5f, 0.0f, 1.0f, c, 0.0f, 0.0f}; };
        for (int i = 0; i < count; i++)
        {
            const auto& s = shapes[i];
            DWORD c = s.color;
            float xm = (s.x0 + s.x1) / 2;
            switch (s.shape)
            {
            case enhanced::debugdraw::Shape::TriangleUp:
                put(xm, s.y0, c), put(s.x1, s.y1, c), put(s.x0, s.y1, c);
                break;
            case enhanced::debugdraw::Shape::TriangleDown:
                put(s.x0, s.y0, c), put(s.x1, s.y0, c), put(xm, s.y1, c);
                break;
            default:
                put(s.x0, s.y0, c), put(s.x1, s.y0, c), put(s.x0, s.y1, c);
                put(s.x1, s.y0, c), put(s.x1, s.y1, c), put(s.x0, s.y1, c);
                break;
            }
        }
        if (SUCCEEDED(device->BeginScene()))
        {
            SetStates(device);
            device->SetTexture(0, nullptr);
            device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, v, sizeof(Vertex));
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
        if (s_overlay != nullptr)
            enhanced::Guarded([&] { DrawShapes(device); });
        if (s_lineCount > 0)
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

    void SetOverlayProvider(OverlayProvider provider) { s_overlay = provider; }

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
