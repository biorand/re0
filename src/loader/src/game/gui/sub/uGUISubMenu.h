#pragma once

// prog\game\gui\sub\uGUISubMenu.cpp

#include "game/gui/uGameGUI.h"
#include "interop/interop.h"
#include "mt/MtVector3.h"
#include "mt/cGUIInstance.h"
#include "mt/cGUIVarInt.h"
#include "mt/rGUI.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    class cBaggage;
    class uItem;
    class uPlayerBase;
}

namespace game::gui
{
    class cGUIObjMessageGame;
    class uGUICostume;

    /// The inventory's GUI (sSubMenu +0x60): the bags, the partner's window and both characters' condition.
    ///
    /// Its move (0x5DCB60) runs moveSubMenuMain while mSubFlow is 0: the bag window, the commands, the item window
    /// and the partner's bag (mState, see moveSubMenuMain). The other sub-flows are the item check (1), the item
    /// pickup (2), the file list (3), the partner menu (4), the costume change (5) and the closing (6).
    /// @address vtable 0xCE2270
    class uGUISubMenu : public uGameGUI
    {
    public:
        /// A bag window's GUI (0x98 bytes, filled by _onLoadEnd_Item 0x5DBD70): mMainBag is the controlled
        /// character's, mSubBag the partner's. A two-slot item shows on its pair's big icon instead of the slots'.
        struct BagWindow
        {
            /// The slots in a bag window: 3 rows of 2.
            static constexpr int kSlots = 6;
            /// The rows of a bag window (a row is a pair of slots).
            static constexpr int kPairs = kSlots / 2;

            mt::cGUIInstAnimation* mpPairIcons[kPairs]; ///< +0x00, a pair of slots' big icon (a two-slot item), by row
            mt::cGUIInstAnimation* mpIcons[kSlots];     ///< +0x0C, the slots' icons
            mt::cGUIInstAnimation* mpCounts[kSlots];    ///< +0x24, the slots' amounts
            mt::cGUIInstAnimation* mpEquipped[4];       ///< +0x3C, the equipped weapon's box
            /// +0x4C, the window's cursor (mMainBag: the bag cursor; mSubBag: 0)
            mt::cGUIInstAnimation* mpCursor;
            /// +0x50, the second cursor (mMainBag: the combine target's; mSubBag: the partner's bag cursor)
            mt::cGUIInstAnimation* mpCursor2;
            mt::cGUIObject* mpCountObjects[kSlots];     ///< +0x54, the amounts' text objects
            mt::cGUIObject* mpEquippedObjects[2];       ///< +0x6C, the equipped boxes' objects
            mt::cGUIObject* mpPairHits[kPairs];         ///< +0x74, the pair icons' mouse areas
            mt::cGUIObject* mpIconHits[kSlots];         ///< +0x80, the slots' mouse areas
        };

        /// More bag slots than the game's 6: our extension, for enhanced/inventory.cpp's 8-slot bags. The screen walks
        /// a bag's slots by position, 0..count-1 in rows of 2, and its cursors hold a slot's index (cBaggage::slot);
        /// the game's slots 0..5 are at the positions of the same number. The rows past a window's three show in
        /// cells the extension makes: the screen puts its cursors on them, tests the mouse on them, and fills them in
        /// a divide. Positions 6 and up only.
        class SlotCells
        {
        public:
            /// How many slots bag has (6 for a bag the game made, such as the item box's view).
            virtual int count(chara::cBaggage* bag) = 0;
            /// The slot index at position.
            virtual int index(int position) = 0;
            /// The icon of position in the controlled character's window (main) or the partner's.
            virtual mt::cGUIInstAnimation* icon(bool main, int position) = 0;
            /// The big icon (a two-slot item) of row.
            virtual mt::cGUIInstAnimation* pairIcon(bool main, int row) = 0;
            /// The mouse area of position's icon.
            virtual mt::cGUIObject* iconHit(bool main, int position) = 0;
            /// The mouse area of row's big icon.
            virtual mt::cGUIObject* pairHit(bool main, int row) = 0;
            /// The amount of position, and its number object.
            virtual mt::cGUIInstAnimation* amount(bool main, int position) = 0;
            virtual mt::cGUIObject* amountNumber(bool main, int position) = 0;
            /// Shows item id's icon on position's icon.
            virtual void setIconItem(bool main, int position, int id) = 0;
        };
        /// The extension in use, or nullptr: the game's 6 slots.
        static inline SlotCells* spSlotCells = nullptr;

        /// An item box: our extension, for enhanced/itembox.cpp's box shared by both characters. While it is open, the
        /// partner's bag (sItem::GetSubBag) is a six-slot view of the box in the partner's window, which the partner's
        /// cursor scrolls at the view's first and last rows instead of wrapping. Each method stands for a patch that
        /// itembox.cpp writes into the original moveSubMenuMain when the port doesn't run (the original's address is
        /// given), and does what that patch does. The port calls them only while open() is true, except canDrop, as
        /// their patches only change something while the box is open; their closed-box behaviour is the original's
        /// for 6 slots, which a bag of 8 can't use.
        class ItemBox
        {
        public:
            /// Whether the box is open: the partner's bag is its view.
            virtual bool open() = 0;
            /// Whether the item window's Drop row may drop items (allow_leave); else it refuses with sound 0x805 and
            /// the state stays (0x5E39A4, 0x5E39AD). Asked whenever there is an item box, open or not.
            virtual bool canDrop() = 0;
            /// The opening shows the partner's window, which is the box: sets mPartnerShown, and the port asks for
            /// flow 1 instead of 4 (0x5E1EBF).
            virtual void opening(uGUISubMenu* menu) = 0;
            /// The fade has ended, before the state goes to Bag: the box can be used alone (mPartnerMode), and the box
            /// list shows (0x5E1EF6).
            virtual void started(uGUISubMenu* menu) = 0;
            /// The controlled character has changed (playerChange): mPartnerMode for the new one (0x5E2F3A).
            virtual void playerChanged(uGUISubMenu* menu) = 0;
            /// The partner's bag's direction keys (getPadRepeat's bits): the box list remaps them, and turns a page for
            /// left and right. Returns the keys the cursor then follows (0x5E3BC5).
            virtual uint32_t partnerKeys(uGUISubMenu* menu, uint32_t keys) = 0;
            /// Up from the partner's top row: scrolls the view up a row (0x5E3BDA). The cursor then stays.
            virtual void scrollUp(uGUISubMenu* menu) = 0;
            /// Down to slot (the cursor's + 2): scrolls the view down a row past its last one. Returns the slot the
            /// cursor goes to, 6 or more for none (0x5E3CA5).
            virtual int scrollDown(uGUISubMenu* menu, int slot) = 0;
            /// Left from slot 0: scrolls the view up a row. Returns the slot the cursor goes to (0x5E3D61).
            virtual int scrollLeft(uGUISubMenu* menu) = 0;
            /// Right from a one-slot item to slot (6, past the view): scrolls the view down a row. Returns the slot the
            /// cursor goes to (0x5E3E6D).
            virtual int scrollRight(uGUISubMenu* menu, int slot) = 0;
            /// Right from a two-slot item to slot (6 or 7, past the view): the same (0x5E3ECA).
            virtual int scrollRightTwo(uGUISubMenu* menu, int slot) = 0;
            /// Whether a click in the partner's window counts: not while the box list covers it (0x5E3EE5).
            virtual bool clicks(uGUISubMenu* menu) = 0;
            /// An exchange is about to count bag's free slots for an item of block slots from the controlled
            /// character's bag: for a two-slot item, the box makes room in its view, and may move mPartnerCursor
            /// (0x5E4204).
            virtual void makeRoom(uGUISubMenu* menu, chara::cBaggage* bag, int block) = 0;
        };
        /// The item box in use, or nullptr: no item box.
        static inline ItemBox* spItemBox = nullptr;

        // mState: moveSubMenuMain's states.
        static constexpr int kStateOpen = 0;         ///< plays the opening
        static constexpr int kStateOpening = 1;      ///< waits for the fade
        static constexpr int kStateBag = 2;          ///< the cursor in the bag (mCursor, mCursorOnPersonal)
        static constexpr int kStateCommands = 3;     ///< the commands above the bag (mCommandCursor)
        static constexpr int kStatePlayerChange = 4; ///< changes the controlled character
        static constexpr int kStateItemOpen = 5;     ///< the item window opens
        static constexpr int kStateItem = 6;         ///< the item window (mItemPropCursor)
        static constexpr int kStatePartnerBag = 7;   ///< the cursor in the partner's bag (mPartnerCursor): exchange
        static constexpr int kStateDivide = 8;       ///< divides an amount between the two bags (mDivideAmount)
        static constexpr int kStateDropAsk = 9;      ///< "Drop it?"
        static constexpr int kStateDrop = 10;        ///< waits for the item's model, then drops it
        static constexpr int kStateCombine = 11;     ///< picks the item to combine with (mCombineCursor)

        // mItemPropCommands: the item window's rows.
        /// The item window's Use row.
        static constexpr int kPropUse = 0;
        /// The item window's Equip row.
        static constexpr int kPropEquip = 1;
        /// The item window's Combine row.
        static constexpr int kPropCombine = 2;
        /// The item window's Check row (the item check, sub-flow 1).
        static constexpr int kPropCheck = 3;
        /// The item window's Drop row.
        static constexpr int kPropDrop = 4;
        /// The item window's Exchange row.
        static constexpr int kPropExchange = 5;
        /// The item window's Close row.
        static constexpr int kPropClose = 6;

        /// mCommandCursor's Exit.
        static constexpr int kCommandExit = 4;
        /// The number of commands above the bag (mpCommands).
        static constexpr int kCommands = 5;

        /// Shows amount of item id in a bag window's number object (an infinite 0xFFFF as the infinity sign; the
        /// numbers of items 0xB, 0xC and 0x28 as a gauge).
        /// @address 0x5DC090
        void _setupItemBag_setItemNum(mt::cGUIObject* number, int id, int amount);

        /// Sets the GUI's switch (mpVarSwitch) to flow.
        /// @address 0x5DC170
        void changeFlow(int flow);

        /// Whether the controlled character may be changed now (the partner is there and nothing forbids it); asks
        /// for it.
        /// @address 0x5DC1B0
        bool checkPlayerChange(bool flag);

        /// Closes the item window.
        /// @address 0x5DC270
        void endItemProperty();

        /// Combines the item window's item (mCursor or the personal item) with the combine target: item id, in amount.
        /// @return 1 (al) when it combined.
        /// @address 0x5DC3B0
        uint8_t executeCombine(int id, int amount);

        /// The button that closes the screen straight away (the map's or the status screen's own button).
        /// @address 0x5DC850
        uint32_t getDirectExitButton();

        /// The controlled player (sPlayer::getMain).
        /// @address 0x5DC970
        chara::uPlayerBase* getMainPlayer();

        /// The partner, or null (story flag 0x30 off: alone).
        /// @address 0x5DC9C0
        chara::uPlayerBase* getSubPlayer();

        /// Whether item id can be divided with item other (other 0 or the same item; id a stackable item: 0xE,
        /// 0x20..0x29, 0x37). Our name.
        /// @address 0x5DCA30
        static bool isDivideItem(int id, int other);

        /// Whether item id is 0x5A or 0x5B (they can't be dropped or exchanged). The Switch build's isOmakeItem.
        /// @address 0x5DCA60
        bool isOmakeItem(int id);

        /// Changes the controlled character (the partner's window shows the other bag).
        /// @address 0x5E6000
        void playerChange(bool flag);

        /// Loads item id's model for chara (0x71 a floor item) so that it can be dropped (kStateDrop waits for it).
        /// @address 0x5E6230
        void preLoadItemModel(int chara, int id);

        /// Shows message id of group type in the description line.
        /// @address 0x5E6630
        void setDescriptionMessage(int type, uint32_t id);

        /// Shows message id of group type and waits for a key (the refusals).
        /// @address 0x5E66A0
        void setPadWaitMessage(int type, uint32_t id);

        /// Redraws both bag windows from the bags.
        /// @address 0x5E7240
        void setupItemBag();

        /// Redraws both bag windows during a divide: the two slots' amounts with mDivideAmount moved, and the item in
        /// the empty one of them. Ported to C++ (uGUISubMenu.cpp), for slots past the window's six; only the port
        /// calls it.
        /// @address 0x5E7370
        void setupItemBagOnDivide();

        /// Sets both characters' condition display (the ECG's sequence from sSubMenu's condition of the life:
        /// 0x5DC900, and the poison state) and shows or hides the partner's. Only at the screen's start (0x5E7E25),
        /// after an item was used (0x5E330F) and after a character change (0x5E6188): the game is paused in a menu.
        /// Each setting is a cGUIInstAnimation::setSequenceId (0x880C70), which does nothing when it is the same.
        /// @address 0x5E7C30
        void setupPlayerStatus();

        /// Opens the item window for mode, which sets its layout: 0 and 1 are an item and a weapon or ammo (item id
        /// 0x18 or less) with the partner there (mPartnerMode 0), 4 and 5 the same with the partner absent; 2 an omake
        /// item, 3 an empty slot (partner there only), 6 the personal item, 7 the suitcase's personal item.
        /// @address 0x5E8160
        void startItemProperty(int mode, bool flag);

        /// The inventory screen's main state machine (mState, the k*State constants), run by move while mSubFlow is
        /// 0. Implemented here (the port of the original; enhanced/submenu.cpp jumps to it whenever the original is the
        /// Jan 28 2025 build's); behaves as the original with 6 bag slots, and with itembox.cpp's patches through
        /// spItemBox.
        /// @address 0x5E1D10
        void moveSubMenuMain();

        /// Whether the parts setupPlayerStatus sets exist: not in the first frames of the first opening (the GUI still
        /// loads; seen in game: null for ~80 ms of the join's item-get screen).
        bool statusReady() const
        {
            return mpMainStatus != nullptr && mpSubStatus != nullptr && mpMainCondition != nullptr &&
                   mpSubCondition != nullptr && mpSubWindow != nullptr;
        }

        uint8_t _00[0xF0];
        mt::rGUI* mpGUI; ///< +0xF0, the GUI file (its texture table holds the slots' icons)
        uint8_t _F4[0x284 - 0xF4];
        uGUICostume* mpCostume;  ///< +0x284, the costume change the suitcase opens (sub-flow 5)
        uint8_t _288[0x289 - 0x288];
        uint8_t mCommand0Enabled; ///< +0x289, 0: command 0 can't be picked
        uint8_t _28A[0x28B - 0x28A];
        /// +0x28B, the partner: 0 with the player (Exchange opens the partner's bag), 1 and 3 elsewhere (messages
        /// 0x12, 0x13), 2 none (message 0x2E). The item window's mode depends on it.
        uint8_t mPartnerMode;
        uint8_t mCanEquip;     ///< +0x28C, 0: Equip refused (message 0x2B)
        uint8_t mCanDrop;      ///< +0x28D, 0: Drop refused (message 0x2E)
        uint8_t mCanUseItem68; ///< +0x28E, 0: item 0x68 can't be used
        uint8_t _28F[0x290 - 0x28F];
        int32_t mSubFlow;      ///< +0x290, 0 this state machine; 1..6 the other screens (see the class)
        int32_t mState;        ///< +0x294, moveSubMenuMain's state
        int32_t mCheckStep;    ///< +0x298, sub-flow 1's (0 at its start)
        int32_t mFileStep;     ///< +0x29C, sub-flow 3's
        uint8_t _2A0[0x2A4 - 0x2A0];
        int32_t mCostumeStep;  ///< +0x2A4, sub-flow 5's
        int32_t mPickupStep;   ///< +0x2A8, sub-flow 2's start: 3 cancelled, 7 the item was used or equipped
        int32_t mResult;       ///< +0x2AC, sub-flow 6's: 1 and 2 commands 1 and 3, 3 closed
        int32_t mCommandCursor; ///< +0x2B0, 0..4 (kCommandExit)
        int32_t mCursor;        ///< +0x2B4, the bag cursor: a slot of the controlled character's bag
        int32_t mCombineCursor; ///< +0x2B8, the combine target's slot
        int32_t mPartnerCursor; ///< +0x2BC, the partner's bag cursor
        uint8_t _2C0[0x2C4 - 0x2C0];
        uint8_t mCursorOnSecondHalf;  ///< +0x2C4, mCursor came up onto a two-slot item's second slot
        uint8_t mCombineOnSecondHalf; ///< +0x2C5, the combine target is on a two-slot item's second slot
        uint8_t mPartnerOnSecondHalf; ///< +0x2C6, the partner's cursor is on a two-slot item's second slot
        uint8_t _2C7[0x2C8 - 0x2C7];
        uint8_t mCursorOnPersonal;  ///< +0x2C8, the bag cursor is on the personal item
        uint8_t mCombineOnPersonal; ///< +0x2C9, the combine target is the personal item
        uint8_t mPartnerShown;      ///< +0x2CA, the partner's window is out (flows 6 / 7)
        uint8_t _2CB[0x2CC - 0x2CB];
        uint8_t mChangeOnExit;      ///< +0x2CC, the exit changes the character first (story flag 0x179)
        uint8_t _2CD[0x2CE - 0x2CD];
        uint8_t mChangeRequest;     ///< +0x2CE, a character change was asked for
        uint8_t _2CF[0x324 - 0x2CF];
        int32_t mDivideAmount;      ///< +0x324, what kStateDivide moves into the controlled character's slot
        uint8_t _328[0x32C - 0x328];
        int32_t mItemPropMode;      ///< +0x32C, the item window's layout (8, 9 the tall one)
        int32_t mItemPropCommands[5]; ///< +0x330, the item window's rows (kProp*)
        int32_t mItemPropCount;     ///< +0x344, the number of rows shown
        int32_t mItemPropCursor;    ///< +0x348, the item window's row under the cursor (an index of mItemPropCommands)
        float mItemPropBaseY;       ///< +0x34C, the item window cursor's y on row 0
        uint8_t _350[0x388 - 0x350];
        uint8_t mPickupDone;        ///< +0x388, the picked-up item was used or equipped
        uint8_t mEventItemDone;     ///< +0x389, mMenuType 3: an item was given
        uint8_t _38A[0x38C - 0x38A];
        /// +0x38C, the floor item the item screen offers (setupPickupItem 0x5E7C00, from sSubMenu::SubPict_Ready_Get);
        /// the screen's take deletes it (sItemPut::DeleteItem) and clears this (0x5D7950, 0x5E67A5).
        chara::uItem* mpPickupItem;
        int32_t mPickupItemId;      ///< +0x390, its item
        int32_t mPickupItemAmount;  ///< +0x394, its amount
        int32_t mDropArea;          ///< +0x398, sItemPut::GetFreeArea's for the drop, or -1
        uint8_t _39C[0x3F4 - 0x39C];
        mt::cGUIInstAnimation* mpCommands[kCommands]; ///< +0x3F4, the commands (4 Exit)
        // The condition display's parts (cGUIInstAnimation*, setupPlayerStatus).
        /// +0x408, the controlled character's (sPlayer::getMain) poison / costume state
        mt::cGUIInstAnimation* mpMainStatus;
        /// +0x40C, the partner's (sPlayer::getSub) poison / costume state
        mt::cGUIInstAnimation* mpSubStatus;
        /// +0x410, the controlled character's ECG (its sequence: the condition)
        mt::cGUIInstAnimation* mpMainCondition;
        mt::cGUIInstAnimation* mpSubCondition;  ///< +0x414, the partner's ECG
        uint8_t _418[0x420 - 0x418];
        mt::cGUIInstAnimation* mpDivideArrows[4]; ///< +0x420, the divide buttons (mouse areas: mpDivideArrowHits)
        uint8_t _430[0x434 - 0x430];
        /// +0x434, the partner's window (shown with a partner, hidden on the item screen)
        mt::cGUIInstAnimation* mpSubWindow;
        uint8_t _438[0x43C - 0x438];
        mt::cGUIInstAnimation* mpPartnerTabs[2]; ///< +0x43C, the tabs that show or hide the partner's window
        uint8_t _444[0x45C - 0x444];
        BagWindow mMainBag;  ///< +0x45C, the controlled character's bag
        BagWindow mSubBag;   ///< +0x4F4, the partner's bag
        mt::cGUIInstAnimation* mpPersonal;    ///< +0x58C, the personal item's slot
        mt::cGUIInstAnimation* mpItemWindow;  ///< +0x590, the item window
        mt::cGUIInstAnimation* mpItemRowsA;   ///< +0x594, the item window's rows (mpItemRowHitsA)
        uint8_t _598[0x5B4 - 0x598];
        mt::cGUIInstAnimation* mpItemRowsB;   ///< +0x5B4, the item window's other rows (mpItemRowHitsB)
        uint8_t _5B8[0x5BC - 0x5B8];
        mt::cGUIInstAnimation* mpItemCursor;  ///< +0x5BC, the item window's cursor
        uint8_t _5C0[0x5D8 - 0x5C0];
        mt::cGUIObject* mpPersonalIcon;       ///< +0x5D8, the personal item's icon (a texture object of mpPersonal)
        uint8_t _5DC[0x5E4 - 0x5DC];
        cGUIObjMessageGame* mpDivideTexts[7]; ///< +0x5E4, the divide's help texts
        uint8_t _600[0x618 - 0x600];
        mt::cGUIObject* mpCommandHits[kCommands]; ///< +0x618, the commands' mouse areas
        mt::cGUIObject* mpPersonalHit;        ///< +0x62C, the personal item's mouse area
        mt::cGUIObject* mpItemWindowHit;      ///< +0x630, mpItemWindow's: a click closes it
        uint8_t _634[0x638 - 0x634];
        mt::cGUIObject* mpPartnerTabHits[2];  ///< +0x638, the mouse areas of mpPartnerTabs
        uint8_t _640[0x654 - 0x640];
        mt::cGUIObject* mpItemRowHitsA[5];    ///< +0x654, on mpItemRowsA, by row
        mt::cGUIObject* mpItemRowHitsB[5];    ///< +0x668, on mpItemRowsB, by row
        uint8_t _67C[0x6C4 - 0x67C];
        mt::cGUIObject* mpDivideArrowHits[4]; ///< +0x6C4, the divide's buttons' mouse areas (mpDivideArrows)
        uint8_t _6D4[0x6FC - 0x6D4];
        mt::cGUIVarInt* mpVarSwitch;          ///< +0x6FC, the GUI's switch (changeFlow): 1, 4, 6, 7 ask for a flow

        /// The texture ids of mMainBag's and mSubBag's slot icons (the Switch build's msaMainSmallItemTexId and
        /// msaSubSmallItemTexId).
        /// @address 0xCE21CC
        static inline const uint32_t (&saMainSmallItemTexId)[6] = interop::ref<const uint32_t[6]>(0xCE21CC);
        /// @address 0xCE21F8
        static inline const uint32_t (&saSubSmallItemTexId)[6] = interop::ref<const uint32_t[6]>(0xCE21F8);

        /// The divide's step by sItem::ItemtoDivSrc row (12): how much one press moves.
        /// @address 0xCE266C
        static inline const int32_t (&saDivideTable)[12] = interop::ref<const int32_t[12]>(0xCE266C);

        /// The commands' descriptions (message group 7), by mCommandCursor.
        /// @address 0xCE26CC
        static inline const uint32_t (&saCommandMessage)[kCommands] = interop::ref<const uint32_t[kCommands]>(0xCE26CC);

        /// The item window's rows' descriptions (message group 7), by kProp*.
        /// @address 0xCE26E0
        static inline const uint32_t (&saItemPropMessage)[7] = interop::ref<const uint32_t[7]>(0xCE26E0);

    private:
        // moveSubMenuMain's parts (uGUISubMenu.cpp). Where a state ends: the visibility update (the original's
        // 0x5E510E), or straight to the description line (0x5E5571).

        /// Where a state hands over to: updateVisibility, or straight to updateDescription.
        enum class Next
        {
            /// Goes to updateVisibility (0x5E510E), which sets the cursors and the commands' highlight.
            Visibility,
            /// Goes straight to updateDescription (0x5E5571), skipping the visibility update.
            Description,
        };

        /// The input of one frame, read once by moveSubMenuMain and passed to the states that use it.
        struct Input
        {
            uint32_t repeat;     ///< getPadRepeat, with the wheel
            uint32_t trigger;    ///< getPadTrigger, with the keys
            bool close;          ///< the original's [esp+0x15]: leave the screen (exitMenu)
            mt::MtVector3* mouse; ///< getMousePos's, after a click (a local of moveSubMenuMain: 16-byte aligned)
        };

        /// State 0 (kStateOpen): the opening. Plays the open and close sounds and asks for flow 4 (the partner menu).
        Next moveOpen();
        /// State 1 (kStateOpening): waits for the screen's fade (sFade's mFadeDone).
        Next moveOpening();
        /// State 2 (kStateBag): the cursor in the controlled character's bag, or on the personal item.
        Next moveBag(Input& in);
        /// State 3 (kStateCommands): the commands above the bag (mCommandCursor).
        Next moveCommands(Input& in);
        /// State 4 (kStatePlayerChange): changes the controlled character.
        Next movePlayerChange();
        /// State 5 (kStateItemOpen): waits for the item window's two row lists (mpItemRowsA and B) to finish.
        Next moveItemOpen();
        /// State 6 (kStateItem): the item window (mItemPropCursor on mItemPropCommands).
        Next moveItem(Input& in);
        /// State 7 (kStatePartnerBag): the cursor in the partner's bag (mPartnerCursor); confirm exchanges.
        Next movePartnerBag(Input& in);
        /// State 8 (kStateDivide): divides an amount between the cursor's slot and the partner's (mDivideAmount).
        Next moveDivide(Input& in);
        /// State 9 (kStateDropAsk): the "Drop it?" question.
        Next moveDropAsk();
        /// State 10 (kStateDrop): once the item's model is loaded, drops it at mDropArea.
        Next moveDrop();
        /// State 11 (kStateCombine): picks the item to combine with (mCombineCursor, or the personal item).
        Next moveCombine(Input& in);

        /// Confirm on the bag's slot (0x5E259E): in an event's item selection the item goes to the event, otherwise the
        /// item window opens.
        Next bagConfirm();
        /// Opens the item window for the cursor's item (0x5E2842).
        Next bagStartItem();
        /// Runs the command at mCommandCursor (0x5E2DE5).
        Next runCommand();
        /// Shows or hides the partner's window (0x5E2D7E): not in an event's item selection, and not alone.
        Next switchPartnerWindow();
        /// Leaves the screen (0x5E35BE). Rebecca, with story flag 0x179, changes to Billy first.
        Next exitMenu();
        /// Asks for a character change (0x5E360E).
        Next askPlayerChange();
        /// Runs the item window's row at mItemPropCursor (0x5E3168).
        Next runItemCommand(Input& in);
        /// The item window's Use row (0x5E3185): the item's effect, or the refusal, through the room's scripts.
        Next itemUse(Input& in);
        /// The item window's Equip row (0x5E36A1).
        Next itemEquip();
        /// The item window's Drop row (0x5E3899).
        Next itemDrop();
        /// The item window's Exchange row (0x5E3A48): the partner's bag (kStatePartnerBag), or why not.
        Next itemExchange();
        /// Exchanges the cursor's item (mCursor) with the partner's (mPartnerCursor), or starts a divide (0x5E3FC0).
        Next exchange();
        /// Stores the divided amounts in both slots (0x5E45D3). Next::Description when there is no partner's bag.
        Next divideConfirm();
        /// Moves a step of the amount (0x5E46FE): left from the cursor's slot into the partner's, right the other way.
        Next divideAdjust(Input& in);
        /// Combines the item window's item with the combine target (0x5E4FCB).
        Next combine();
        /// Sets the cursors and the commands' highlight for the state (0x5E510E).
        void updateVisibility();
        /// Sets the description line: the item under the cursor, the command, or the item window's row (0x5E5571).
        void updateDescription();

        // The slot helpers: every slot index of a bag window goes through these (the original has 6 slots in 3 rows
        // of 2; spSlotCells gives more).
        /// How many slots bag has: 6, or spSlotCells's count.
        static int slotCount(chara::cBaggage* bag);
        /// The slot index at position (position == index for the game's 6).
        static int slotAt(int position);
        /// The position of slot index slot.
        static int positionOf(int slot);
        /// The icon of slot slot in window: where the cursor goes for a single slot.
        mt::cGUIInstAnimation* slotIcon(BagWindow& window, int slot);
        /// The big icon of the row that slot slot is in (a two-slot item's).
        mt::cGUIInstAnimation* pairIcon(BagWindow& window, int slot);
        /// The amount instance and number object of slot slot in window.
        mt::cGUIInstAnimation* slotAmount(BagWindow& window, int slot);
        mt::cGUIObject* slotAmountNumber(BagWindow& window, int slot);
        /// Shows item id's icon on slot slot's icon in window (a divide shows the item in its empty slot).
        void setSlotIconItem(BagWindow& window, int slot, int id);
        /// The slot under the mouse in window (bag's), or -1 for none (the original's hit loops at 0x5E23CB and the
        /// like).
        int hitBagSlot(BagWindow& window, chara::cBaggage* bag, const mt::MtVector3& mouse);
        /// How many slots the item in bag's slot takes: 2 for a two-slot item, else 1.
        static int slotBlock(chara::cBaggage* bag, int slot);
        /// spItemBox while the box is open (the partner's bag is its view), else nullptr.
        static ItemBox* openItemBox();
    };
    static_assert(sizeof(uGUISubMenu::BagWindow) == 0x98);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpPairIcons) == 0x00);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpIcons) == 0x0C);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpCounts) == 0x24);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpEquipped) == 0x3C);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpCursor) == 0x4C);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpCursor2) == 0x50);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpCountObjects) == 0x54);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpEquippedObjects) == 0x6C);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpPairHits) == 0x74);
    static_assert(offsetof(uGUISubMenu::BagWindow, mpIconHits) == 0x80);
    static_assert(offsetof(uGUISubMenu, mpGUI) == 0xF0);
    static_assert(offsetof(uGUISubMenu, mpCostume) == 0x284);
    static_assert(offsetof(uGUISubMenu, mCommand0Enabled) == 0x289);
    static_assert(offsetof(uGUISubMenu, mPartnerMode) == 0x28B);
    static_assert(offsetof(uGUISubMenu, mCanEquip) == 0x28C);
    static_assert(offsetof(uGUISubMenu, mCanDrop) == 0x28D);
    static_assert(offsetof(uGUISubMenu, mCanUseItem68) == 0x28E);
    static_assert(offsetof(uGUISubMenu, mSubFlow) == 0x290);
    static_assert(offsetof(uGUISubMenu, mState) == 0x294);
    static_assert(offsetof(uGUISubMenu, mCheckStep) == 0x298);
    static_assert(offsetof(uGUISubMenu, mFileStep) == 0x29C);
    static_assert(offsetof(uGUISubMenu, mCostumeStep) == 0x2A4);
    static_assert(offsetof(uGUISubMenu, mPickupStep) == 0x2A8);
    static_assert(offsetof(uGUISubMenu, mResult) == 0x2AC);
    static_assert(offsetof(uGUISubMenu, mCommandCursor) == 0x2B0);
    static_assert(offsetof(uGUISubMenu, mCursor) == 0x2B4);
    static_assert(offsetof(uGUISubMenu, mCombineCursor) == 0x2B8);
    static_assert(offsetof(uGUISubMenu, mPartnerCursor) == 0x2BC);
    static_assert(offsetof(uGUISubMenu, mCursorOnSecondHalf) == 0x2C4);
    static_assert(offsetof(uGUISubMenu, mCombineOnSecondHalf) == 0x2C5);
    static_assert(offsetof(uGUISubMenu, mPartnerOnSecondHalf) == 0x2C6);
    static_assert(offsetof(uGUISubMenu, mCursorOnPersonal) == 0x2C8);
    static_assert(offsetof(uGUISubMenu, mCombineOnPersonal) == 0x2C9);
    static_assert(offsetof(uGUISubMenu, mPartnerShown) == 0x2CA);
    static_assert(offsetof(uGUISubMenu, mChangeOnExit) == 0x2CC);
    static_assert(offsetof(uGUISubMenu, mChangeRequest) == 0x2CE);
    static_assert(offsetof(uGUISubMenu, mDivideAmount) == 0x324);
    static_assert(offsetof(uGUISubMenu, mItemPropMode) == 0x32C);
    static_assert(offsetof(uGUISubMenu, mItemPropCommands) == 0x330);
    static_assert(offsetof(uGUISubMenu, mItemPropCount) == 0x344);
    static_assert(offsetof(uGUISubMenu, mItemPropCursor) == 0x348);
    static_assert(offsetof(uGUISubMenu, mItemPropBaseY) == 0x34C);
    static_assert(offsetof(uGUISubMenu, mPickupDone) == 0x388);
    static_assert(offsetof(uGUISubMenu, mEventItemDone) == 0x389);
    static_assert(offsetof(uGUISubMenu, mpPickupItem) == 0x38C);
    static_assert(offsetof(uGUISubMenu, mPickupItemId) == 0x390);
    static_assert(offsetof(uGUISubMenu, mPickupItemAmount) == 0x394);
    static_assert(offsetof(uGUISubMenu, mDropArea) == 0x398);
    static_assert(offsetof(uGUISubMenu, mpCommands) == 0x3F4);
    static_assert(offsetof(uGUISubMenu, mpMainStatus) == 0x408);
    static_assert(offsetof(uGUISubMenu, mpSubStatus) == 0x40C);
    static_assert(offsetof(uGUISubMenu, mpMainCondition) == 0x410);
    static_assert(offsetof(uGUISubMenu, mpSubCondition) == 0x414);
    static_assert(offsetof(uGUISubMenu, mpDivideArrows) == 0x420);
    static_assert(offsetof(uGUISubMenu, mpSubWindow) == 0x434);
    static_assert(offsetof(uGUISubMenu, mpPartnerTabs) == 0x43C);
    static_assert(offsetof(uGUISubMenu, mMainBag) == 0x45C);
    static_assert(offsetof(uGUISubMenu, mSubBag) == 0x4F4);
    static_assert(offsetof(uGUISubMenu, mpPersonal) == 0x58C);
    static_assert(offsetof(uGUISubMenu, mpItemWindow) == 0x590);
    static_assert(offsetof(uGUISubMenu, mpItemRowsA) == 0x594);
    static_assert(offsetof(uGUISubMenu, mpItemRowsB) == 0x5B4);
    static_assert(offsetof(uGUISubMenu, mpItemCursor) == 0x5BC);
    static_assert(offsetof(uGUISubMenu, mpPersonalIcon) == 0x5D8);
    static_assert(offsetof(uGUISubMenu, mpDivideTexts) == 0x5E4);
    static_assert(offsetof(uGUISubMenu, mpCommandHits) == 0x618);
    static_assert(offsetof(uGUISubMenu, mpPersonalHit) == 0x62C);
    static_assert(offsetof(uGUISubMenu, mpItemWindowHit) == 0x630);
    static_assert(offsetof(uGUISubMenu, mpPartnerTabHits) == 0x638);
    static_assert(offsetof(uGUISubMenu, mpItemRowHitsA) == 0x654);
    static_assert(offsetof(uGUISubMenu, mpItemRowHitsB) == 0x668);
    static_assert(offsetof(uGUISubMenu, mpDivideArrowHits) == 0x6C4);
    static_assert(offsetof(uGUISubMenu, mpVarSwitch) == 0x6FC);
}
