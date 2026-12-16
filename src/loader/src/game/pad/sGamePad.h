#pragma once

// prog\game\pad\sGamePad.cpp

#include "game/pad/cPlayerPad.h"
#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::pad
{
    /// The game's pads and each player's controls. The same object is read as MT Framework's sPad (pad slots at
    /// +n*0x2CC; see the Co-op wiki page), so sGamePad probably extends it.
    class sGamePad
    {
    public:
        struct Player
        {
            cPlayerPad* mpPad; ///< +0x00, the player's controls.
            uint32_t _04;
        };

        /// Player ch's controls (the dummy while a door loads). Read by the player's think (cPlayerThink::getPlayerPad,
        /// channel 0), the partner AI, the trigger scans, cRoomPhaseMain's menu keys and an enemy's grab; no menu reads
        /// it (the menus read the pads and the keyboard themselves).
        /// @address 0x600630
        cPlayerPad* getPlayerPad(int ch);

        /// Player `ch`'s (0, 1) gamepad control type (0..4, the Controls page's first row, sGameConfig +0x34):
        /// stores it in mControlTypes, then makes a new gamepad half for it and new controls for both players, and
        /// deletes the old ones (mPlayers[0].mpPad and [1] are replaced). A reader holding the old controls reads freed
        /// memory, and a slot that holds something not made here (noInputPad) is freed as if it were.
        /// @address 0x600AB0
        void setControlType(uint32_t ch, uint32_t type);

        /// Our name. The keyboard layout (config.ini `KeyboardType`; 0 the defaults, 1 the bindings in mKeys): stores
        /// it in mKeyboardType, then makes new keyboard halves from the bindings and new controls for both players,
        /// deleting the old ones, as setControlType does.
        /// @address 0x600C50
        void setKeyboardType(uint32_t type);

        uint8_t _00[0xB6C];
        uint32_t mConfirmMask; ///< +0xB6C, sPad's: the buttons that confirm in menus (uGameGUI::getPadTrigger adds Enter, F)
        uint32_t mCancelMask;  ///< +0xB70, sPad's: the buttons that cancel (getPadTrigger adds Esc)
        uint8_t _B74[0xBA0 - 0xB74];
        uint32_t mControlTypes[2]; ///< +0xBA0, players 1 and 2's gamepad control types (setControlType)
        uint8_t _BA8[0xBB8 - 0xBA8];
        uint32_t mKeyboardType; ///< +0xBB8, config.ini `KeyboardType` (setKeyboardType)
        uint8_t _BBC[0xBCD - 0xBBC];
        /// +0xBCD, 1 while the player plays on a gamepad, 0 on the keyboard (inferred: the GUI's button prompts
        /// read it, 0x5F1AA1 and others; uEnemyBase::getLeverCheckConutBias weighs a struggle more on a gamepad).
        uint8_t mPadInput;
        uint8_t _BCE[0xC24 - 0xBCE];
        /// +0xC24, the controls of players 1 and 2. getPlayerPad (0x600630) reads these, but hands out a dummy
        /// (+0xC34) while a door loads.
        Player mPlayers[2];
        /// +0xC34, the controls getPlayerPad hands out while input is off (vtable 0xCE58B8: nothing is pressed). Its
        /// first word; noInputPad() is the object.
        uint32_t mNoInput;

        /// The controls with nothing pressed (what getPlayerPad returns while a door loads or the game is paused).
        cPlayerPad* noInputPad() { return reinterpret_cast<cPlayerPad*>(&mNoInput); }

        /// sPad slot `pad`'s buttons held now (+pad*0x2CC +0x198; +0x1A0 pressed this frame, +0x1A4 released).
        uint32_t heldButtons(uint32_t pad) const
        {
            return pad < kPads ? *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(this) + pad * kPadSize + 0x198) : 0;
        }
        static constexpr uint32_t kPads = 4;
        static constexpr uint32_t kPadSize = 0x2CC;

        /// The calls of getPlayerPad in the players' own logic: cRoomPhaseMain::move (player 1's Action button at
        /// 0x608DB5 / 0x608DCF, the inventory 0x609209, the map 0x609292, the switch-character button 0x60934F, the
        /// partner command 0x609517), cPlayerThink::getPlayerPad (the think's input, vtable +0x50, 0x4F9F18),
        /// cPlayerSubThink::getPlayerPad (player 2's, the partner's direct control, 0x4F4BE8) and the Action triggers
        /// (cEventCheck::trig_SCAN_FOOT 0x564014, trig_SCAN_FRONT 0x56412B, trig_SCAN_DOOR 0x566853). Not the pause
        /// menu (sGamePause reads the pads itself), messages or cutscene skips.
        static constexpr uintptr_t kPlayerLogicCalls[] = {0x608DB5, 0x608DCF, 0x609209, 0x609292, 0x60934F, 0x609517,
                                                          0x4F9F18, 0x4F4BE8, 0x564014, 0x56412B, 0x566853};
        /// What they call (getPlayerPad), for a hook that redirects them.
        static constexpr uintptr_t kGetPlayerPad = 0x600630;

        /// The calls of setControlType that can come while the game plays: sGameConfig::setControlType (0x5453F0, for
        /// players 1 and 2; the Controls page calls it when its type changes and when it closes, from move line 22's
        /// job thread) and sGameConfig::inputSaveData (0x544FC0, the options read from the save file). Not the title's
        /// press-start (0x5ED0AB..0x5ED0C6) or sGamePad's start-up (0x5FFD5E).
        static constexpr uintptr_t kSetControlTypeCalls[] = {0x545401, 0x54540F, 0x545055, 0x545063};
        static constexpr uintptr_t kSetControlType = 0x600AB0;
        /// The call of setKeyboardType in uGUIOptionKeyConfig::applyParam (0x5C18D0), when the Controls page closes.
        /// Not sGamePad's start-up (0x5FFD53).
        static constexpr uintptr_t kSetKeyboardTypeCalls[] = {0x5C1970};
        static constexpr uintptr_t kSetKeyboardType = 0x600C50;

        /// The game's pads.
        /// @address 0xE2D7C8
        static inline sGamePad*& mpInstance = interop::ref<sGamePad*>(0xE2D7C8);
    };
    static_assert(offsetof(sGamePad, mPadInput) == 0xBCD);
    static_assert(offsetof(sGamePad, mConfirmMask) == 0xB6C);
    static_assert(offsetof(sGamePad, mCancelMask) == 0xB70);
    static_assert(offsetof(sGamePad, mControlTypes) == 0xBA0);
    static_assert(offsetof(sGamePad, mKeyboardType) == 0xBB8);
    static_assert(offsetof(sGamePad, mPlayers) == 0xC24);
    static_assert(offsetof(sGamePad, mNoInput) == 0xC34);
    static_assert(sizeof(sGamePad::Player) == 8);
}
