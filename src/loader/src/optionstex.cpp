// The "Enhanced" label in the Options menu (biorand/re0#138). The menu's labels are pictures, so the loader draws
// its label (enhanced_label.h, built from glyphs of the game's own labels) into two textures of every language as
// the game loads them, in memory:
//  * op_wd00_<lang>_ID, band 6 (the top list draws id 6 from rows 264-307; on PC that band is never shown);
//  * op_wd06_<lang>_ID, rows 420-475 (empty in every language), which optionsmenu.cpp shows as the page title.
// Nothing is written to disk. A mod that ships its own arc\ui\option.arc keeps its pictures as they are.
//
// Jan 28 2025 build; see the Options Menu wiki page.
//  * rTexture::load (0x895DC0, __thiscall(rTexture*, MtStream*), ret 4; rTexture vtable 0xD26620 slot 10, at
//    0xD26648). For a 2D texture it reads all the pixel data into one buffer with 0x684270 (the reader's
//    read(buf, size), ret 8) at 0x8961AD, then creates the Direct3D texture from it (0x81F360). The hook on the
//    load notes the texture (per thread: textures load on the loader threads), the hook on that read draws the
//    label into the buffer.
//  * cResource::mPath is a char array at +0x08 (getter 0x7DC0F0), e.g. "ui\11_option\tex\op_wd00_eng_ID".
//    rTexture's size after mip skipping is at +0xE0 / +0xE4 (set by the load before the read).

#include "enhanced_label.h"
#include "hook.h"
#include "loader.h"
#include "log.h"

#include <cstdint>
#include <cstring>

namespace
{
    constexpr uintptr_t kTextureLoadSlot = 0xD26648;
    constexpr uintptr_t kTextureLoad = 0x895DC0;
    constexpr uintptr_t kTextureReadCallSite = 0x8961AD;
    constexpr uintptr_t kTextureRead = 0x684270;
    constexpr size_t kResourcePath = 0x08;
    constexpr size_t kPathMax = 64;
    constexpr size_t kTextureWidth = 0xE0;
    constexpr size_t kTextureHeight = 0xE4;
    constexpr int kSize = 512;               // op_wd00 and op_wd06 are 512x512, DXT5, one mip
    constexpr size_t kRowBytes = kSize / 4 * 16;

    using LoadFn = bool(__thiscall*)(void* self, void* stream);
    using ReadFn = uint32_t(__thiscall*)(void* reader, void* buffer, uint32_t size);

    LoadFn s_realLoad;
    thread_local void* t_loading; // the rTexture being loaded on this thread
    volatile LONG s_drawn;
    volatile LONG s_titleDrawn; // op_wd06 got the label the last time it loaded
    constexpr uint32_t kPixelBytes = kSize * kSize; // DXT5, one mip: 1 byte a pixel

    // 1: the top list's band (op_wd00), 2: the page title (op_wd06), 0: another texture.
    int LabelKind(const char* path)
    {
        constexpr char kDir[] = "ui\\11_option\\tex\\";
        if (_strnicmp(path, kDir, sizeof(kDir) - 1) != 0)
            return 0;
        const char* name = path + sizeof(kDir) - 1;
        size_t n = strnlen(name, kPathMax);
        if (n < 10 || _stricmp(name + n - 3, "_ID") != 0)
            return 0;
        if (_strnicmp(name, "op_wd00_", 8) == 0)
            return 1;
        if (_strnicmp(name, "op_wd06_", 8) == 0)
            return 2;
        return 0;
    }

    void Draw(uint8_t* pixels, int bx, int by, int bw, int bh, const unsigned char* blocks)
    {
        for (int r = 0; r < bh; r++)
            std::memcpy(pixels + kRowBytes * (by + r) + static_cast<size_t>(bx) * 16,
                        blocks + static_cast<size_t>(r) * bw * 16, static_cast<size_t>(bw) * 16);
    }

    bool __fastcall Hook_TextureLoad(void* self, void* /*edx*/, void* stream)
    {
        void* outer = t_loading;
        t_loading = self;
        bool result = s_realLoad(self, stream);
        t_loading = outer;
        return result;
    }

    uint32_t __fastcall Hook_TextureRead(void* reader, void* /*edx*/, void* buffer, uint32_t size)
    {
        uint32_t read = reinterpret_cast<ReadFn>(kTextureRead)(reader, buffer, size);
        auto tex = static_cast<uint8_t*>(t_loading);
        if (tex == nullptr || buffer == nullptr)
            return read;
        char path[kPathMax + 1] = {};
        std::memcpy(path, tex + kResourcePath, kPathMax);
        int kind = LabelKind(path);
        if (kind == 0)
            return read;
        using namespace biorand::enhanced;
        // Only the game's own kind of picture: 512x512, one mip of DXT5 (exactly 512*512 bytes; DXT1 is half,
        // uncompressed or mipmapped pictures are more).
        if (*reinterpret_cast<int*>(tex + kTextureWidth) != kSize || *reinterpret_cast<int*>(tex + kTextureHeight) != kSize ||
            size != kPixelBytes || read != kPixelBytes)
        {
            biorand::Log("options: %s is not the expected 512x512 DXT5 picture; no label drawn", path);
            if (kind == 2)
                InterlockedExchange(&s_titleDrawn, 0);
            return read;
        }
        auto pixels = static_cast<uint8_t*>(buffer);
        if (kind == 1)
            Draw(pixels, kListBlockX, kListBlockY, kListBlocksW, kListBlocksH, kList);
        else
        {
            Draw(pixels, kTitleBlockX, kTitleBlockY, kTitleBlocksW, kTitleBlocksH, kTitle);
            InterlockedExchange(&s_titleDrawn, 1);
        }
        if (InterlockedIncrement(&s_drawn) <= 2)
            biorand::Log("options: drew the Enhanced label into %s", path);
        return read;
    }

    bool PatchCall(uintptr_t site, uintptr_t expected, void* hook)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        if (p[0] != 0xE8 || site + 5 + rel != expected)
        {
            biorand::Log("options: unexpected code at 0x%08X; label not drawn", static_cast<unsigned>(site));
            return false;
        }
        uint8_t code[5] = {0xE8};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(code + 1, &newRel, sizeof(newRel));
        return biorand::WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }
}

namespace biorand
{
    bool EnhancedTitleDrawn()
    {
        return s_titleDrawn != 0;
    }

    void InstallOptionsLabel()
    {
        wchar_t modArc[MAX_PATH * 2];
        const wchar_t* modName = nullptr;
        if (FindModFile(L"nativePC\\arc\\ui\\option.arc", modArc, &modName))
        {
            LogW(L"options: %s has its own arc\\ui\\option.arc; its menu pictures are used as they are", modName);
            return;
        }
        auto slot = reinterpret_cast<void**>(kTextureLoadSlot);
        if (reinterpret_cast<uintptr_t>(*slot) != kTextureLoad)
        {
            Log("options: unexpected rTexture vtable; label not drawn");
            return;
        }
        // Both are checked first (the slot above, the call in PatchCall); the read goes in first: without the load
        // hook it does nothing (t_loading stays null).
        if (!PatchCall(kTextureReadCallSite, kTextureRead, reinterpret_cast<void*>(&Hook_TextureRead)))
            return;
        s_realLoad = reinterpret_cast<LoadFn>(*slot);
        void* hook = reinterpret_cast<void*>(&Hook_TextureLoad);
        bool ok = WriteMemory(slot, &hook, sizeof(hook));
        Log("options: Enhanced label hook: %s", ok ? "ok" : "failed");
    }
}
