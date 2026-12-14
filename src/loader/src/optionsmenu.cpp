// Enhanced settings in the game's Options menu (biorand/re0#138): an extra entry, "Enhanced", first in the top list opens
// the Video page (uGUIOptionPcSetup) in a mode of our own, with our rows instead of the display settings. The Video page is
// the one page that draws its labels and values as text, so our rows need no pictures. The settings are the
// player's, not a seed's: they are kept in <game>\biorand-settings.ini.
//
// Jan 28 2025 build; see the Options Menu wiki page.
//  * Top list (uGUIOptionTop, vtable 0xCDF788): ids at +0x26C (10 slots), count +0x294. Its builder 0x5C8970
//    (vtable slot at 0xCDF79C) never adds id 6 (Auto Upload) on PC; the hook adds it first. Its band
//    of op_wd00 (and the page title) show the "Enhanced" picture of optionstex.cpp. Help lines:
//    0x5F2070(help, 5, helpIds[id], 0) at 0x5C866B and 0x5C8C04; id 6's help id is -1, the hook writes ours.
//  * uOptionManager reads the chosen id with 0x5C7C00 at 0x5CBAE5; the hook turns 6 into 5 (Video) and sets
//    s_custom, so the manager opens the Video page.
//  * Video page update 0x5C6390 (vtable slot at 0xCDF450), state +0x264: 1 open, 2 fade in, 3 input (0x5C6540),
//    4 fade out (applies the display settings when +0x268), 5 closed. In our mode the hook runs state 3 itself
//    and clears +0x268 before state 4, so the display settings are never touched.

#include "guard.h"
#include "hook.h"
#include "enhanced_label.h"
#include "loader.h"
#include "log.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace
{
    // Top list.
    constexpr uintptr_t kTopBuildSlot = 0xCDF79C;      // uGUIOptionTop vtable 0xCDF788 + 0x14
    constexpr uintptr_t kTopBuild = 0x5C8970;           // void __thiscall(top)
    constexpr size_t kTopIds = 0x26C;
    constexpr size_t kTopCount = 0x294;
    constexpr int kTopSlots = 10;
    constexpr int kIdBack = 9;
    constexpr int kIdVideo = 5;
    constexpr int kIdOurs = 6;                          // Auto Upload: never shown on PC
    constexpr uintptr_t kSetHelp = 0x5F2070;            // void __thiscall(help, int file, int id, bool force), ret 0xC
    constexpr uintptr_t kSetHelpCallSites[] = {0x5C866B, 0x5C8C04};
    constexpr uintptr_t kChosenId = 0x5C7C00;           // int __thiscall(top)
    constexpr uintptr_t kChosenIdCallSite = 0x5CBAE5;

    // Video page.
    constexpr uintptr_t kVideoUpdateSlot = 0xCDF450;
    constexpr uintptr_t kVideoUpdate = 0x5C6390;        // void __thiscall(page)
    constexpr uintptr_t kUnitMove = 0x5EFB50;           // void __thiscall(unit): the GUI unit's own per-frame work
    constexpr uintptr_t kVideoCursorLayout = 0x5C7020;  // void __thiscall(page): highlight, cursor bar, help line
    constexpr size_t kReady = 0x254;                    // u8
    constexpr size_t kManager = 0x260;
    constexpr size_t kState = 0x264;
    constexpr size_t kApply = 0x268;                    // u8: apply the display settings when closing
    constexpr size_t kCursor = 0x26C;
    constexpr size_t kArrowLeft = 0x29C;
    constexpr size_t kArrowRight = 0x2A0;
    constexpr size_t kHelp = 0x2A4;
    constexpr size_t kRows = 0x2A8;                     // cGUIInst*[8]
    constexpr size_t kChoices = 0x2C8;                  // cGUIInst*[8]
    constexpr size_t kValues = 0x308;                   // value message objects [8]
    constexpr int kVideoRows = 8;
    constexpr int kStateInput = 3;
    constexpr int kStateFadeOut = 4;
    constexpr int kStateClosed = 5;

    // Input and GUI helpers.
    constexpr uintptr_t kPressed = 0x5EF420;            // u32 __cdecl(): buttons pressed this frame
    constexpr uintptr_t kRepeated = 0x5EF340;           // u32 __cdecl(): with key repeat
    constexpr uintptr_t kFilterInput = 0x5CC570;        // void __thiscall(manager, u32* pressed, u32* repeated)
    constexpr uintptr_t kPad = 0xE2D7C8;                // sPad*
    constexpr size_t kPadConfirm = 0xB6C;               // u32 button mask
    constexpr size_t kPadCancel = 0xB70;
    constexpr uint32_t kUp = 0x10010, kDown = 0x40040, kLeft = 0x80080, kRight = 0x20020;
    constexpr uintptr_t kSubMenu = 0xDCEBD0;            // sSubMenu*: +0x25 == 1 also cancels
    constexpr uintptr_t kPlaySound = 0x5EECC0;          // void __cdecl(int id): 0x800 confirm, 0x801 cancel, 0x802 cursor
    constexpr uintptr_t kFade = 0xDCBEA4;               // sFade*: +0x20 uGUIFade*
    constexpr uintptr_t kFadeOut = 0x5AA410;            // void __thiscall(uGUIFade*, float seconds)
    constexpr uintptr_t kSetSequence = 0x880C70;        // void __thiscall(cGUIInst*, int): 5 highlighted, 1 normal
    constexpr uintptr_t kSetInstanceVisible = 0x5F0030; // void __thiscall(unit, cGUIInst*, bool)
    constexpr uintptr_t kSetValueText = 0x5F2E40;       // void __thiscall(obj, const char*): keeps the pointer
    constexpr uintptr_t kSetValueMessage = 0x5F2CF0;    // void __thiscall(obj, int file, int id, bool force)
    constexpr size_t kInstChildren = 0xE8;              // cGUIObj** of a cGUIInst
    constexpr size_t kValueFile = 0x164;                // value objects: message file and id (0x5F2CF0)
    constexpr size_t kValueId = 0x168;
    constexpr size_t kHelpCachedId = 0x188;             // help objects: the message id 0x5F2070 set last
    // The page title (title_pc, child 1 of the page's instance 0): op_wd06 (0, 0, 400, 54) reads
    // "Video"; ours shows the "Enhanced" picture optionstex.cpp draws into op_wd06 (enhanced_label.h).
    constexpr size_t kUnitInstances = 0xF8;             // cGUIInst** of a GUI unit
    constexpr size_t kTextureRect = 0xEC;               // float[4] "mTextureRect" of a cGUIObjTexture
    constexpr uintptr_t kSetTextureRect = 0x894C60;     // void __thiscall(cGUIObjTexture*, const float[4])
    constexpr float kVideoTitleRect[4] = {0.0f, 0.0f, 400.0f, 54.0f};

    using ThisFn = void(__thiscall*)(void*);

    // A setting of ours: a row of the page.
    struct Setting
    {
        const char* key;    // in biorand-settings.ini
        const char* label;
        const char* help;
        const char* const* values;
        int count;
        int value;
    };

    const char* const kOffOn[] = {"Off", "On"};
    Setting s_settings[] = {
        {"door_skip", "Door skip", "<CNTR>Skip the door animation between rooms.", kOffOn, 2, 0},
    };
    constexpr int kSettingCount = static_cast<int>(sizeof(s_settings) / sizeof(s_settings[0]));
    const char* const kTopHelp = "<CNTR>Enhanced settings.";

    ThisFn s_realTopBuild;
    ThisFn s_realVideoUpdate;
    bool s_custom;          // the Video page is ours until it closes
    bool s_dumped;
    int s_lastState = -1;
    // The labels' original messages, to put back when the page closes.
    struct Saved
    {
        void* obj;
        int file;
        int id;
    } s_savedLabels[kVideoRows];

    void* s_title; // the page's title object while it shows ours

    template <typename T>
    T& At(void* base, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(base) + offset);
    }

    void SetTextureRect(void* obj, const float* rect)
    {
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetTextureRect)(obj, rect);
    }

    bool LooksLikeObject(void* p);

    // The title object: the child of an instance (in option_pc, child 1 of instance 0) whose texture rect is the
    // "Video" title's.
    void* FindTitle(void* page)
    {
        return biorand::GuardedOr<void*>(nullptr, [&]() -> void* {
            auto insts = At<void**>(page, kUnitInstances);
            for (int i = 0; insts != nullptr && i < 64 && insts[i] != nullptr; i++)
            {
                auto children = At<void**>(insts[i], kInstChildren);
                for (int k = 0; children != nullptr && k < 6 && LooksLikeObject(children[k]); k++)
                {
                    void* c = children[k];
                    if (std::memcmp(&At<float>(c, kTextureRect), kVideoTitleRect, sizeof(kVideoTitleRect)) == 0)
                        return c;
                }
            }
            return nullptr;
        });
    }

    bool LooksLikeObject(void* p)
    {
        if (p == nullptr)
            return false;
        auto vt = biorand::GuardedOr<uintptr_t>(0, [&] { return *reinterpret_cast<uintptr_t*>(p); });
        return vt >= 0xCB1000 && vt < 0xD6A000;
    }

    void* Child(void* inst, int i)
    {
        return biorand::GuardedOr<void*>(nullptr, [&]() -> void* {
            auto children = At<void**>(inst, kInstChildren);
            return children != nullptr ? children[i] : nullptr;
        });
    }

    // The row's label: a child of the row instance of the value objects' class that isn't the value object.
    void* LabelObject(void* page, int row)
    {
        void* inst = At<void*>(page, kRows + 4 * row);
        void* value = At<void*>(page, kValues + 4 * row);
        if (inst == nullptr || !LooksLikeObject(value))
            return nullptr;
        uintptr_t valueVt = *reinterpret_cast<uintptr_t*>(value);
        for (int i = 0; i < 8; i++)
        {
            void* c = Child(inst, i);
            if (!LooksLikeObject(c))
                break;
            if (c != value && *reinterpret_cast<uintptr_t*>(c) == valueVt)
                return c;
        }
        return nullptr;
    }

    void DumpRows(void* page)
    {
        for (int r = 0; r < kVideoRows; r++)
        {
            void* insts[2] = {At<void*>(page, kRows + 4 * r), At<void*>(page, kChoices + 4 * r)};
            void* value = At<void*>(page, kValues + 4 * r);
            char line[512];
            int n = snprintf(line, sizeof(line), "options: row %d value %p (vt %08X)", r, value,
                             LooksLikeObject(value) ? *reinterpret_cast<unsigned*>(value) : 0);
            for (int k = 0; k < 2; k++)
            {
                n += snprintf(line + n, sizeof(line) - n, " | %s %p:", k == 0 ? "row" : "choice", insts[k]);
                for (int i = 0; i < 8 && insts[k] != nullptr; i++)
                {
                    void* c = Child(insts[k], i);
                    if (!LooksLikeObject(c))
                        break;
                    n += snprintf(line + n, sizeof(line) - n, " %08X%s", *reinterpret_cast<unsigned*>(c),
                                  c == value ? "*" : "");
                }
            }
            biorand::Log("%s", line);
        }
    }

    void SetValueText(void* obj, const char* text)
    {
        if (obj != nullptr)
            reinterpret_cast<void(__thiscall*)(void*, const char*)>(kSetValueText)(obj, text);
    }

    void SetHelpText(void* help, const char* text)
    {
        if (help == nullptr)
            return;
        auto vt = *reinterpret_cast<void***>(help);
        reinterpret_cast<void(__thiscall*)(void*, const char*, int, int)>(vt[0x5C / 4])(
            help, text, static_cast<int>(std::strlen(text)), -1);
        // 0x5F2070 skips a message it set last time (file +0x184, id +0x188): forget it, or the game's next help
        // line with that id would leave ours on screen.
        At<int>(help, kHelpCachedId) = -2;
    }

    void SetRowVisible(void* page, int row, bool visible)
    {
        for (size_t base : {kRows, kChoices})
        {
            void* inst = At<void*>(page, base + 4 * row);
            if (inst != nullptr)
                reinterpret_cast<void(__thiscall*)(void*, void*, bool)>(kSetInstanceVisible)(page, inst, visible);
        }
    }

    // Settings file.
    void SettingsPath(wchar_t (&path)[MAX_PATH * 2])
    {
        biorand::FormatPath(path, L"%s\\biorand-settings.ini", biorand::GameDir());
    }

    void LoadSettings()
    {
        wchar_t path[MAX_PATH * 2];
        SettingsPath(path);
        for (auto& s : s_settings)
        {
            wchar_t key[64];
            swprintf(key, 64, L"%hs", s.key);
            int v = static_cast<int>(GetPrivateProfileIntW(L"settings", key, s.value, path));
            s.value = v >= 0 && v < s.count ? v : 0;
            biorand::Log("options: %s=%d", s.key, s.value);
        }
    }

    void SaveSettings()
    {
        wchar_t path[MAX_PATH * 2];
        SettingsPath(path);
        for (auto& s : s_settings)
        {
            wchar_t key[64], value[16];
            swprintf(key, 64, L"%hs", s.key);
            swprintf(value, 16, L"%d", s.value);
            WritePrivateProfileStringW(L"settings", key, value, path);
        }
        biorand::LogW(L"options: saved %s", path);
    }

    // Our rows' text, every frame (the page's sequences may lay it out again).
    void ApplyTexts(void* page)
    {
        if (s_title == nullptr)
            s_title = FindTitle(page);
        if (s_title != nullptr)
            SetTextureRect(s_title, biorand::enhanced::kTitleRect);
        for (int r = 0; r < kVideoRows; r++)
        {
            bool used = r < kSettingCount;
            SetRowVisible(page, r, used);
            if (!used)
                continue;
            void* label = LabelObject(page, r);
            if (label != nullptr)
            {
                if (s_savedLabels[r].obj != label)
                    s_savedLabels[r] = {label, At<int>(label, kValueFile), At<int>(label, kValueId)};
                SetValueText(label, s_settings[r].label);
            }
            SetValueText(At<void*>(page, kValues + 4 * r), s_settings[r].values[s_settings[r].value]);
        }
    }

    void RestoreLabels(void* page)
    {
        for (int r = 0; r < kVideoRows; r++)
        {
            SetRowVisible(page, r, true);
            auto& s = s_savedLabels[r];
            if (s.obj != nullptr && s.file != 0x7FFFFFFF)
                reinterpret_cast<void(__thiscall*)(void*, int, int, bool)>(kSetValueMessage)(s.obj, s.file, s.id, true);
            s = {};
        }
    }

    void CursorChanged(void* page)
    {
        reinterpret_cast<ThisFn>(kVideoCursorLayout)(page);
        int cursor = At<int>(page, kCursor);
        SetHelpText(At<void*>(page, kHelp), s_settings[cursor].help);
    }

    void PlaySound(int id)
    {
        reinterpret_cast<void(__cdecl*)(int)>(kPlaySound)(id);
    }

    // State 3 of the page in our mode: the rows, Confirm and Cancel.
    void CustomInput(void* page)
    {
        if (At<uint8_t>(page, kReady) == 0)
            return;
        uint32_t pressed = reinterpret_cast<uint32_t(__cdecl*)()>(kPressed)();
        uint32_t repeated = reinterpret_cast<uint32_t(__cdecl*)()>(kRepeated)();
        reinterpret_cast<void(__thiscall*)(void*, uint32_t*, uint32_t*)>(kFilterInput)(At<void*>(page, kManager),
                                                                                       &pressed, &repeated);
        auto pad = *reinterpret_cast<uint8_t**>(kPad);
        auto subMenu = *reinterpret_cast<uint8_t**>(kSubMenu);
        bool cancel = (subMenu != nullptr && subMenu[0x25] == 1) || (pressed & At<uint32_t>(pad, kPadCancel)) != 0;
        bool confirm = !cancel && (pressed & At<uint32_t>(pad, kPadConfirm)) != 0;
        if (cancel || confirm)
        {
            // Both keep the changes: our settings take effect at once, like a toggle.
            PlaySound(confirm ? 0x800 : 0x801);
            At<uint8_t>(page, kApply) = 0;
            auto fade = *reinterpret_cast<uint8_t**>(kFade);
            if (fade != nullptr)
                reinterpret_cast<void(__thiscall*)(void*, float)>(kFadeOut)(At<void*>(fade, 0x20), 0.5f);
            At<int>(page, kState) = kStateFadeOut;
            SaveSettings();
            return;
        }

        int& cursor = At<int>(page, kCursor);
        if (repeated & kUp)
        {
            PlaySound(0x802);
            cursor = cursor > 0 ? cursor - 1 : kSettingCount - 1;
            CursorChanged(page);
        }
        else if (repeated & kDown)
        {
            PlaySound(0x802);
            cursor = cursor + 1 < kSettingCount ? cursor + 1 : 0;
            CursorChanged(page);
        }
        else if (repeated & (kLeft | kRight))
        {
            bool right = (repeated & kRight) != 0;
            PlaySound(0x802);
            auto& s = s_settings[cursor];
            s.value = (s.value + (right ? 1 : s.count - 1)) % s.count;
            reinterpret_cast<void(__thiscall*)(void*, int)>(kSetSequence)(At<void*>(page, right ? kArrowRight : kArrowLeft), 5);
            biorand::Log("options: %s=%d", s.key, s.value);
        }
    }

    void __fastcall Hook_VideoUpdate(void* page, void* /*edx*/)
    {
        int state = At<int>(page, kState);
        if (!s_custom)
        {
            s_realVideoUpdate(page);
            return;
        }
        if (state == kStateInput)
        {
            reinterpret_cast<ThisFn>(kUnitMove)(page);
            CustomInput(page);
            if (At<int>(page, kState) == kStateInput)
                ApplyTexts(page);
            s_lastState = state;
            return;
        }
        if (state == kStateFadeOut)
            At<uint8_t>(page, kApply) = 0;
        s_realVideoUpdate(page);
        int after = At<int>(page, kState);
        if (after != 0 && after != kStateClosed)
        {
            if (!s_dumped && after == kStateInput)
            {
                s_dumped = true;
                DumpRows(page);
            }
            if (s_lastState != after && after <= kStateInput)
            {
                if (At<int>(page, kCursor) >= kSettingCount)
                    At<int>(page, kCursor) = 0;
                CursorChanged(page);
            }
            ApplyTexts(page);
        }
        if (after == 0 && state == kStateClosed)
        {
            RestoreLabels(page);
            if (s_title != nullptr)
                SetTextureRect(s_title, kVideoTitleRect);
            s_title = nullptr;
            s_custom = false;
            biorand::Log("options: closed");
        }
        s_lastState = after;
    }

    void __fastcall Hook_TopBuild(void* top, void* /*edx*/)
    {
        s_realTopBuild(top);
        int& count = At<int>(top, kTopCount);
        int* ids = &At<int>(top, kTopIds);
        if (count < 1 || count >= kTopSlots)
            return;
        // First, above Display.
        int at = 0;
        for (int i = count; i > at; i--)
            ids[i] = ids[i - 1];
        ids[at] = kIdOurs;
        count++;
    }

    void __fastcall Hook_SetHelp(void* help, void* /*edx*/, int file, int id, int force)
    {
        if (id == -1)
        {
            SetHelpText(help, kTopHelp);
            return;
        }
        reinterpret_cast<void(__thiscall*)(void*, int, int, int)>(kSetHelp)(help, file, id, force);
    }

    int __fastcall Hook_ChosenId(void* top, void* /*edx*/)
    {
        int id = reinterpret_cast<int(__thiscall*)(void*)>(kChosenId)(top);
        s_custom = id == kIdOurs;
        if (s_custom)
        {
            biorand::Log("options: Enhanced settings");
            s_lastState = -1;
            return kIdVideo;
        }
        return id;
    }

    bool PatchCall(uintptr_t site, uintptr_t expected, void* hook)
    {
        auto p = reinterpret_cast<const uint8_t*>(site);
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        if (p[0] != 0xE8 || site + 5 + rel != expected)
        {
            biorand::Log("options: unexpected code at 0x%08X; not installed", static_cast<unsigned>(site));
            return false;
        }
        uint8_t code[5] = {0xE8};
        int32_t newRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (site + 5));
        std::memcpy(code + 1, &newRel, sizeof(newRel));
        return biorand::WriteMemory(reinterpret_cast<void*>(site), code, sizeof(code));
    }

    bool PatchSlot(uintptr_t slot, uintptr_t expected, void* hook, ThisFn& real)
    {
        auto p = reinterpret_cast<void**>(slot);
        if (reinterpret_cast<uintptr_t>(*p) != expected)
        {
            biorand::Log("options: unexpected vtable slot 0x%08X; not installed", static_cast<unsigned>(slot));
            return false;
        }
        real = reinterpret_cast<ThisFn>(*p);
        return biorand::WriteMemory(p, &hook, sizeof(hook));
    }
}

namespace biorand
{
    bool DoorSkipSetting()
    {
        return s_settings[0].value != 0;
    }

    void InstallOptionsMenu()
    {
        LoadSettings();
        // The entry goes in last: without the other hooks, choosing it would leave the menu black.
        bool ok = PatchSlot(kVideoUpdateSlot, kVideoUpdate, reinterpret_cast<void*>(&Hook_VideoUpdate), s_realVideoUpdate) &&
                  PatchCall(kChosenIdCallSite, kChosenId, reinterpret_cast<void*>(&Hook_ChosenId));
        for (auto site : kSetHelpCallSites)
            ok = ok && PatchCall(site, kSetHelp, reinterpret_cast<void*>(&Hook_SetHelp));
        ok = ok && PatchSlot(kTopBuildSlot, kTopBuild, reinterpret_cast<void*>(&Hook_TopBuild), s_realTopBuild);
        Log("options: Enhanced entry in the Options menu: %s", ok ? "ok" : "failed");
    }
}
