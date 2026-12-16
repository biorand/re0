#pragma once

// prog\game\pad\cPlayerPad.cpp. The class name is a guess: the folder has a cPlayerPad, and this is the player's
// controls (see the Co-op wiki page).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::pad
{
    /// The gamepad half of a player's controls (vtable 0xCE52F8 for channel 0, 0xCE5388 for channel 1). A slot ANDs a
    /// pad's buttons with its control type's mask: the switch-character slot (+0x4C, 0x5FDE50) reads
    /// sPad slot mPad's pressed buttons (+0x1A0) & ButtonMasks[mType].mMasks[kChangeCharacter].
    struct cPadControl
    {
        static constexpr uintptr_t kVtables[2] = {0xCE52F8, 0xCE5388}; ///< channel 0, channel 1
        static constexpr uint32_t kMaxTypes = 8;                       ///< a sanity bound on mType (the rows in use)

        uintptr_t mVtable;
        uint32_t mPad;  ///< +0x04, the sPad slot (sGamePad::heldButtons).
        uint32_t mType; ///< +0x08, the control type: the row of ButtonMasks.
    };
    static_assert(offsetof(cPadControl, mPad) == 0x04);
    static_assert(offsetof(cPadControl, mType) == 0x08);

    /// The keyboard half (vtable 0xCE54C0): 21 virtual-key codes (defaults at 0xCE5468: W S A D Space Space Shift W S
    /// Space F Up Down Left Right E V R Q Q C). Its switch-character slot (+0x4C, 0x5FF9D0) reads key 16's bit in
    /// sKeyboard::mTrg; Action held (+0x44) reads mOn.
    struct cKeyControl
    {
        static constexpr int kChangeCharacter = 16; ///< V by default.
        static constexpr uintptr_t kVtable = 0xCE54C0;

        uintptr_t mVtable;
        uint32_t mKeys[21]; ///< +0x04
    };
    static_assert(offsetof(cKeyControl, mKeys) == 0x04);

    /// One control type's button masks (a row of 0x2C bytes; BSS, filled at start-up).
    struct ButtonMasks
    {
        static constexpr int kChangeCharacter = 6; ///< +0x18 (0x5FDE6B reads 0xDD1100 = row 0 + 0x18)

        uint32_t mMasks[11];

        /// Row 0; row n follows at +n*0x2C.
        /// @address 0xDD10E8
        static inline ButtonMasks& mRows = interop::ref<ButtonMasks>(0xDD10E8);
    };
    static_assert(sizeof(ButtonMasks) == 0x2C);

    /// A player's controls, as the game asks them: each slot asks the pad scheme and the keyboard keymap and ORs the
    /// answers (constructor 0x5FE3E0). sGamePad hands them out.
    /// @address vtable 0xCE55E0
    class cPlayerPad
    {
    public:
        uintptr_t mVtable;
        cPadControl* mpPadControl; ///< +0x04
        cKeyControl* mpKeyControl; ///< +0x08

        /// Whether Action is held. What a door trigger asks (cond 31, 0x566790).
        /// @address vtable +0x44
        bool action() { return interop::vcall<0x44, &cPlayerPad::action>(this); }

        /// Whether Action was pressed this frame (0x563F40).
        /// @address vtable +0x48
        bool actionPressed() { return interop::vcall<0x48, &cPlayerPad::actionPressed>(this); }

        /// Whether the switch-character button was pressed this frame (0x5FF9A0: the pad scheme's or the keymap's).
        /// cRoomPhaseMain::move asks it for the zap (0x609358); +0x50 is the partner command's (0x609520).
        /// @address vtable +0x4C
        bool changeCharacterPressed() { return interop::vcall<0x4C, &cPlayerPad::changeCharacterPressed>(this); }

        /// Whether the map button was pressed this frame (0x5FF8F0; cRoomPhaseMain::move opens the map, 0x609298).
        /// @address vtable +0x88
        bool mapPressed() { return interop::vcall<0x88, &cPlayerPad::mapPressed>(this); }

        /// Whether the inventory button was pressed this frame (0x5FF940; cRoomPhaseMain::move opens the inventory,
        /// 0x60920E).
        /// @address vtable +0x8C
        bool inventoryPressed() { return interop::vcall<0x8C, &cPlayerPad::inventoryPressed>(this); }
    };
    static_assert(offsetof(cPlayerPad, mpPadControl) == 0x04);
    static_assert(offsetof(cPlayerPad, mpKeyControl) == 0x08);
}
