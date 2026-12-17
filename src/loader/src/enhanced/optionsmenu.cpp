// Enhanced settings in the game's Options menu (biorand/re0#138): an extra entry, "Enhanced", first in the top list opens
// the Video page (uGUIOptionPcSetup) in a mode of our own, with our rows instead of the display settings. The Video page is
// the one page that draws its labels and values as text, so our rows need no pictures. The settings are the
// player's, not a mod's: they are kept in the [ENHANCED] section of the game's own config.ini
// (%LOCALAPPDATA%\CAPCOM\RESIDENT EVIL 0 HD REMASTER\config.ini, beside [GRAPHICS] and [DISPLAY]). The game reads and
// writes that file one key at a time (GetPrivateProfileStringA / WritePrivateProfileStringA), so it keeps our section.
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
//    and clears +0x268 before state 4, so the display settings are never touched. The page's own fields (set when
//    its GUI is bound, 0x5C6CD0): +0x294 the title instance (title_pc is its child 1), +0x2A8/+0x2C8 the row and
//    value instances, +0x2E8 the row labels, +0x308 the values, +0x328/+0x32C/+0x330 the arrows' and rows'
//    mouse areas. Our state belongs to one page object: the manager can release the page (0x5CB4FA) and make
//    another, so it starts again when a different page shows up.

#include "guard.h"
#include "inventory.h"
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
    constexpr size_t kTitleInstance = 0x294;            // cGUIInst*: i_title_pc
    constexpr size_t kRows = 0x2A8;                     // cGUIInst*[8]
    constexpr size_t kChoices = 0x2C8;                  // cGUIInst*[8]
    constexpr size_t kLabels = 0x2E8;                   // the rows' label message objects [8]
    constexpr size_t kValues = 0x308;                   // value message objects [8]
    constexpr size_t kArrowLeftArea = 0x328;            // mouse areas (children 2 of the arrow and row instances)
    constexpr size_t kArrowRightArea = 0x32C;
    constexpr size_t kRowAreas = 0x330;                 // [8]
    constexpr int kVideoRows = 8;
    constexpr int kStateInput = 3;
    constexpr int kStateFadeOut = 4;
    constexpr int kStateClosed = 5;

    // Input and GUI helpers.
    constexpr uintptr_t kGetPadTrigger = 0x5EF420;      // uGameGUI: u32 __cdecl(): buttons pressed this frame
    constexpr uintptr_t kGetPadRepeat = 0x5EF340;       // uGameGUI: u32 __cdecl(): with key repeat
    constexpr uintptr_t kFilterInput = 0x5CC570;        // void __thiscall(manager, u32* pressed, u32* repeated)
    constexpr uintptr_t kPad = 0xE2D7C8;                // sPad*
    constexpr size_t kPadConfirm = 0xB6C;               // u32 button mask
    constexpr size_t kPadCancel = 0xB70;
    constexpr uint32_t kUp = 0x10010, kDown = 0x40040, kLeft = 0x80080, kRight = 0x20020;
    constexpr uintptr_t kSubMenu = 0xDCEBD0;            // sSubMenu*: +0x25 == 1 also cancels
    // uGameGUI::SC_FXReq: void __cdecl(int id): 0x800 confirm, 0x801 cancel, 0x802 cursor
    constexpr uintptr_t kFXReq = 0x5EECC0;
    constexpr uintptr_t kFade = 0xDCBEA4;               // sFade*: +0x20 uGUIFade*
    constexpr uintptr_t kStartBlackOut = 0x5AA410;      // void __thiscall(uGUIFade*, float seconds)
    // cGUIInstAnimation: void __thiscall(cGUIInst*, int): 5 highlighted, 1 normal
    constexpr uintptr_t kSetSequenceId = 0x880C70;
    // uGameGUI: bool __thiscall(unit, cGUIInst*, int sequence), ret 8
    constexpr uintptr_t kIsEndSequenceSame = 0x5EF650;
    constexpr uintptr_t kClicked = 0x5EF9F0;            // bool __cdecl(): the left mouse button was clicked
    constexpr uintptr_t kMousePos = 0x5EF170;           // float* __cdecl(float out[4])
    constexpr uintptr_t kMouseOver = 0x5EF730;          // bool __thiscall(unit, cGUIInst*, cGUIObj* area, const float*, int), ret 0x10
    // uGameGUI: cGUIObj* __thiscall(unit, cGUIInst*, int), ret 8
    constexpr uintptr_t kGetObjMessageGameFromIndex = 0x5EF240;
    constexpr uintptr_t kTextureClass = 0xD26138;       // cGUIObjTexture's vtable
    constexpr uintptr_t kSetInstActiveEx = 0x5F0030;    // uGameGUI: void __thiscall(unit, cGUIInst*, bool)
    constexpr uintptr_t kSetValueText = 0x5F2E40;       // void __thiscall(obj, const char*): keeps the pointer
    // cGUIObjMessageGame::setMessage: void __thiscall(obj, int file, int id, bool force)
    constexpr uintptr_t kObjMessageGameSetMessage = 0x5F2CF0;
    constexpr size_t kValueFile = 0x164;                // value objects: message file and id (0x5F2CF0)
    constexpr size_t kValueId = 0x168;
    constexpr size_t kHelpCachedId = 0x188;             // help objects: the message id 0x5F2070 set last
    // The page title (title_pc, child 1 of the title instance): op_wd06 (0, 0, 400, 54) reads "Video"; ours shows
    // the "Enhanced" picture optionstex.cpp draws into op_wd06 (enhanced_label.h), when it did.
    constexpr size_t kTextureRect = 0xEC;               // float[4] "mTextureRect" of a cGUIObjTexture
    constexpr uintptr_t kSetTextureRect = 0x894C60;     // void __thiscall(cGUIObjTexture*, const float[4])
    constexpr float kVideoTitleRect[4] = {0.0f, 0.0f, 400.0f, 54.0f};

    using ThisFn = void(__thiscall*)(void*);

    // A setting of ours: a row of the page.
    struct Setting
    {
        const char* key;    // in config.ini [ENHANCED]
        const char* label;
        const char* help;
        const char* const* values;    // shown
        const char* const* iniValues; // in config.ini, in the file's style (VSYNC=ON)
        int count;
        int value;
        bool (*available)(); // its hooks are in: the page shows it
    };

    const char* const kOffOn[] = {"Off", "On"};
    const char* const kFullscreenModes[] = {"Borderless", "Exclusive"};
    const char* const kIniFullscreenModes[] = {"BORDERLESS", "EXCLUSIVE"};
    const char* const kIniOffOn[] = {"OFF", "ON"};
    const char* const kInventorySizes[] = {"6 (normal)", "8"};
    const char* const kIniInventorySizes[] = {"6", "8"};
    const char* const kItemBoxModes[] = {"None", "Typewriters", "Boxes"};
    const char* const kIniItemBoxModes[] = {"NONE", "TYPEWRITER", "BOX"};
    enum
    {
        kDoorSkip,
        kSkipIntro,
        kDisableDemos,
        kFullscreen,
        kInventorySize,
        kItemBox,
        kItemBoxUI,
        kPlaceItems,
    };
    Setting s_settings[] = {
        {"DoorSkip", "Door skip", "<CNTR>Skip the door animation between rooms.", kOffOn, kIniOffOn, 2, 0,
         enhanced::DoorSkipInstalled},
        {"SkipIntro", "Skip intro video", "<CNTR>Go straight to the title screen when the game starts.", kOffOn,
         kIniOffOn, 2, 0, enhanced::TitleHooksInstalled},
        {"DisableDemos", "Disable demos", "<CNTR>Do not play the demo movies when the title screen is left idle.",
         kOffOn, kIniOffOn, 2, 0, enhanced::TitleHooksInstalled},
        // What the game's own Display > Full screen does (display.cpp); it takes effect at once.
        {"Fullscreen", "Full screen mode", "<CNTR>A borderless window over the monitor, or the game's exclusive mode.",
         kFullscreenModes, kIniFullscreenModes, 2, 0, enhanced::DisplayInstalled},
        {"InventorySize", "Inventory size", "<CNTR>Bag slots per character in new games (prototype). A save keeps its own.",
         kInventorySizes, kIniInventorySizes, 2, 0, enhanced::InventorySitesOk},
        // The item box (itembox.cpp) installs its hooks for the settings it starts with, so these apply at the next
        // start.
        {"ItemBox", "Item box",
         "<CNTR>A box both characters share: opened at any typewriter, or a box in each save room. Applies when the "
         "game starts.",
         kItemBoxModes, kIniItemBoxModes, 3, 0, enhanced::ItemBoxAvailable},
        {"ItemBoxUI", "Item box UI",
         "<CNTR>Show the whole box as a list, a page of 8 items. Off: 6 at a time in the partner's window. Applies "
         "when the game starts.",
         kOffOn, kIniOffOn, 2, 1, enhanced::ItemBoxAvailable},
        {"PlaceItems", "Place items on floor",
         "<CNTR>Leave in the inventory drops the item on the floor. Off: Leave is refused. Applies when the game "
         "starts.",
         kOffOn, kIniOffOn, 2, 1, enhanced::ItemBoxAvailable},
    };
    constexpr int kSettingCount = static_cast<int>(sizeof(s_settings) / sizeof(s_settings[0]));
    static_assert(kSettingCount <= kVideoRows);
    // The page's rows: the settings whose hooks are in, in order (BuildRows).
    Setting* s_rows[kVideoRows];
    int s_rowCount;
    const char* const kTopHelp = "<CNTR>Enhanced settings.";

    ThisFn s_realTopBuild;
    ThisFn s_realVideoUpdate;
    bool s_custom;          // the Video page is ours until it closes
    // Per page object (see the top): the page, its title object and the labels' original messages.
    void* s_page;
    int s_lastState = -1;
    void* s_title;
    struct Saved
    {
        void* obj;
        int file;
        int id;
    } s_savedLabels[kVideoRows];

    template <typename T>
    T& At(void* base, size_t offset)
    {
        return *reinterpret_cast<T*>(static_cast<uint8_t*>(base) + offset);
    }

    int BuildRows()
    {
        s_rowCount = 0;
        for (auto& s : s_settings)
            if (s.available())
                s_rows[s_rowCount++] = &s;
        return s_rowCount;
    }

    void SetTextureRect(void* obj, const float* rect)
    {
        reinterpret_cast<void(__thiscall*)(void*, const float*)>(kSetTextureRect)(obj, rect);
    }

    // A new page object: forget what belonged to the last one.
    void BindPage(void* page)
    {
        if (page == s_page)
            return;
        s_page = page;
        s_title = nullptr;
        s_lastState = -1;
        for (auto& saved : s_savedLabels)
            saved = {};
    }

    // title_pc: child 1 of the title instance, a texture object showing the "Video" title (or ours).
    void* FindTitle(void* page)
    {
        return enhanced::GuardedOr<void*>(nullptr, [&]() -> void* {
            void* inst = At<void*>(page, kTitleInstance);
            if (inst == nullptr)
                return nullptr;
            void* obj = reinterpret_cast<void*(__thiscall*)(void*, void*, int)>(kGetObjMessageGameFromIndex)(
                page, inst, 1);
            if (obj == nullptr || *reinterpret_cast<uintptr_t*>(obj) != kTextureClass)
                return nullptr;
            const float* rect = &At<float>(obj, kTextureRect);
            if (std::memcmp(rect, kVideoTitleRect, sizeof(kVideoTitleRect)) != 0 &&
                std::memcmp(rect, enhanced::label::kTitleRect, sizeof(kVideoTitleRect)) != 0)
                return nullptr;
            return obj;
        });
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
                reinterpret_cast<void(__thiscall*)(void*, void*, bool)>(kSetInstActiveEx)(page, inst, visible);
        }
    }

    // The game's config.ini (enhanced::GameConfigPath, configsave.cpp).
    constexpr wchar_t kConfigSection[] = L"ENHANCED";
    bool ConfigPath(wchar_t (&path)[MAX_PATH * 2])
    {
        return enhanced::GameConfigPath(path);
    }

    void LoadSettings()
    {
        wchar_t path[MAX_PATH * 2];
        if (!ConfigPath(path))
            return;
        for (auto& s : s_settings)
        {
            wchar_t key[64], value[64];
            swprintf(key, 64, L"%hs", s.key);
            GetPrivateProfileStringW(kConfigSection, key, L"", value, 64, path);
            for (int i = 0; i < s.count; i++)
            {
                wchar_t name[64];
                swprintf(name, 64, L"%hs", s.iniValues[i]);
                if (_wcsicmp(value, name) == 0)
                    s.value = i;
            }
            enhanced::Log("options: %s=%s", s.key, s.iniValues[s.value]);
        }
    }

    // The values stay as they are when a write fails, and the next close writes them again.
    bool SaveSettings()
    {
        wchar_t path[MAX_PATH * 2];
        if (!ConfigPath(path))
        {
            enhanced::Log("options: settings not saved (no Local AppData folder)");
            return false;
        }
        bool ok = true;
        for (auto& s : s_settings)
        {
            wchar_t key[64], value[64];
            swprintf(key, 64, L"%hs", s.key);
            swprintf(value, 64, L"%hs", s.iniValues[s.value]);
            if (!WritePrivateProfileStringW(kConfigSection, key, value, path))
            {
                enhanced::LogW(L"options: could not write %s to %s (error %lu)", key, path, GetLastError());
                ok = false;
            }
        }
        if (ok)
            enhanced::LogW(L"options: saved to [ENHANCED] in %s", path);
        return ok;
    }

    // Our rows' text, every frame (the page's sequences may lay it out again).
    void ApplyTexts(void* page)
    {
        // Without our picture in op_wd06 (a mod's option.arc, an unexpected texture) the title stays "Video".
        if (s_title == nullptr && enhanced::EnhancedTitleDrawn())
            s_title = FindTitle(page);
        if (s_title != nullptr)
            SetTextureRect(s_title, enhanced::label::kTitleRect);
        for (int r = 0; r < kVideoRows; r++)
        {
            bool used = r < s_rowCount;
            SetRowVisible(page, r, used);
            if (!used)
                continue;
            void* label = At<void*>(page, kLabels + 4 * r);
            if (label != nullptr)
            {
                if (s_savedLabels[r].obj != label)
                    s_savedLabels[r] = {label, At<int>(label, kValueFile), At<int>(label, kValueId)};
                SetValueText(label, s_rows[r]->label);
            }
            SetValueText(At<void*>(page, kValues + 4 * r), s_rows[r]->values[s_rows[r]->value]);
        }
    }

    void RestoreLabels(void* page)
    {
        for (int r = 0; r < kVideoRows; r++)
        {
            SetRowVisible(page, r, true);
            auto& s = s_savedLabels[r];
            if (s.obj != nullptr && s.file != 0x7FFFFFFF)
                reinterpret_cast<void(__thiscall*)(void*, int, int, bool)>(kObjMessageGameSetMessage)(
                    s.obj, s.file, s.id, true);
            s = {};
        }
    }

    void CursorChanged(void* page)
    {
        reinterpret_cast<ThisFn>(kVideoCursorLayout)(page);
        int cursor = At<int>(page, kCursor);
        SetHelpText(At<void*>(page, kHelp), s_rows[cursor]->help);
    }

    void PlaySound(int id)
    {
        reinterpret_cast<void(__cdecl*)(int)>(kFXReq)(id);
    }

    void ChangeValue(void* page, bool right)
    {
        PlaySound(0x802);
        auto& s = *s_rows[At<int>(page, kCursor)];
        s.value = (s.value + (right ? 1 : s.count - 1)) % s.count;
        reinterpret_cast<void(__thiscall*)(void*, int)>(kSetSequenceId)(
            At<void*>(page, right ? kArrowRight : kArrowLeft), 5);
        enhanced::Log("options: %s=%s", s.key, s.iniValues[s.value]);
    }

    bool MouseOver(void* page, size_t inst, size_t area, const float* pos)
    {
        return reinterpret_cast<bool(__thiscall*)(void*, void*, void*, const float*, int)>(kMouseOver)(
            page, At<void*>(page, inst), At<void*>(page, area), pos, 1);
    }

    // State 3 of the page in our mode: the rows, the arrows, Confirm and Cancel (as 0x5C6540, for our rows).
    void CustomInput(void* page)
    {
        if (At<uint8_t>(page, kReady) == 0)
            return;
        // An arrow's flash (sequence 5) goes back to 1 when it ends, so the next press flashes it again.
        for (size_t arrow : {kArrowLeft, kArrowRight})
        {
            void* inst = At<void*>(page, arrow);
            if (inst != nullptr && reinterpret_cast<bool(__thiscall*)(void*, void*, int)>(kIsEndSequenceSame)(
                page, inst, 5))
                reinterpret_cast<void(__thiscall*)(void*, int)>(kSetSequenceId)(inst, 1);
        }
        uint32_t pressed = reinterpret_cast<uint32_t(__cdecl*)()>(kGetPadTrigger)();
        uint32_t repeated = reinterpret_cast<uint32_t(__cdecl*)()>(kGetPadRepeat)();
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
                reinterpret_cast<void(__thiscall*)(void*, float)>(kStartBlackOut)(At<void*>(fade, 0x20), 0.5f);
            At<int>(page, kState) = kStateFadeOut;
            SaveSettings();
            return;
        }

        int& cursor = At<int>(page, kCursor);
        int oldCursor = cursor;
        bool left = (repeated & kLeft) != 0, right = !left && (repeated & kRight) != 0;
        if (!left && !right && (repeated & (kUp | kDown)) == 0 && reinterpret_cast<bool(__cdecl*)()>(kClicked)())
        {
            float pos[4];
            reinterpret_cast<float*(__cdecl*)(float*)>(kMousePos)(pos);
            if (MouseOver(page, kArrowLeft, kArrowLeftArea, pos))
                left = true;
            else if (MouseOver(page, kArrowRight, kArrowRightArea, pos))
                right = true;
            else
                for (int r = 0; r < s_rowCount; r++)
                    if (MouseOver(page, kRows + 4 * r, kRowAreas + 4 * r, pos))
                        cursor = r;
            if (cursor != oldCursor)
            {
                PlaySound(0x802);
                CursorChanged(page);
            }
        }
        if (left || right)
            ChangeValue(page, right);
        else if (repeated & kUp)
        {
            PlaySound(0x802);
            cursor = cursor > 0 ? cursor - 1 : s_rowCount - 1;
            CursorChanged(page);
        }
        else if (repeated & kDown)
        {
            PlaySound(0x802);
            cursor = cursor + 1 < s_rowCount ? cursor + 1 : 0;
            CursorChanged(page);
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
        BindPage(page);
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
            if (s_lastState != after && after <= kStateInput)
            {
                if (At<int>(page, kCursor) >= s_rowCount)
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
            s_page = nullptr;
            s_custom = false;
            enhanced::Log("options: closed");
        }
        s_lastState = after;
    }

    void __fastcall Hook_TopBuild(void* top, void* /*edx*/)
    {
        s_realTopBuild(top);
        // Without the hooks of any setting there is nothing to offer.
        if (BuildRows() == 0)
            return;
        int& count = At<int>(top, kTopCount);
        int* ids = &At<int>(top, kTopIds);
        if (count < 1 || count >= kTopSlots)
            return;
        // First, above Display.
        for (int i = count; i > 0; i--)
            ids[i] = ids[i - 1];
        ids[0] = kIdOurs;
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
            BuildRows();
            enhanced::Log("options: Enhanced settings");
            s_page = nullptr; // bound again on the page's next update
            return kIdVideo;
        }
        return id;
    }

    // A hook: a `call rel32` or a vtable slot that must hold `expected`. All are checked before any is written,
    // and written ones are put back if a later write fails, so the menu is never left half hooked.
    struct Hook
    {
        uintptr_t site;
        uintptr_t expected;
        void* hook;
        bool call; // else a vtable slot
    };

    bool HookIsExpected(const Hook& h)
    {
        auto p = reinterpret_cast<const uint8_t*>(h.site);
        if (!h.call)
            return *reinterpret_cast<const uintptr_t*>(h.site) == h.expected;
        int32_t rel;
        std::memcpy(&rel, p + 1, sizeof(rel));
        return p[0] == 0xE8 && h.site + 5 + rel == h.expected;
    }

    bool WriteHook(const Hook& h, bool install)
    {
        if (!h.call)
        {
            uintptr_t v = install ? reinterpret_cast<uintptr_t>(h.hook) : h.expected;
            return enhanced::WriteMemory(reinterpret_cast<void*>(h.site), &v, sizeof(v));
        }
        uint8_t code[5] = {0xE8};
        uintptr_t target = install ? reinterpret_cast<uintptr_t>(h.hook) : h.expected;
        int32_t rel = static_cast<int32_t>(target - (h.site + 5));
        std::memcpy(code + 1, &rel, sizeof(rel));
        return enhanced::WriteMemory(reinterpret_cast<void*>(h.site), code, sizeof(code));
    }

    bool InstallHooks(const Hook* hooks, size_t count)
    {
        for (size_t i = 0; i < count; i++)
            if (!HookIsExpected(hooks[i]))
            {
                enhanced::Log("options: unexpected code at 0x%08X; Enhanced entry not installed",
                             static_cast<unsigned>(hooks[i].site));
                return false;
            }
        for (size_t i = 0; i < count; i++)
            if (!WriteHook(hooks[i], true))
            {
                while (i-- > 0)
                    WriteHook(hooks[i], false);
                enhanced::Log("options: could not write 0x%08X; Enhanced entry not installed",
                             static_cast<unsigned>(hooks[i].site));
                return false;
            }
        return true;
    }
}

namespace enhanced
{
    bool DoorSkipSetting()
    {
        return s_settings[kDoorSkip].value != 0;
    }

    bool SkipIntroSetting()
    {
        return s_settings[kSkipIntro].value != 0;
    }

    int InventorySizeSetting()
    {
        static const int kSizes[] = {6, 8};
        return kSizes[s_settings[kInventorySize].value];
    }

    bool DisableDemosSetting()
    {
        return s_settings[kDisableDemos].value != 0;
    }

    bool FullscreenExclusiveSetting()
    {
        return s_settings[kFullscreen].value != 0;
    }

    void SetFullscreenExclusiveSetting(bool exclusive)
    {
        s_settings[kFullscreen].value = exclusive ? 1 : 0;
        Log("options: %s=%s (test)", s_settings[kFullscreen].key, s_settings[kFullscreen].iniValues[s_settings[kFullscreen].value]);
        SaveSettings();
    }

    int ItemBoxModeSetting()
    {
        return s_settings[kItemBox].value;
    }

    bool ItemBoxUISetting()
    {
        return s_settings[kItemBoxUI].value != 0;
    }

    bool PlaceItemsSetting()
    {
        return s_settings[kPlaceItems].value != 0;
    }

    void InstallOptionsMenu()
    {
        LoadSettings();
        InstallOptionsLabel();
        s_realVideoUpdate = reinterpret_cast<ThisFn>(kVideoUpdate);
        s_realTopBuild = reinterpret_cast<ThisFn>(kTopBuild);
        const Hook hooks[] = {
            {kVideoUpdateSlot, kVideoUpdate, reinterpret_cast<void*>(&Hook_VideoUpdate), false},
            {kChosenIdCallSite, kChosenId, reinterpret_cast<void*>(&Hook_ChosenId), true},
            {kSetHelpCallSites[0], kSetHelp, reinterpret_cast<void*>(&Hook_SetHelp), true},
            {kSetHelpCallSites[1], kSetHelp, reinterpret_cast<void*>(&Hook_SetHelp), true},
            {kTopBuildSlot, kTopBuild, reinterpret_cast<void*>(&Hook_TopBuild), false},
        };
        bool ok = InstallHooks(hooks, sizeof(hooks) / sizeof(hooks[0]));
        Log("options: Enhanced entry in the Options menu: %s", ok ? "ok" : "failed");
    }
}
