// prog\game\gui\sub\uGUISubMenu.cpp

#include "game/gui/sub/uGUISubMenu.h"

#include "game/achievement/sAchievementUnlocker.h"
#include "game/chara/player/sPlayer.h"
#include "game/chara/player/uPlayerBase.h"
#include "game/chara/sGameChara.h"
#include "game/flag/sFlagManager.h"
#include "game/game_info/sGameInfo.h"
#include "game/gui/cGUIObjMessageGame.h"
#include "game/gui/costume/uGUICostume.h"
#include "game/gui/fade/sFade.h"
#include "game/gui/sGameGUI.h"
#include "game/gui/sub/sSubMenu.h"
#include "game/item/ItemData.h"
#include "game/item/cBaggage.h"
#include "game/item/sItem.h"
#include "game/item/sItemPut.h"
#include "game/pad/sGamePad.h"
#include "game/scene/sSceneInfo.h"
#include "game/script/sEventScript.h"
#include "game/unit/sGameUnit.h"
#include "mt/MtMatrix.h"
#include "mt/cResource.h"
#include "mt/sKeyboard.h"

namespace game::gui
{
    void uGUISubMenu::_setupItemBag_setItemNum(mt::cGUIObject* number, int id, int amount) { interop::call<0x5DC090, &uGUISubMenu::_setupItemBag_setItemNum>(this, number, id, amount); }
    void uGUISubMenu::changeFlow(int flow) { interop::call<0x5DC170, &uGUISubMenu::changeFlow>(this, flow); }
    bool uGUISubMenu::checkPlayerChange(bool flag) { return interop::call<0x5DC1B0, &uGUISubMenu::checkPlayerChange>(this, flag); }
    void uGUISubMenu::endItemProperty() { interop::call<0x5DC270, &uGUISubMenu::endItemProperty>(this); }
    uint8_t uGUISubMenu::executeCombine(int id, int amount) { return interop::call<0x5DC3B0, &uGUISubMenu::executeCombine>(this, id, amount); }
    uint32_t uGUISubMenu::getDirectExitButton() { return interop::call<0x5DC850, &uGUISubMenu::getDirectExitButton>(this); }
    chara::uPlayerBase* uGUISubMenu::getMainPlayer() { return interop::call<0x5DC970, &uGUISubMenu::getMainPlayer>(this); }
    chara::uPlayerBase* uGUISubMenu::getSubPlayer() { return interop::call<0x5DC9C0, &uGUISubMenu::getSubPlayer>(this); }
    bool uGUISubMenu::isDivideItem(int id, int other) { return interop::call<0x5DCA30, &uGUISubMenu::isDivideItem>(id, other); }
    bool uGUISubMenu::isOmakeItem(int id) { return interop::call<0x5DCA60, &uGUISubMenu::isOmakeItem>(this, id); }
    void uGUISubMenu::playerChange(bool flag) { interop::call<0x5E6000, &uGUISubMenu::playerChange>(this, flag); }
    void uGUISubMenu::preLoadItemModel(int chara, int id) { interop::call<0x5E6230, &uGUISubMenu::preLoadItemModel>(this, chara, id); }
    void uGUISubMenu::setDescriptionMessage(int type, uint32_t id) { interop::call<0x5E6630, &uGUISubMenu::setDescriptionMessage>(this, type, id); }
    void uGUISubMenu::setPadWaitMessage(int type, uint32_t id) { interop::call<0x5E66A0, &uGUISubMenu::setPadWaitMessage>(this, type, id); }
    void uGUISubMenu::setupItemBag() { interop::call<0x5E7240, &uGUISubMenu::setupItemBag>(this); }
    void uGUISubMenu::setupPlayerStatus() { interop::call<0x5E7C30, &uGUISubMenu::setupPlayerStatus>(this); }
    void uGUISubMenu::startItemProperty(int mode, bool flag) { interop::call<0x5E8160, &uGUISubMenu::startItemProperty>(this, mode, flag); }

    // ---------------------------------------------------------------------------------------------------------------
    // moveSubMenuMain (0x5E1D10) and the states it runs, ported from the original state by state. The comment on each
    // state gives the original's address where the state starts. `// SLOT:` marks every place that knows the bag has
    // 6 slots in 3 rows of 2, and every index of a window's instance arrays by a cursor.
    //
    // The item box (enhanced/itembox.cpp) patches the original inside this function when the port doesn't run. Where the
    // port runs, it doesn't write them: each patch is a method of spItemBox (uGUISubMenu::ItemBox), called here at the
    // same place and marked `// itembox.cpp 0x...: what it does`. itemboxscreen.cpp reads mState and mPartnerCursor.
    //
    // The original reads its singletons through tsl::optional (0x402F00 sItem, 0x4F9DE0 sSubMenu, ... then
    // optional::value 0x404FE0, which asserts that they exist); here they are read straight. Its asserts in this
    // file (0x401F50 stops the game) are comments: the port carries on with the code after them.
    // ---------------------------------------------------------------------------------------------------------------

    namespace
    {
        // SLOT: the bag's slots, 2 per row (the cursor moves by 2 for a row, a two-slot item takes a row's 2 slots).
        constexpr int kSlots = chara::cBaggage::kSlots;
        // SLOT: what the original uses for "the personal item" when it compares the combine's two slots.
        constexpr int kPersonalSlot = 6;

        // Menu sounds (uGameGUI::SC_FXReq).
        constexpr uint32_t kSoundDecide = 0x800;
        constexpr uint32_t kSoundCancel = 0x801;
        constexpr uint32_t kSoundCursor = 0x802;
        constexpr uint32_t kSoundRefuse = 0x805;
        constexpr uint32_t kSoundFlow = 0x80A; // the opening, and the var switch asking for flow 6 or 7
        constexpr uint32_t kSoundPartnerWindow = 0x80B;
        constexpr uint32_t kSoundClose = 0x80C;
        constexpr uint32_t kSoundItemWindow = 0x80E;

        // Message groups (setPadWaitMessage, setDescriptionMessage, Mes_Start2).
        constexpr int kMessageItem = 2;   // the item names
        constexpr int kMessageStatus = 7; // message_status_msg

        // Pad bits (uGameGUI::getPadRepeat / getPadTrigger).
        constexpr uint32_t kPadUp = 0x10010;
        constexpr uint32_t kPadDown = 0x40040;
        constexpr uint32_t kPadLeft = 0x80080;
        constexpr uint32_t kPadRight = 0x20020;
        constexpr uint32_t kPadPartnerWindow = 0x100;
        constexpr uint32_t kPadDivideAllLeft = 0x400;  // the divide: all of it, as left does a step
        constexpr uint32_t kPadDivideAllRight = 0x800; // all of it, as right does a step
        constexpr uint32_t kPadPlayerChange = 0x1000;
        // The mouse wheel sets the same bits as up and down (the wheel's bit is in kPadUp and kPadDown).
        constexpr uint32_t kPadWheelUp = 0x10;
        constexpr uint32_t kPadWheelDown = 0x40;

        // Keys (sKeyboard, virtual-key codes) the inventory reads itself.
        constexpr uint32_t kKeyConfirm = 0x20;      // Space
        constexpr uint32_t kKeyCancel = 0x10;       // Shift
        constexpr uint32_t kKeyPartnerWindow = 'Q'; // and the divide's all-left
        constexpr uint32_t kKeyPlayerChange = 'V';
        constexpr uint32_t kKeyDirectExit = 'C';
        constexpr uint32_t kKeyDivideAllRight = 'E';

        // The item window's closing sequence (mpItemWindow).
        constexpr uint32_t kSequenceItemWindowClose = 1000000;

        /// The item manager (sItem): the bags and the item data.
        chara::sItem* items()
        {
            return chara::sItem::m_instance;
        }

        /// The sub-menu singleton (sSubMenu): the screen's menu type (mMenuType) and the cancel flag (mCancel).
        sSubMenu* subMenu()
        {
            return sSubMenu::m_instance;
        }

        /// The GUI singleton (sGameGUI): the messages and the item names.
        sGameGUI* gui()
        {
            return sGameGUI::mpInstance;
        }

        /// The game pad (sGamePad): the masks of the confirm and cancel buttons.
        pad::sGamePad* gamePad()
        {
            return pad::sGamePad::mpInstance;
        }

        /// Whether the confirm button is in trigger (this frame's buttons).
        bool confirmPressed(uint32_t trigger)
        {
            return (gamePad()->mConfirmMask & trigger) != 0;
        }

        /// Whether the cancel is pressed: the pad's cancel button in trigger, or sSubMenu's mCancel set to 1.
        bool cancelPressed(uint32_t trigger)
        {
            return subMenu()->mCancel == 1 || (gamePad()->mCancelMask & trigger) != 0;
        }

        /// The room the current scene is in, as the room scripts take it (sEventScript::checkItem*).
        uint32_t eventRoom()
        {
            return scene::sSceneInfo::m_instance->getCurrentScene()->mEventRoom;
        }
    }

    /// How many slots bag has: the game's 6, or spSlotCells's count (its 8-slot bags).
    int uGUISubMenu::slotCount(chara::cBaggage* bag)
    {
        return spSlotCells != nullptr && bag != nullptr ? spSlotCells->count(bag) : kSlots;
    }

    /// The slot index at position: the same number for the game's 6, spSlotCells's index past them.
    int uGUISubMenu::slotAt(int position)
    {
        return spSlotCells != nullptr && position >= kSlots ? spSlotCells->index(position) : position;
    }

    /// The position of slot index slot (the inverse of slotAt).
    int uGUISubMenu::positionOf(int slot)
    {
        if (spSlotCells == nullptr || slot < kSlots)
            return slot;
        for (int position = kSlots; position < 2 * kSlots; position++)
            if (spSlotCells->index(position) == slot)
                return position;
        return slot;
    }

    /// The icon of a bag window's slot. The cursor is placed on it.
    mt::cGUIInstAnimation* uGUISubMenu::slotIcon(BagWindow& window, int slot)
    {
        const int position = positionOf(slot);
        mt::cGUIInstAnimation* icon =
            position < BagWindow::kSlots ? nullptr : spSlotCells->icon(&window == &mMainBag, position);
        // Without the extension's cell (not made yet), the third row's stands in.
        return icon != nullptr ? icon : window.mpIcons[position < BagWindow::kSlots ? position : 4 + (position & 1)];
    }

    /// The big icon of the row (pair of slots) that slot is in. A two-slot item shows on it.
    mt::cGUIInstAnimation* uGUISubMenu::pairIcon(BagWindow& window, int slot)
    {
        const int row = positionOf(slot) / 2;
        mt::cGUIInstAnimation* icon =
            row < BagWindow::kPairs ? nullptr : spSlotCells->pairIcon(&window == &mMainBag, row);
        return icon != nullptr ? icon : window.mpPairIcons[row < BagWindow::kPairs ? row : BagWindow::kPairs - 1];
    }

    /// The amount (its instance) of a bag window's slot.
    mt::cGUIInstAnimation* uGUISubMenu::slotAmount(BagWindow& window, int slot)
    {
        const int position = positionOf(slot);
        mt::cGUIInstAnimation* amount =
            position < BagWindow::kSlots ? nullptr : spSlotCells->amount(&window == &mMainBag, position);
        return amount != nullptr ? amount
                                 : window.mpCounts[position < BagWindow::kSlots ? position : 4 + (position & 1)];
    }

    /// The number object of a bag window's slot's amount.
    mt::cGUIObject* uGUISubMenu::slotAmountNumber(BagWindow& window, int slot)
    {
        const int position = positionOf(slot);
        mt::cGUIObject* number =
            position < BagWindow::kSlots ? nullptr : spSlotCells->amountNumber(&window == &mMainBag, position);
        return number != nullptr ? number
                                 : window.mpCountObjects[position < BagWindow::kSlots ? position : 4 + (position & 1)];
    }

    /// Shows item id's icon on a bag window's slot: the window's texture id for the slot (the tables 0xCE21CC for
    /// mMainBag, 0xCE21F8 for mSubBag; the Switch build's msaMainSmallItemTexId, msaSubSmallItemTexId) gets the
    /// item's texture, as setupItemBagOnDivide (0x5E74B6) does.
    void uGUISubMenu::setSlotIconItem(BagWindow& window, int slot, int id)
    {
        const bool main = &window == &mMainBag;
        const int position = positionOf(slot);
        if (position >= BagWindow::kSlots)
        {
            spSlotCells->setIconItem(main, position, id);
            return;
        }
        mt::rTexture* texture = subMenu()->getItemTexture(id);
        texture->addRef();
        const uint32_t* ids = main ? saMainSmallItemTexId : saSubSmallItemTexId;
        mt::rTexture* old = mpGUI->replaceTexture(ids[position], texture);
        if (old != nullptr)
            old->release();
    }

    /// Redraws both bag windows during a divide (setupItemBagOnDivide, 0x5E7370, ported for slots past the window's
    /// six): the windows from the bags (setupItemBag), then the two slots with mDivideAmount moved from the partner's
    /// slot (mPartnerCursor) into the cursor's (mCursor). An empty one of the two shows the other's item. Both amounts
    /// get the item's colour.
    /// @address 0x5E7370
    void uGUISubMenu::setupItemBagOnDivide()
    {
        chara::cBaggage* mainBag = items()->GetMainBag();
        chara::cBaggage* subBag = items()->GetSubBag();
        if (subBag == nullptr)
            return;
        setupItemBag();
        const chara::cBaggage::Slot& mainSlot = mainBag->slot(mCursor);
        const chara::cBaggage::Slot& subSlot = subBag->slot(mPartnerCursor);
        int id;
        if (mainSlot.mId == 0)
        {
            // 0x5E74B6: the cursor's slot is empty: it shows the partner's item.
            id = subSlot.mId;
            setSlotIconItem(mMainBag, mCursor, id);
            setInstActiveEx(slotIcon(mMainBag, mCursor), true);
            setInstActiveEx(slotAmount(mMainBag, mCursor), true);
        }
        else if (subSlot.mId == 0)
        {
            // 0x5E7519: the partner's slot is empty: it shows the cursor's item.
            id = mainSlot.mId;
            setSlotIconItem(mSubBag, mPartnerCursor, id);
            setInstActiveEx(slotIcon(mSubBag, mPartnerCursor), true);
            setInstActiveEx(slotAmount(mSubBag, mPartnerCursor), true);
        }
        else
            id = mainSlot.mId;
        uint32_t color = 0;
        getColor(&color, items()->GetPrintColor(id));
        mt::cGUIObject* mainNumber = slotAmountNumber(mMainBag, mCursor);
        mt::cGUIObject* subNumber = slotAmountNumber(mSubBag, mPartnerCursor);
        _setupItemBag_setItemNum(mainNumber, id, mainSlot.mAmount + mDivideAmount);
        _setupItemBag_setItemNum(subNumber, id, subSlot.mAmount - mDivideAmount);
        mainNumber->setColor(&color);
        subNumber->setColor(&color);
    }

    /// The slot of a bag window under the mouse, or -1 for none. The original's loops at 0x5E23CB and the like: first
    /// the rows' big icons (a hit on one is the row's first slot), then the slots whose own icon shows, or whose row's
    /// big icon doesn't. bag's slots past the window's six are tested in the extension's cells.
    int uGUISubMenu::hitBagSlot(BagWindow& window, chara::cBaggage* bag, const mt::MtVector3& mouse)
    {
        const bool main = &window == &mMainBag;
        const int count = slotCount(bag);
        for (int row = 0; row < count / 2; row++)
        {
            mt::cGUIInstAnimation* icon = pairIcon(window, slotAt(row * 2));
            mt::cGUIObject* hit = row < BagWindow::kPairs ? window.mpPairHits[row] : spSlotCells->pairHit(main, row);
            if (hit != nullptr && (icon->mFlags & 1) != 0 && isHitMouse(icon, hit, mouse, true))
                return slotAt(row * 2); // SLOT: the row's first slot
        }
        for (int position = 0; position < count; position++)
        {
            const int slot = slotAt(position);
            mt::cGUIInstAnimation* icon = slotIcon(window, slot);
            mt::cGUIObject* hit =
                position < BagWindow::kSlots ? window.mpIconHits[position] : spSlotCells->iconHit(main, position);
            if (hit != nullptr && ((icon->mFlags & 1) != 0 || (pairIcon(window, slot)->mFlags & 1) == 0) &&
                isHitMouse(icon, hit, mouse, false))
                return slot;
        }
        return -1;
    }

    /// How many slots the item in a bag slot takes: 2 for a two-slot item, else 1 (sItem::GetBlock).
    int uGUISubMenu::slotBlock(chara::cBaggage* bag, int slot)
    {
        return items()->GetBlock(bag->slot(slot).mId);
    }

    /// The item box while it is open, else nullptr: its methods only act then (see ItemBox).
    uGUISubMenu::ItemBox* uGUISubMenu::openItemBox()
    {
        return spItemBox != nullptr && spItemBox->open() ? spItemBox : nullptr;
    }

    /// The inventory screen's state machine (0x5E1D10), run once a frame.
    ///
    /// Waits for the flow animation to end. A flow the var switch asks for (1, 4, 6 or 7) is answered by changeFlow,
    /// which changes the switch, and the frame ends there. Otherwise the input of the frame is read, the state
    /// (mState) runs, and its result decides the redraw: Visibility updates the cursors and the commands
    /// (updateVisibility), Description skips that. The description line is always updated, and a result or sub-flow 4
    /// changes the flow at the end.
    void uGUISubMenu::moveSubMenuMain()
    {
        if (isEndFlowAnimation(false) == 0)
            return;
        // The var switch asks for a flow: changeFlow answers it and changes the switch, so the frame ends.
        const int32_t flow = mpVarSwitch->mValue;
        switch (flow)
        {
        case 1:
            changeFlow(0);
            break;
        case 4:
            changeFlow(3);
            break;
        case 6:
            changeFlow(3);
            SC_FXReq(kSoundFlow);
            break;
        case 7:
            changeFlow(0);
            SC_FXReq(kSoundFlow);
            break;
        default:
            break;
        }
        if (flow != mpVarSwitch->mValue)
            return;
        // The state machine runs only while the GUI plays a flow of type 2.
        mt::uGUI::Flow* playing = getPlayingFlow();
        if (playing == nullptr || playing->mType != 2)
            return;
        // Once the fade is done, both condition displays (the ECGs) get flag 2.
        if (sFade::m_instance->mpGUIFade->mFadeDone == 1)
        {
            mpMainCondition->mFlags |= 2;
            mpSubCondition->mFlags |= 2;
        }

        // The frame's input: the pad's repeat and trigger bits, the keys and the wheel.
        mt::MtVector3 mouse{};
        Input in{};
        in.close = false;
        in.mouse = &mouse;
        getPadOn();
        in.repeat = getPadRepeat();
        in.trigger = getPadTrigger();
        const mt::sKeyboard* keyboard = mt::sKeyboard::mpInstance;
        if (keyboard->pressed(kKeyConfirm))
            in.trigger |= gamePad()->mConfirmMask;
        else if (keyboard->pressed(kKeyCancel))
            in.trigger |= gamePad()->mCancelMask;
        else if (keyboard->pressed(kKeyPartnerWindow))
            in.trigger |= kPadPartnerWindow;
        else if (keyboard->pressed(kKeyPlayerChange))
            in.trigger |= kPadPlayerChange;
        else if (keyboard->pressed(kKeyDirectExit))
            in.trigger |= getDirectExitButton();
        if (isMouseWheelUp())
        {
            in.repeat |= kPadWheelUp;
            in.trigger |= kPadWheelUp;
        }
        else if (isMouseWheelDown())
        {
            in.repeat |= kPadWheelDown;
            in.trigger |= kPadWheelDown;
        }

        // itemboxscreen.cpp reads mState (this switch, 0x5E1E8E; only reads): kStatePartnerBag is the cursor in the box
        // window.
        Next next = Next::Visibility;
        switch (mState)
        {
        case kStateOpen:
            next = moveOpen();
            break;
        case kStateOpening:
            next = moveOpening();
            break;
        case kStateBag:
            next = moveBag(in);
            break;
        case kStateCommands:
            next = moveCommands(in);
            break;
        case kStatePlayerChange:
            next = movePlayerChange();
            break;
        case kStateItemOpen:
            next = moveItemOpen();
            break;
        case kStateItem:
            next = moveItem(in);
            break;
        case kStatePartnerBag:
            next = movePartnerBag(in);
            break;
        case kStateDivide:
            next = moveDivide(in);
            break;
        case kStateDropAsk:
            next = moveDropAsk();
            break;
        case kStateDrop:
            next = moveDrop();
            break;
        case kStateCombine:
            next = moveCombine(in);
            break;
        default:
            break;
        }

        if (next == Next::Visibility)
            updateVisibility();
        updateDescription();
        // 0x5E573D: a result, or sub-flow 4 (the partner menu), changes the flow: 2 with the partner's window out,
        // else 5.
        if (mResult != 0 || mSubFlow == 4)
            changeFlow(mPartnerShown == 1 ? 2 : 5);
    }

    /// State 0 (0x5E1EA4): the opening. Plays the opening sounds and sets the flow to 4 (1 with the item box open: the
    /// partner's window, which is the box). Next: Opening.
    /// @address 0x5E1EA4
    uGUISubMenu::Next uGUISubMenu::moveOpen()
    {
        SC_FXReq(kSoundFlow);
        SC_FXReq(kSoundClose);
        int flow = 4;
        // itembox.cpp 0x5E1EBF: with the item box open, the partner's window is out, and flow 1 instead of 4.
        if (ItemBox* box = openItemBox())
        {
            box->opening(this);
            flow = 1;
        }
        changeFlow(flow);
        mState++;
        return Next::Visibility;
    }

    /// State 1 (0x5E1ECF): the screen fades in and input is ignored. Next: Bag, once the fade is done.
    /// @address 0x5E1ECF
    uGUISubMenu::Next uGUISubMenu::moveOpening()
    {
        if (sFade::m_instance->mpGUIFade->mFadeDone == 1)
        {
            // itembox.cpp 0x5E1EF6: the box can be used alone (mPartnerMode), and its list shows.
            if (ItemBox* box = openItemBox())
                box->started(this);
            mState++;
        }
        return Next::Visibility;
    }

    /// State 2 (0x5E1F01): the cursor in the controlled character's bag: on a slot (mCursor) or on the personal item
    /// (mCursorOnPersonal). Up from the top row goes to the commands, and cancel does too (on Exit). Confirm runs
    /// bagConfirm.
    /// Left from a row's first slot goes to the personal item, right from the personal item to slot 0. The character
    /// change, the direct exit and the partner window are handled here as well, and so are the mouse clicks. In an
    /// event's item selection (mMenuType 3) the commands are only Exit, and the buttons that leave or switch are off.
    /// Next: Bag, or the state a command, a click or the item window moves to.
    /// @address 0x5E1F01
    uGUISubMenu::Next uGUISubMenu::moveBag(Input& in)
    {
        if (gui()->Mes_isPadWait())
            return Next::Visibility;
        if (cancelPressed(in.trigger))
        {
            mState = kStateCommands;
            mCommandCursor = kCommandExit;
            SC_FXReq(kSoundCancel);
            return Next::Visibility;
        }
        if (confirmPressed(in.trigger))
            return bagConfirm();
        if (mChangeRequest == 1)
        {
            mChangeRequest = 0;
            return askPlayerChange();
        }
        if ((in.trigger & kPadPlayerChange) != 0)
        {
            if (subMenu()->mMenuType == 3)
                return Next::Visibility;
            return askPlayerChange();
        }
        if ((in.trigger & getDirectExitButton()) != 0)
        {
            if (subMenu()->mMenuType == 3)
                return Next::Visibility;
            SC_FXReq(kSoundCancel);
            return exitMenu();
        }
        if ((in.trigger & kPadPartnerWindow) != 0)
            return switchPartnerWindow();

        chara::cBaggage* bag = nullptr;
        if ((in.repeat & kPadUp) != 0)
        {
            if (mCursorOnPersonal != 1)
            {
                // inventory.cpp patches 0x5E1FF8: the up move (cursor - 2; from the top row into the commands).
                const int up = positionOf(mCursor) - 2; // SLOT: a row up
                if (up >= 0)
                {
                    const int cursor = slotAt(up);
                    mCursor = cursor;
                    // SLOT: onto a row's second slot: a two-slot item there takes the row's first.
                    if (cursor % 2 != 0)
                    {
                        bag = items()->GetMainBag();
                        if (slotBlock(bag, cursor - 1) == 2)
                        {
                            mCursor--;
                            mCursorOnSecondHalf = 1;
                        }
                    }
                    SC_FXReq(kSoundCursor);
                    return Next::Visibility;
                }
            }
            // 0x5E207D: into the commands (Exit only in an event's item selection).
            if (subMenu()->mMenuType == 3)
                mCommandCursor = kCommandExit;
            SC_FXReq(kSoundCursor);
            mState = kStateCommands;
            return Next::Visibility;
        }
        if ((in.repeat & kPadDown) != 0)
        {
            if (mCursorOnPersonal == 1)
                return Next::Visibility;
            bag = items()->GetMainBag();
            const int down = positionOf(mCursor) + 2; // SLOT: a row down
            // inventory.cpp patches 0x5E20E2: the down move's bound (6).
            if (down >= slotCount(bag)) // SLOT: past the last row, the cursor stays
                return Next::Visibility;
            const int cursor = slotAt(down);
            mCursor = cursor;
            if (mCursorOnSecondHalf == 1)
            {
                // SLOT: back to the row's second slot when the item below isn't a two-slot one.
                if (slotBlock(bag, cursor) == 1)
                {
                    mCursor++;
                    mCursorOnSecondHalf = 0;
                }
            }
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadLeft) != 0)
        {
            if (subMenu()->mMenuType == 3)
            {
                // SLOT: an event's item selection runs through the slots in a line, wrapping at 0.
                bag = items()->GetMainBag();
                int position = positionOf(mCursor) - 1;
                if (position < 0)
                    position = slotCount(bag) - 1;
                mCursor = slotAt(position);
                if (position != 0 && slotBlock(bag, slotAt(position - 1)) == 2)
                    mCursor = slotAt(position - 1);
                mCursorOnSecondHalf = 0;
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            if (mCursorOnPersonal == 0)
            {
                // SLOT: from a row's first slot to the personal item, else to the row's first slot.
                if (mCursor % 2 == 0)
                    mCursorOnPersonal = 1;
                else
                    mCursor = mCursor - 1;
                SC_FXReq(kSoundCursor);
            }
            mCursorOnSecondHalf = 0;
            return Next::Visibility;
        }
        if ((in.repeat & kPadRight) != 0)
        {
            if (mCursorOnPersonal == 1)
            {
                mCursorOnPersonal = 0;
                mCursorOnSecondHalf = 0;
                mCursor = 0; // SLOT: from the personal item to slot 0
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            bag = items()->GetMainBag();
            if (slotBlock(bag, mCursor) == 2)
            {
                // SLOT: over a two-slot item, wrapping at the end.
                const int next = positionOf(mCursor) + 2;
                mCursor = next >= slotCount(bag) ? 0 : slotAt(next);
                mCursorOnSecondHalf = 0;
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            // SLOT: the next slot, wrapping at the end.
            const int next = positionOf(mCursor) + 1;
            if (next >= slotCount(bag))
            {
                mCursorOnSecondHalf = 0;
                mCursor = 0;
            }
            else
                mCursor = slotAt(next);
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }

        // 0x5E2313: a click.
        if (!isMouseClick())
            return Next::Visibility;
        getMousePos(in.mouse);
        if (subMenu()->mMenuType == 3)
        {
            if (isHitMouse(mpCommands[kCommandExit], mpCommandHits[kCommandExit], *in.mouse, false))
            {
                SC_FXReq(kSoundCursor);
                mCommandCursor = kCommandExit;
                mState = kStateCommands;
                return Next::Visibility;
            }
        }
        else
        {
            for (int i = 0; i < kCommands; i++)
            {
                if (isHitMouse(mpCommands[i], mpCommandHits[i], *in.mouse, false) && (i != 0 || mCommand0Enabled != 0))
                {
                    SC_FXReq(kSoundCursor);
                    mCommandCursor = i;
                    mState = kStateCommands;
                    return Next::Visibility;
                }
            }
        }
        const int slot = hitBagSlot(mMainBag, items()->GetMainBag(), *in.mouse); // SLOT: the slot under the mouse
        if (slot >= 0)
        {
            if (mCursorOnPersonal == 0 && mCursor == slot)
                return bagConfirm();
            SC_FXReq(kSoundCursor);
            mCursor = slot;
            mCursorOnPersonal = 0;
            mCursorOnSecondHalf = 0;
            return Next::Visibility;
        }
        if (subMenu()->mMenuType != 3 && isHitMouse(mpPersonal, mpPersonalHit, *in.mouse, true))
        {
            if (mCursorOnPersonal == 1)
                return bagConfirm();
            mCursor -= mCursor % 2; // SLOT: the row's first slot stays the cursor's
            mCursorOnPersonal = 1;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if (isHitMouse(mpPartnerTabs[0], mpPartnerTabHits[0], *in.mouse, true) ||
            isHitMouse(mpPartnerTabs[1], mpPartnerTabHits[1], *in.mouse, true))
            return switchPartnerWindow();
        return Next::Visibility;
    }

    /// Confirm on the bag's cursor. In an event's item selection (mMenuType 3) the item goes to the event: an area's
    /// lay-down events (IsLayDownEvent) or the room's checkItem2 decide, and a refusal shows message 0x16 or 0xF. Off
    /// it, the item window opens (bagStartItem). Next: Visibility; when the event takes the item, the flow changes to 5
    /// with result 3.
    /// @address 0x5E259E
    uGUISubMenu::Next uGUISubMenu::bagConfirm()
    {
        if (subMenu()->mMenuType != 3)
            return bagStartItem();

        chara::cBaggage* bag = items()->GetMainBag();
        const int id = bag->slot(mCursor).mId;
        if (id == 0)
            return Next::Visibility;
        const int area = scene::sSceneInfo::xlateAreaNoRev(
            static_cast<uint32_t>(chara::sPlayer::m_instance->getMain()->getScene()->mBaseRoom));
        // Gives the cursor's item to the event: it is removed from the bag and kept in sSubMenu.
        auto give = [&] {
            mEventItemDone = 1;
            const int amount = items()->GetMainBag()->slot(mCursor).mAmount;
            sSubMenu* sub = subMenu();
            sub->mSelectedItem = id;
            sub->mSelectedAmount = amount;
            items()->GetMainBag()->DelItem(mCursor);
            SC_FXReq(kSoundDecide);
        };
        // The areas whose events take items laid down (IsLayDownEvent), and area 0x27 (the room's checkItem2).
        if (area == 8 || area == 0x11 || area == 0x6B || area == 0x70 || area == 0x98 || area == 0x9E)
        {
            if (items()->IsLayDownEvent(static_cast<uint32_t>(area), id))
                give();
            else
            {
                setPadWaitMessage(kMessageStatus, 0x16);
                SC_FXReq(kSoundRefuse);
            }
        }
        else if (area == 0x27)
        {
            const uint32_t room = eventRoom();
            if (script::sEventScript::m_instance->checkItem2(room, id) == 0)
            {
                setPadWaitMessage(kMessageStatus, 0xF);
                SC_FXReq(kSoundRefuse);
            }
            else
                give();
        }
        else
        {
            // uGUISubMenu.cpp line 0x11D5: assert(false), an area without event items (the game stops here).
        }
        if (mEventItemDone == 1)
        {
            setupItemBag();
            changeFlow(5);
            mResult = 3;
            mSubFlow = 6;
        }
        return Next::Visibility;
    }

    /// Opens the item window for the cursor's slot or the personal item (bagStartItem's mode, see startItemProperty).
    /// The personal item is mode 6, or 7 for the suitcase (6 in Wesker mode). An empty slot is mode 3 (and refused with
    /// a sound when there is no partner to exchange with, mPartnerMode != 0). A low item id is 1, or 5 with no partner
    /// to exchange with; an omake item is 2; any other is 0, or 4 with no partner. Next: ItemOpen.
    /// @address 0x5E2842
    uGUISubMenu::Next uGUISubMenu::bagStartItem()
    {
        int mode;
        if (mCursorOnPersonal == 1)
        {
            if (game_info::sGameInfo::m_instance->isWeskerMode() != 0)
                mode = 6;
            else
                mode = items()->isSuitCase(true) == 1 ? 7 : 6;
        }
        else
        {
            const int id = items()->GetMainBag()->slot(mCursor).mId;
            if (id == 0)
            {
                if (mPartnerMode != 0)
                {
                    SC_FXReq(kSoundRefuse);
                    return Next::Visibility;
                }
                mode = 3;
            }
            else if (static_cast<uint32_t>(id) <= 0x18)
                mode = (mPartnerMode != 0 ? 1 : 0) * 4 + 1;
            else if (isOmakeItem(id))
                mode = 2;
            else
                mode = mPartnerMode == 0 ? 0 : 4;
        }
        startItemProperty(mode, false);
        SC_FXReq(kSoundItemWindow);
        mState = kStateItemOpen;
        return Next::Visibility;
    }

    /// State 3 (0x5E296A): the cursor in the command row above the bag (mCommandCursor; Exit is kCommandExit). Left and
    /// right move along the row (command 0 is skipped when it is disabled), down goes back to slot 0 of the bag, and
    /// cancel goes to Exit, or from Exit closes the screen. Confirm runs the command (runCommand). In an event's item
    /// selection only Exit is there. Next: Visibility while it stays on the commands, else what the command, the click
    /// or exitMenu returns.
    /// @address 0x5E296A
    uGUISubMenu::Next uGUISubMenu::moveCommands(Input& in)
    {
        if (gui()->Mes_isPadWait())
            return Next::Visibility;
        if (cancelPressed(in.trigger))
        {
            // 0x5E2EDE: cancel on Exit closes the screen, elsewhere goes to Exit.
            if (mCommandCursor == kCommandExit)
            {
                SC_FXReq(kSoundPartnerWindow);
                SC_FXReq(kSoundClose);
                in.close = true;
                SC_FXReq(kSoundCancel);
            }
            else
            {
                mCommandCursor = kCommandExit;
                SC_FXReq(kSoundCancel);
            }
            if (in.close)
                return exitMenu();
            return Next::Visibility;
        }
        if (confirmPressed(in.trigger))
            return runCommand();
        if (mChangeRequest == 1)
        {
            mChangeRequest = 0;
            return askPlayerChange();
        }
        if ((in.trigger & kPadPlayerChange) != 0)
        {
            if (subMenu()->mMenuType == 3)
                return Next::Visibility;
            return askPlayerChange();
        }
        if ((in.trigger & getDirectExitButton()) != 0)
        {
            if (subMenu()->mMenuType == 3)
                return Next::Visibility;
            SC_FXReq(kSoundCancel);
            return exitMenu();
        }
        if ((in.trigger & kPadPartnerWindow) != 0)
            return switchPartnerWindow();
        if ((in.trigger & kPadDown) != 0)
        {
            mCursor = 0; // SLOT: down from the commands onto slot 0
            mCursorOnPersonal = 0;
            mCursorOnSecondHalf = 0;
            mState = kStateBag;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadLeft) != 0)
        {
            if (subMenu()->mMenuType == 3)
                return Next::Visibility;
            if (mCommand0Enabled == 0)
            {
                mCommandCursor--;
                if (mCommandCursor < 1)
                {
                    mCommandCursor = kCommandExit;
                    SC_FXReq(kSoundCursor);
                    return Next::Visibility;
                }
            }
            else
            {
                mCommandCursor--;
                if (mCommandCursor < 0)
                    mCommandCursor = kCommandExit;
            }
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadRight) != 0)
        {
            if (subMenu()->mMenuType == 3)
                return Next::Visibility;
            mCommandCursor++;
            if (mCommandCursor >= kCommands)
                mCommandCursor = mCommand0Enabled == 0 ? 1 : 0;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }

        // 0x5E2B52: a click.
        if (!isMouseClick())
            return Next::Visibility;
        getMousePos(in.mouse);
        bool run = false;  // the original's [esp+0x17]: Exit clicked in an event's item selection
        bool tabs = false; // [esp+0x16]: a partner tab clicked
        if (subMenu()->mMenuType == 3)
        {
            if (isHitMouse(mpCommands[kCommandExit], mpCommandHits[kCommandExit], *in.mouse, true))
                run = true;
        }
        else
        {
            for (int i = 0; i < kCommands; i++)
            {
                if (isHitMouse(mpCommands[i], mpCommandHits[i], *in.mouse, false) && (i != 0 || mCommand0Enabled != 0))
                {
                    if (mCommandCursor == i)
                        return runCommand();
                    mCommandCursor = i;
                    SC_FXReq(kSoundCursor);
                    return Next::Visibility;
                }
            }
        }
        const int slot = hitBagSlot(mMainBag, items()->GetMainBag(), *in.mouse); // SLOT: the slot under the mouse
        if (slot >= 0)
        {
            SC_FXReq(kSoundCursor);
            mCursor = slot;
            mCursorOnSecondHalf = 0;
            mCursorOnPersonal = 0;
            mState = kStateBag;
        }
        else if (subMenu()->mMenuType != 3 && isHitMouse(mpPersonal, mpPersonalHit, *in.mouse, true))
        {
            SC_FXReq(kSoundCursor);
            mCursor = 0; // SLOT: the cursor's slot is 0 while the personal item is on
            mCursorOnPersonal = 1;
            mState = kStateBag;
        }
        else if (isHitMouse(mpPartnerTabs[0], mpPartnerTabHits[0], *in.mouse, true) ||
                 isHitMouse(mpPartnerTabs[1], mpPartnerTabHits[1], *in.mouse, true))
            tabs = true;
        if (run)
            return runCommand();
        if (tabs)
            return switchPartnerWindow();
        return Next::Visibility;
    }

    /// Runs the command at mCommandCursor: 0 starts the file list (sub-flow 3), 1 and 3 close the screen with result 1
    /// and 2 (sub-flow 6), 2 opens the partner menu (sub-flow 4), and Exit leaves the screen (exitMenu).
    /// @address 0x5E2DE5
    uGUISubMenu::Next uGUISubMenu::runCommand()
    {
        switch (mCommandCursor)
        {
        case 0:
            SC_FXReq(kSoundDecide);
            mSubFlow = 3;
            mFileStep = 0;
            break;
        case 1:
            SC_FXReq(kSoundDecide);
            SC_FXReq(kSoundPartnerWindow);
            SC_FXReq(kSoundClose);
            mResult = 1;
            mSubFlow = 6;
            break;
        case 2:
            SC_FXReq(kSoundDecide);
            SC_FXReq(kSoundPartnerWindow);
            SC_FXReq(kSoundClose);
            mSubFlow = 4;
            break;
        case 3:
            SC_FXReq(kSoundDecide);
            SC_FXReq(kSoundPartnerWindow);
            SC_FXReq(kSoundClose);
            mResult = 2;
            mSubFlow = 6;
            break;
        case kCommandExit:
            SC_FXReq(kSoundPartnerWindow);
            SC_FXReq(kSoundClose);
            return exitMenu();
        default:
            break;
        }
        return Next::Visibility;
    }

    /// Shows or hides the partner's window (flow 7 shows it, flow 6 hides it). Nothing happens in an event's item
    /// selection or when alone (no partner). Next: Description.
    /// @address 0x5E2D7E
    uGUISubMenu::Next uGUISubMenu::switchPartnerWindow()
    {
        if (subMenu()->mMenuType == 3)
            return Next::Visibility;
        if (getSubPlayer() == nullptr)
            return Next::Visibility;
        SC_FXReq(kSoundPartnerWindow);
        if (mPartnerShown == 1)
        {
            mPartnerShown = 0;
            changeFlow(6);
        }
        else
        {
            mPartnerShown = 1;
            changeFlow(7);
        }
        return Next::Description;
    }

    /// Leaves the screen: the state goes back to Open and the result is 3 (sub-flow 6 closes it). Before that, the
    /// first exit as Rebecca (player type 0) with story flag 0x179 set changes the character to the partner first
    /// (askPlayerChange). The change then leaves here again (mChangeOnExit, see movePlayerChange). Next: Visibility, or
    /// Description when it asks for the change.
    /// @address 0x5E35BE
    uGUISubMenu::Next uGUISubMenu::exitMenu()
    {
        if (mChangeOnExit == 0 && getMainPlayer()->getPlayerType() == 0 &&
            flag::sFlagManager::m_instance->get(0x179) != 0)
        {
            mChangeOnExit = 1;
            return askPlayerChange();
        }
        mState = kStateOpen;
        mResult = 3;
        mSubFlow = 6;
        return Next::Visibility;
    }

    /// Asks for a character change (checkPlayerChange). When it is allowed, the state goes to PlayerChange, with the
    /// cursor on slot 0 and the bag's cursor hidden. Next: Description, whether or not the change was allowed.
    /// @address 0x5E360E
    uGUISubMenu::Next uGUISubMenu::askPlayerChange()
    {
        if (checkPlayerChange(false))
        {
            mCursor = 0; // SLOT: the cursor starts on slot 0
            mCursorOnPersonal = 0;
            setInstActiveEx(mMainBag.mpCursor, false);
            mState = kStatePlayerChange;
        }
        return Next::Description;
    }

    /// State 4 (0x5E2F31): changes the controlled character (playerChange), then the flow (1 with the partner's window
    /// out, else 4). With an exit waiting (mChangeOnExit) the screen leaves (exitMenu); else the state goes to Bag.
    /// Next: Visibility, or whatever exitMenu returns.
    /// @address 0x5E2F31
    uGUISubMenu::Next uGUISubMenu::movePlayerChange()
    {
        playerChange(false);
        // itembox.cpp 0x5E2F3A: the box stays usable for the character it was opened by (mPartnerMode).
        if (ItemBox* box = openItemBox())
            box->playerChanged(this);
        changeFlow(mPartnerShown == 1 ? 1 : 4);
        if (mChangeOnExit == 1)
            return exitMenu();
        mState = kStateBag;
        return Next::Visibility;
    }

    /// State 5 (0x5E2F6C): the item window is opening, and its two row lists animate in. Waits until both have ended.
    /// Next: Item, once both have ended; else Visibility.
    /// @address 0x5E2F6C
    uGUISubMenu::Next uGUISubMenu::moveItemOpen()
    {
        if (mpItemRowsA->isEnd() == 1 && mpItemRowsB->isEnd() == 1)
            mState = kStateItem;
        return Next::Visibility;
    }

    /// State 6 (0x5E2FA5): the item window (mItemPropCursor on the rows in mItemPropCommands). Up and down move
    /// between the rows (a single row does not move). Confirm runs the row (runItemCommand), and cancel closes the
    /// window: back to Bag, or, for an item pickup, to sub-flow 2. A click on a row selects it (a second click runs
    /// it), and a click outside the window closes it. Nothing responds while the window's closing sequence plays.
    /// Next: Visibility, or whatever the row's command returns.
    /// @address 0x5E2FA5
    uGUISubMenu::Next uGUISubMenu::moveItem(Input& in)
    {
        if (isEndSequence(mpItemWindow, kSequenceItemWindowClose) == 0)
            return Next::Visibility;
        if (gui()->Mes_isPadWait())
            return Next::Visibility;
        if (cancelPressed(in.trigger))
        {
            // 0x5E3B25
            if (subMenu()->isItemGetMenu())
            {
                endItemProperty();
                mSubFlow = 2;
                changeFlow(5);
                mPickupStep = 3;
                return Next::Visibility;
            }
            endItemProperty();
            mState = kStateBag;
            return Next::Visibility;
        }
        if (confirmPressed(in.trigger))
            return runItemCommand(in);
        if ((in.repeat & kPadUp) != 0)
        {
            if (mItemPropCount < 2)
                return Next::Visibility;
            mItemPropCursor--;
            if (mItemPropCursor < 0)
                mItemPropCursor = mItemPropCount - 1;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadDown) != 0)
        {
            if (mItemPropCount < 2)
                return Next::Visibility;
            mItemPropCursor++;
            if (mItemPropCursor >= mItemPropCount)
                mItemPropCursor = 0;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }

        // 0x5E307A: a click on a row (twice: runs it), or on the window (closes it).
        if (!isMouseClick())
            return Next::Visibility;
        getMousePos(in.mouse);
        int row = -1;
        for (int i = 0, n = mItemPropCount; i < n && row < 0; i++)
        {
            if (isHitMouse(mpItemRowsA, mpItemRowHitsA[i], *in.mouse, true))
                row = i;
        }
        for (int i = 0, n = mItemPropCount; i < n && row < 0; i++)
        {
            if (isHitMouse(mpItemRowsB, mpItemRowHitsB[i], *in.mouse, true))
                row = i;
        }
        if (row >= 0)
        {
            // 0x5E3150
            if (mItemPropCursor == row)
                return runItemCommand(in);
            mItemPropCursor = row;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if (!isHitMouse(mpItemWindow, mpItemWindowHit, *in.mouse, true))
            return Next::Visibility;
        mpItemWindow->setSequenceId(kSequenceItemWindowClose);
        SC_FXReq(kSoundDecide);
        return Next::Visibility;
    }

    /// Runs the item window's row at mItemPropCursor (its kProp* command): Use, Equip, Combine (state Combine, from the
    /// cursor, or from slot 0 in an item pickup), Check (sub-flow 1), Drop, Exchange, and Close (the window's closing
    /// sequence). Next: as the command returns.
    /// @address 0x5E3168
    uGUISubMenu::Next uGUISubMenu::runItemCommand(Input& in)
    {
        switch (mItemPropCommands[mItemPropCursor])
        {
        case kPropUse:
            return itemUse(in);
        case kPropEquip:
            return itemEquip();
        case kPropCombine:
            // 0x5E3808: the combine target starts at the cursor (in an item pickup: at slot 0).
            if (subMenu()->mMenuType == 0)
            {
                mCombineCursor = mCursor;
                mCombineOnSecondHalf = mCursorOnSecondHalf;
            }
            else
            {
                mCombineCursor = 0; // SLOT: an item pickup starts the combine on slot 0
                mCombineOnSecondHalf = 0;
            }
            SC_FXReq(kSoundDecide);
            mState = kStateCombine;
            return Next::Visibility;
        case kPropCheck:
            mCheckStep = 0;
            mSubFlow = 1;
            SC_FXReq(kSoundClose);
            SC_FXReq(kSoundDecide);
            return Next::Visibility;
        case kPropDrop:
            return itemDrop();
        case kPropExchange:
            return itemExchange();
        case kPropClose:
            mpItemWindow->setSequenceId(kSequenceItemWindowClose);
            SC_FXReq(kSoundDecide);
            return Next::Visibility;
        default:
            return Next::Visibility;
        }
    }

    /// Use (0x5E3185). The suitcase opens the costume change (sub-flow 5). A recovery item (0x2A to 0x35, but not 0x2D,
    /// and 0x88) is used at once, or refused with message 0xF when it can't be. An item pickup then finishes (sub-flow
    /// 2). Otherwise the slot is emptied, except that item 0x88 changes the personal item to 0x7B. Weapons, ammo and
    /// the like (0x19 to 0x1E, 0x1F to 0x29, 0x2D, 0x36 and 0x37) are refused. A key item (0x38 to 0x8D) is decided by
    /// the room's script (checkItem3). Items 0x66 and 0x7F are used only at their extra hit area, and are kept.
    /// Next: Visibility, or exitMenu when the item was used and the screen closes.
    /// @address 0x5E3185
    uGUISubMenu::Next uGUISubMenu::itemUse(Input& in)
    {
        if (mCursorOnPersonal == 1 && items()->isSuitCase(true) == 1)
        {
            // The suitcase: the costume change (sub-flow 5) on move line 22.
            void* memory = uGUICostume::operatorNew(uGUICostume::kSize, uGUICostume::kAlign);
            uGUICostume* costume = memory != nullptr ? static_cast<uGUICostume*>(memory)->construct() : nullptr;
            mpCostume = costume;
            unit::sGameUnit::mpInstance->addBottom(0x16, costume, 0, 0);
            SC_FXReq(kSoundDecide);
            mCostumeStep = 0;
            mSubFlow = 5;
            return Next::Visibility;
        }

        chara::cBaggage* bag = items()->GetMainBag();
        int id;
        if (subMenu()->isItemGetMenu())
            id = mPickupItemId;
        else if (mCursorOnPersonal == 1)
            id = bag->mPersonal.mId;
        else
            id = bag->slot(mCursor).mId;
        bool pickupDone = false; // the original's [esp+0x16]

        // Refuses with message `message` (a sound, and the window stays).
        auto refuse = [&](uint32_t message) {
            setPadWaitMessage(kMessageStatus, message);
            SC_FXReq(kSoundRefuse);
            return Next::Visibility;
        };
        // 0x5E3588: after a use. An item pickup is finished (sub-flow 2); a closing item closes the screen.
        auto used = [&] {
            if (pickupDone)
            {
                endItemProperty();
                changeFlow(5);
                mSubFlow = 2;
                mPickupStep = 7;
            }
            if (in.close)
                return exitMenu();
            return Next::Visibility;
        };

        // The recovery items (0x2A..0x35 but 0x2D, and 0x88).
        if ((static_cast<uint32_t>(id - 0x2A) <= 0xB && id != 0x2D) || id == 0x88)
        {
            if (bag->UseRecoveryItem(getMainPlayer(), id) != 1)
                return refuse(0xF);
            if (subMenu()->isItemGetMenu())
            {
                mPickupDone = 1;
                pickupDone = true;
            }
            else
            {
                if (id == 0x88)
                    bag->ChangeItem(kPersonalSlot, 0x7B, 1);
                else
                    bag->DelItem(mCursor);
                endItemProperty();
                mState = kStateBag;
            }
            setupPlayerStatus();
            setupItemBag();
            SC_FXReq(kSoundDecide);
            achievement::sAchievementUnlocker::m_instance->onUseItem(id);
            return used();
        }
        // 0x5E334C: what can't be used (weapons, ammo and the like).
        if (id == 0x2D || (id >= 0x19 && id <= 0x1E) || (id >= 0x36 && id <= 0x37) || (id >= 0x1F && id <= 0x29))
        {
            if (static_cast<uint32_t>(id - 0x1F) <= 0xA)
                return refuse(0x10);
            return refuse(0xF);
        }
        if (static_cast<uint32_t>(id - 0x38) > 0x55)
            return Next::Visibility;
        // The key items (0x38..0x8D): the room's scripts decide.
        if (subMenu()->isItemGetMenu())
            return refuse(0xF);
        if (script::sEventScript::m_instance->checkItem3(eventRoom(), id) == 0)
            return refuse(0xF);
        bool consume = true;
        if (id == 0x68)
        {
            if (mCanUseItem68 == 0)
                return refuse(0xF);
        }
        else if (id == 0x66 || id == 0x7F)
        {
            // 0x5E34B6: only at the matching extra hit area (1 for 0x7F, 2 for 0x66).
            const int extraHitArea = getMainPlayer()->getExtraAtariNo(1);
            if (!((extraHitArea == 1 && id == 0x7F) || (extraHitArea == 2 && id == 0x66)))
                return refuse(0x45);
            consume = false;
        }
        // 0x5E34EF (kept) and 0x5E342A (used up). uGUISubMenu.cpp lines 0x14D8 and 0x14F0:
        // assert(checkItem(...)), which crashes the game when the room's script takes no item after checkItem3
        // said it would. Here the item is refused instead, so it isn't used up without its event.
        if (script::sEventScript::m_instance->checkItem(eventRoom(), id) == 0)
            return refuse(0xF);
        if (consume && id != 0x68 && id != 0x6A && id != 0x7B && id != 0x72)
            bag->DelItem(mCursor);
        // 0x5E3555
        if (subMenu()->isItemGetMenu())
            pickupDone = true;
        else
            in.close = true;
        SC_FXReq(kSoundDecide);
        return used();
    }

    /// Equip (0x5E36A1). Refused with message 0x2B when mCanEquip is 0. In an item pickup the picked-up weapon goes
    /// into the bag and is equipped there. When GetItem merges it into ammo (it returns 10), the bag slot holding item
    /// 0xE is equipped instead, and no room refuses with message 0xC. Otherwise the cursor's weapon is equipped, or
    /// unequipped when it already is. Next: Visibility, or the state moved to Bag.
    /// @address 0x5E36A1
    uGUISubMenu::Next uGUISubMenu::itemEquip()
    {
        if (mCanEquip == 0)
        {
            setPadWaitMessage(kMessageStatus, 0x2B);
            SC_FXReq(kSoundRefuse);
            return Next::Visibility;
        }
        if (subMenu()->isItemGetMenu())
        {
            // The picked-up weapon goes into the bag first.
            chara::cBaggage* bag = items()->GetMainBag();
            int slot = bag->GetItem(mPickupItemId, mPickupItemAmount);
            if (slot == 10)
            {
                // SLOT: it went onto the ammo of the weapon in the bag (item 0xE): equip that one.
                int position = 0;
                while (position < slotCount(bag) && bag->slot(slotAt(position)).mId != 0xE)
                    position++;
                // uGUISubMenu.cpp line 0x1538: assert(false) when there is none (position == the slot count).
                slot = slotAt(position);
            }
            else if (slot == -1)
            {
                setPadWaitMessage(kMessageStatus, 0xC);
                SC_FXReq(kSoundRefuse);
                return Next::Visibility;
            }
            bag->EquipWeapon(slot);
            mPickupDone = 1;
            setupItemBag();
            SC_FXReq(kSoundDecide);
            endItemProperty();
            changeFlow(5);
            mSubFlow = 2;
            mPickupStep = 7;
            return Next::Visibility;
        }
        chara::cBaggage* bag = items()->GetMainBag();
        bag->EquipWeapon(mCursor == bag->mEquipped ? -1 : mCursor);
        endItemProperty();
        mState = kStateBag;
        SC_FXReq(kSoundDecide);
        setupItemBag();
        return Next::Visibility;
    }

    /// Drop (0x5E3899). An omake item can't be dropped (message 0x40). Otherwise a free drop area and a laid-down item
    /// ask first (state DropAsk, "Drop it?"); else the refusal message says why: 0x2E (dropping not allowed), 0x14 (the
    /// item can't be laid down, or there is no free area), or 0x43 and 0x44 for the floor's item limits (1 and 2).
    /// Next: DropAsk, or Visibility with the refusal.
    /// @address 0x5E3899
    uGUISubMenu::Next uGUISubMenu::itemDrop()
    {
        const int id = items()->GetMainBag()->slot(mCursor).mId;
        if (isOmakeItem(id))
        {
            setPadWaitMessage(kMessageStatus, 0x40);
            SC_FXReq(kSoundRefuse);
            return Next::Visibility;
        }
        const bool layDown = items()->IsLayDown(id);
        const int limit = chara::sItemPut::m_instance->CheckNumLimit(getMainPlayer()->getScene());
        if (mCanDrop == 1 && limit == 0)
        {
            mDropArea = chara::sItemPut::m_instance->GetFreeArea(id);
            if (mDropArea != -1 && layDown)
            {
                sGameGUI* messages = gui();
                messages->Mes_Start2(kMessageStatus, 0x11, kMessageItem, messages->getItemMessageId(id), -1);
                gui()->Mes_SetSelection(0);
                // itembox.cpp 0x5E39A4 and 0x5E39AD (Leave not allowed with an item box): the refusal sound instead,
                // and the state stays (the question was started all the same, as there).
                if (spItemBox != nullptr && !spItemBox->canDrop())
                {
                    SC_FXReq(kSoundRefuse);
                    return Next::Visibility;
                }
                SC_FXReq(kSoundDecide);
                mState = kStateDropAsk;
                return Next::Visibility;
            }
        }
        uint32_t message;
        if (mCanDrop == 0)
            message = 0x2E;
        else if (!layDown)
            message = 0x14;
        else if (limit == 1)
            message = 0x43;
        else if (limit == 2)
            message = 0x44;
        else
            message = 0x14;
        setPadWaitMessage(kMessageStatus, message);
        SC_FXReq(kSoundRefuse);
        return Next::Visibility;
    }

    /// Exchange (0x5E3A48). With mPartnerMode 0 (the partner is with the player) the partner's bag opens: the partner's
    /// window is shown (flow 7, if it isn't yet) and the state goes to PartnerBag. Otherwise a message says why not:
    /// 0x12 or 0x13 (partner 1 or 3, with 0x30 or 0x2F by the controlled character's type), or 0x2E (partner 2).
    /// Next: Visibility.
    /// @address 0x5E3A48
    uGUISubMenu::Next uGUISubMenu::itemExchange()
    {
        const uint8_t partner = mPartnerMode;
        if (partner == 0)
        {
            if (mPartnerShown == 0)
            {
                mPartnerShown = 1;
                changeFlow(7);
            }
            SC_FXReq(kSoundDecide);
            mPartnerCursor = 0; // SLOT: the partner's bag starts on slot 0
            mPartnerOnSecondHalf = 0;
            mState = kStatePartnerBag;
            return Next::Visibility;
        }
        if (partner == 1 || partner == 3)
        {
            const int player = getMainPlayer()->getPlayerType();
            gui()->Mes_Start2(kMessageStatus, partner == 1 ? 0x12 : 0x13, kMessageStatus,
                              player == 0 ? 0x30 : 0x2F, -1);
            gui()->Mes_DisableClearOnEnd();
        }
        else if (partner == 2)
            setPadWaitMessage(kMessageStatus, 0x2E);
        SC_FXReq(kSoundRefuse);
        return Next::Visibility;
    }

    /// State 7 (0x5E3B74): the cursor in the partner's bag (mPartnerCursor). Confirm exchanges the cursor's item with
    /// the partner's (exchange), and cancel goes back to the item window (Item). Up, down, left and right move the
    /// cursor; a two-slot item takes a row's two slots, and the edges wrap here (with the item box open, its view
    /// scrolls instead: spItemBox). A click on a slot selects it, or exchanges when it is already selected. Next:
    /// Visibility, Divide (from exchange), or Item (on cancel).
    /// @address 0x5E3B74
    uGUISubMenu::Next uGUISubMenu::movePartnerBag(Input& in)
    {
        if (gui()->Mes_isPadWait())
            return Next::Visibility;
        if (cancelPressed(in.trigger))
        {
            // 0x5E50F7
            mState = kStateItem;
            SC_FXReq(kSoundCancel);
            return Next::Visibility;
        }
        if (confirmPressed(in.trigger))
            return exchange();

        // The item box's view: its slots are the window's six (positions are slots), and its edges scroll it.
        ItemBox* box = openItemBox();
        // itembox.cpp 0x5E3BC5: the box list remaps the direction keys (one item up and down, a page left and right).
        if (box != nullptr)
            in.repeat = box->partnerKeys(this, in.repeat);
        chara::cBaggage* subBag = nullptr;
        if ((in.repeat & kPadUp) != 0)
        {
            if (positionOf(mPartnerCursor) < 2) // SLOT: the top row
            {
                // itembox.cpp 0x5E3BDA: up from the top row scrolls the box.
                if (box != nullptr)
                    box->scrollUp(this);
                return Next::Visibility;
            }
            mPartnerCursor = slotAt(positionOf(mPartnerCursor) - 2); // SLOT: a row up
            subBag = items()->GetSubBag();
            if (subBag == nullptr)
            {
                // uGUISubMenu.cpp line 0x1650: assert(pSubBag != nullptr).
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            // SLOT: onto a row's second slot: a two-slot item there takes the row's first.
            if (mPartnerCursor % 2 == 1 && slotBlock(subBag, mPartnerCursor - 1) == 2)
            {
                mPartnerCursor--;
                mPartnerOnSecondHalf = 1;
            }
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadDown) != 0)
        {
            int down = positionOf(mPartnerCursor) + 2; // SLOT: a row down
            // itembox.cpp 0x5E3CA5: down from the bottom row scrolls the box (and onto a two-slot item's second slot
            // goes to its first).
            if (box != nullptr)
                down = box->scrollDown(this, down);
            if (down >= slotCount(items()->GetSubBag())) // SLOT: past the last row, the cursor stays
                return Next::Visibility;
            mPartnerCursor = slotAt(down);
            if (mPartnerOnSecondHalf == 1)
            {
                subBag = items()->GetSubBag();
                if (subBag == nullptr)
                {
                    // uGUISubMenu.cpp line 0x1665: assert(pSubBag != nullptr).
                    SC_FXReq(kSoundCursor);
                    return Next::Visibility;
                }
                // SLOT: back to the row's second slot when the item below isn't a two-slot one.
                if (slotBlock(subBag, mPartnerCursor) == 1)
                {
                    mPartnerCursor++;
                    mPartnerOnSecondHalf = 0;
                }
            }
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadLeft) != 0)
        {
            // SLOT: the previous slot, wrapping at 0.
            subBag = items()->GetSubBag();
            int position = positionOf(mPartnerCursor) - 1;
            // itembox.cpp 0x5E3D61: left from slot 0 scrolls the box instead of the wrap.
            if (position < 0)
                position = box != nullptr ? box->scrollLeft(this) : slotCount(subBag) - 1;
            mPartnerCursor = slotAt(position);
            if (subBag == nullptr)
            {
                // uGUISubMenu.cpp line 0x167A: assert(pSubBag != nullptr).
                mPartnerOnSecondHalf = 0;
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            if (mPartnerCursor % 2 == 1 && slotBlock(subBag, mPartnerCursor - 1) == 2) // SLOT: a two-slot item's first
                mPartnerCursor--;
            mPartnerOnSecondHalf = 0;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadRight) != 0)
        {
            subBag = items()->GetSubBag();
            if (subBag != nullptr && slotBlock(subBag, mPartnerCursor) == 2)
            {
                // SLOT: over a two-slot item, wrapping at the end.
                const int next = positionOf(mPartnerCursor) + 2;
                mPartnerCursor = next >= slotCount(subBag) ? 0 : slotAt(next);
                if (next >= slotCount(subBag))
                {
                    // itembox.cpp 0x5E3ECA: past the end scrolls the box instead of the wrap. There the cursor holds
                    // the step (6 or 7) while the box redraws.
                    if (box != nullptr)
                        mPartnerCursor = next;
                    mPartnerCursor = box != nullptr ? box->scrollRightTwo(this, next) : 0;
                    mPartnerOnSecondHalf = 0;
                    SC_FXReq(kSoundCursor);
                    return Next::Visibility;
                }
                mPartnerOnSecondHalf = 0;
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            // uGUISubMenu.cpp line 0x1689: assert(pSubBag != nullptr) when it is null, then this step.
            // SLOT: the next slot, wrapping at the end.
            const int next = positionOf(mPartnerCursor) + 1;
            // itembox.cpp 0x5E3E6D: past the end scrolls the box instead of the wrap.
            if (next >= slotCount(subBag))
                mPartnerCursor = box != nullptr ? box->scrollRight(this, next) : 0;
            else
                mPartnerCursor = slotAt(next);
            mPartnerOnSecondHalf = 0;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }

        // itembox.cpp 0x5E3EE5: no clicks in the box window while the box list covers it.
        if (box != nullptr && !box->clicks(this))
            return Next::Visibility;
        if (!isMouseClick())
            return Next::Visibility;
        getMousePos(in.mouse);
        const int slot = hitBagSlot(mSubBag, items()->GetSubBag(), *in.mouse); // SLOT: the slot under the mouse
        if (slot < 0)
            return Next::Visibility;
        if (mPartnerCursor == slot)
            return exchange();
        SC_FXReq(kSoundCursor);
        mPartnerCursor = slot;
        mPartnerOnSecondHalf = 0;
        return Next::Visibility;
    }

    /// Exchanges the cursor's item (mCursor) with the partner's (mPartnerCursor), or starts a divide (state Divide)
    /// when both are the same stackable item or one side is empty. Refused, with the message: the ventilation shaft
    /// (room 0xA4) keeps items 0x66 and 0x7F with the character at their extra hit area (0x15); both slots empty (a
    /// sound); an omake item (0x3F); no room for a two-slot item in the other bag (0xC). Next: Visibility; the state is
    /// Divide after a divide, else Bag.
    /// @address 0x5E3FC0
    uGUISubMenu::Next uGUISubMenu::exchange()
    {
        chara::cBaggage* mainBag = items()->GetMainBag();
        chara::cBaggage* subBag = items()->GetSubBag();
        if (subBag == nullptr)
        {
            // uGUISubMenu.cpp line 0x16DF: assert(pSubBag != nullptr), which crashes the game. Here the exchange
            // ends instead, back to the bag cursor.
            mState = kStateBag;
            return Next::Visibility;
        }
        chara::uPlayerBase* mainPlayer = getMainPlayer();
        chara::uPlayerBase* subPlayer = getSubPlayer();
        const int mainId = mainBag->slot(mCursor).mId;
        const int subId = subBag->slot(mPartnerCursor).mId;

        // Refuses with message `message` (a sound, and the window stays).
        auto refuse = [&](uint32_t message) {
            setPadWaitMessage(kMessageStatus, message);
            SC_FXReq(kSoundRefuse);
            return Next::Visibility;
        };
        // The ventilation shaft (room 0xA4): items 0x66 and 0x7F stay with whoever stands at their extra hit area.
        auto heldAtShaft = [](chara::uPlayerBase* player, int id) {
            if (id == 0x66)
                return player->getExtraAtariNo(1) == 2;
            if (id == 0x7F)
                return player->getExtraAtariNo(1) == 1;
            return false;
        };
        if (mainPlayer->getScene()->mBaseRoom == 0xA4 && mainPlayer->getThink()->getStatus() == 0 &&
            mainPlayer->getThink()->getAction() == 0xF &&
            heldAtShaft(mainPlayer, items()->GetMainBag()->slot(mCursor).mId))
            return refuse(0x15);
        // itembox.cpp 0x5E40E3: the partner's check is skipped while the item box is open (the partner's bag is the
        // box's, and the box can be used alone), and without a partner (the original would crash on it).
        ItemBox* box = openItemBox();
        if (subPlayer != nullptr && box == nullptr && subPlayer->getScene()->mBaseRoom == 0xA4 &&
            subPlayer->getThink()->getStatus() == 0 && subPlayer->getThink()->getAction() == 0xF &&
            heldAtShaft(subPlayer, items()->GetSubBag()->slot(mPartnerCursor).mId))
            return refuse(0x15);

        // 0x5E41AD: a two-slot item needs a free slot in the other bag (its own slot counts when it is empty).
        const int mainBlock = items()->GetBlock(mainId);
        const int subBlock = items()->GetBlock(subId);
        int mainFree = mainBag->GetFreeNum();
        // itembox.cpp 0x5E4204: a two-slot item going into the box gets a free row in the view first. The item under
        // the partner's cursor stays the same (the view may scroll with the cursor), so subId still holds.
        if (box != nullptr)
            box->makeRoom(this, subBag, mainBlock);
        int subFree = subBag->GetFreeNum();
        if (mainId == 0)
            mainFree--;
        if (subId == 0)
            subFree--;
        const bool fits =
            mainBlock == subBlock || !((mainBlock == 2 && subFree == 0) || (subBlock == 2 && mainFree == 0));
        if (mainId == 0 && subId == 0)
        {
            SC_FXReq(kSoundRefuse);
            return Next::Visibility;
        }
        if (isOmakeItem(mainId) || isOmakeItem(subId))
        {
            setPadWaitMessage(kMessageStatus, 0x3F);
            return Next::Visibility;
        }
        if (!fits)
            return refuse(0xC);

        // A stackable item divides (kStateDivide), unless item 0xE has the count 0xFFFF, or an amount is 0xFFFF
        // (the first test).
        bool divide = true;
        if ((mainId == 0xE && mainBag->getItemNumForUI(static_cast<uint32_t>(mCursor)) == 0xFFFF) ||
            (subId == 0xE && subBag->getItemNumForUI(static_cast<uint32_t>(mPartnerCursor)) == 0xFFFF))
            divide = false;
        const int mainAmount = mainBag->slot(mCursor).mAmount;
        const int subAmount = subBag->slot(mPartnerCursor).mAmount;
        if (divide && ((mainAmount != 0xFFFF && subAmount != 0xFFFF && isDivideItem(mainId, subId)) ||
                       isDivideItem(subId, mainId)))
        {
            // The same stackable item (or one side empty): divide it (kStateDivide).
            mDivideAmount = 0;
            mState = kStateDivide;
            gui()->Mes_Done();
            mpDivideTexts[0]->setMessageId(kMessageStatus, 0x21, false);
            mpDivideTexts[1]->setMessageId(kMessageStatus, 0x22, false);
            mpDivideTexts[2]->setMessageId(kMessageStatus, 0x25, false);
            mpDivideTexts[3]->setMessageId(kMessageStatus, 0x23, false);
            mpDivideTexts[4]->setMessageId(kMessageStatus, 0x24, false);
            mpDivideTexts[5]->setMessageId(kMessageStatus, 0x26, false);
            mpDivideTexts[6]->setMessageId(kMessageStatus, 0x27, false);
            setupItemBagOnDivide();
            SC_FXReq(kSoundDecide);
            return Next::Visibility;
        }
        items()->trade(mCursor, mPartnerCursor);
        // SLOT: a two-slot item's second half (0xB4) under a cursor: the cursor goes to its first.
        if (mainBag->slot(mCursor).mId == 0xB4)
            mCursor--;
        if (subBag->slot(mPartnerCursor).mId == 0xB4)
            mPartnerCursor--;
        mCursorOnSecondHalf = 0;
        setupItemBag();
        endItemProperty();
        mState = kStateBag;
        SC_FXReq(kSoundDecide);
        return Next::Visibility;
    }

    /// State 8 (0x5E4469): divides an amount (mDivideAmount) between the cursor's slot and the partner's. The divide's
    /// arrows (mouse), left and right, the all-left and all-right keys (Q and E) and the wheel move a step
    /// (divideAdjust). Confirm stores the amounts (divideConfirm). Cancel goes back to PartnerBag, and the texts clear
    /// unless the state
    /// is still Divide. Next: Visibility (also with no partner's bag, where the texts stay).
    /// @address 0x5E4469
    uGUISubMenu::Next uGUISubMenu::moveDivide(Input& in)
    {
        if (isMouseRepeatL())
        {
            getMousePos(in.mouse);
            for (int i = 0; i < 4; i++)
            {
                if (isHitMouse(mpDivideArrows[i], mpDivideArrowHits[i], *in.mouse, true))
                {
                    switch (i)
                    {
                    case 0:
                        in.repeat |= kPadLeft;
                        break;
                    case 1:
                        in.repeat |= kPadRight;
                        break;
                    case 2:
                        in.trigger |= kPadDivideAllLeft;
                        break;
                    case 3:
                        in.trigger |= kPadDivideAllRight;
                        break;
                    default:
                        break;
                    }
                    break;
                }
            }
            // The item window's Exchange row confirms.
            for (int i = 0, n = mItemPropCount; i < n; i++)
            {
                if (mItemPropCommands[i] == kPropExchange)
                {
                    if (isHitMouse(mpItemRowsA, mpItemRowHitsA[i], *in.mouse, true))
                        in.trigger |= gamePad()->mConfirmMask;
                    break;
                }
            }
        }
        const mt::sKeyboard* keyboard = mt::sKeyboard::mpInstance;
        if (keyboard->pressed(kKeyPartnerWindow))
            in.trigger |= kPadDivideAllLeft;
        else if (keyboard->pressed(kKeyDivideAllRight))
            in.trigger |= kPadDivideAllRight;
        if (isMouseWheelUp())
            in.repeat |= kPadLeft;
        else if (isMouseWheelDown())
            in.repeat |= kPadRight;

        if (cancelPressed(in.trigger))
        {
            setupItemBag();
            SC_FXReq(kSoundCancel);
            mState = kStatePartnerBag;
        }
        else if (confirmPressed(in.trigger))
        {
            if (divideConfirm() == Next::Description)
                return Next::Visibility; // no partner's bag: the texts stay
        }
        else if ((in.repeat & (kPadLeft | kPadRight)) != 0 ||
                 (in.trigger & (kPadDivideAllLeft | kPadDivideAllRight)) != 0)
        {
            if (divideAdjust(in) == Next::Description)
                return Next::Visibility; // no partner's bag: the texts stay
        }
        // 0x5E48F4
        if (mState != kStateDivide)
        {
            for (cGUIObjMessageGame* text : mpDivideTexts)
                text->clearMessageGame();
        }
        return Next::Visibility;
    }

    /// Stores the divided amounts in both slots (mDivideAmount is moved from the partner's slot to the cursor's), then
    /// redraws the bags and goes to Bag. The item is the cursor's, or the partner's when the cursor's slot is empty.
    /// Next: Visibility, or Description when there is no partner's bag (the original leaves the texts uncleared).
    /// @address 0x5E45D3
    uGUISubMenu::Next uGUISubMenu::divideConfirm()
    {
        chara::cBaggage* mainBag = items()->GetMainBag();
        chara::cBaggage* subBag = items()->GetSubBag();
        if (subBag == nullptr)
            return Next::Description;
        const int id = mainBag->slot(mCursor).mId != 0 ? mainBag->slot(mCursor).mId
                                                         : subBag->slot(mPartnerCursor).mId;
        chara::cBaggage::Slot mainSlot;
        mainSlot.mId = id;
        mainSlot.mAmount = mainBag->slot(mCursor).mAmount + mDivideAmount;
        chara::cBaggage::Slot subSlot;
        subSlot.mId = id;
        subSlot.mAmount = subBag->slot(mPartnerCursor).mAmount - mDivideAmount;
        mainBag->slot(mCursor) = mainSlot;
        subBag->slot(mPartnerCursor) = subSlot;
        items()->BagFill();
        setupItemBag();
        endItemProperty();
        SC_FXReq(kSoundDecide);
        mState = kStateBag;
        return Next::Visibility;
    }

    /// Moves a step of the amount (mDivideAmount). Left moves from the cursor's slot into the partner's, right the
    /// other way, and the all-left and all-right keys move all of it. The step is the divide table's for the item
    /// (saDivideTable by ItemtoDivSrc), and a slot holds at most 300 of item 0x28 and 255 of the others. Next:
    /// Visibility, or Description when there is no partner's bag.
    /// @address 0x5E46FE
    uGUISubMenu::Next uGUISubMenu::divideAdjust(Input& in)
    {
        chara::cBaggage* mainBag = items()->GetMainBag();
        chara::cBaggage* subBag = items()->GetSubBag();
        if (subBag == nullptr)
            return Next::Description;
        // giver: the slot the step comes from; taker: the one it goes to.
        int giverId;
        int takerId;
        int giverLeft;  // what the giver has with mDivideAmount moved
        int takerHas;   // what the taker has with mDivideAmount moved
        int mainAmount; // the cursor's slot's amount in the bag
        bool fromMain;  // the original's [esp+0x17]
        if ((in.repeat & kPadLeft) == 0 && (in.trigger & kPadDivideAllLeft) == 0)
        {
            const chara::cBaggage::Slot& subSlot = subBag->slot(mPartnerCursor);
            giverId = subSlot.mId;
            const int subAmount = subSlot.mAmount;
            const chara::cBaggage::Slot& mainSlot = mainBag->slot(mCursor);
            takerId = mainSlot.mId;
            mainAmount = mainSlot.mAmount;
            giverLeft = subAmount - mDivideAmount;
            takerHas = mainAmount + mDivideAmount;
            fromMain = false;
        }
        else
        {
            const chara::cBaggage::Slot& mainSlot = mainBag->slot(mCursor);
            giverId = mainSlot.mId;
            mainAmount = mainSlot.mAmount;
            const chara::cBaggage::Slot& subSlot = subBag->slot(mPartnerCursor);
            takerId = subSlot.mId;
            const int subAmount = subSlot.mAmount;
            fromMain = true;
            giverLeft = mainAmount + mDivideAmount;
            takerHas = subAmount - mDivideAmount;
        }
        if (giverId == 0)
            giverId = takerId;
        else if (takerId == 0)
            takerId = giverId;
        int step;
        if ((in.trigger & (kPadDivideAllLeft | kPadDivideAllRight)) != 0)
            step = giverLeft;
        else
        {
            const int row = items()->ItemtoDivSrc(giverId);
            // uGUISubMenu.cpp line 0x1851: assert(index >= 0 && index < ARRAY_SIZE(saDivideTable)), which crashes
            // the game (e.g. for item 0x29, which isDivideItem takes but ItemtoDivSrc doesn't: -1). Here nothing
            // moves instead.
            const int rows = static_cast<int>(sizeof(saDivideTable) / sizeof(saDivideTable[0]));
            step = row >= 0 && row < rows ? saDivideTable[row] : 0;
        }
        if (giverLeft > 0)
        {
            // What a slot holds at most: 300 of item 0x28, 255 of the others.
            const int maxAmount = takerId == 0x28 ? 300 : 0xFF;
            if (takerHas < maxAmount)
            {
                const int total = takerHas + giverLeft;
                int taker = takerHas + step;
                if (taker > maxAmount)
                    taker = maxAmount;
                int giver = total - taker;
                if (giver < 0)
                {
                    taker += giver;
                    giver = 0;
                }
                mDivideAmount = fromMain ? giver - mainAmount : taker - mainAmount;
            }
        }
        setupItemBagOnDivide();
        SC_FXReq(kSoundCursor);
        return Next::Visibility;
    }

    /// State 9 (0x5E4953): "Drop it?", the item's message window with Yes and No. No, or the drop area being gone, goes
    /// back to Item. Yes preloads the item's model (0x71, a floor item) and goes to Drop. Next: Item, or Drop.
    /// @address 0x5E4953
    uGUISubMenu::Next uGUISubMenu::moveDropAsk()
    {
        int selection = 0;
        if (gui()->Mes_Main(&selection) != 0)
            return Next::Visibility;
        selection--;
        if (mDropArea == -1 || selection != 0)
        {
            SC_FXReq(kSoundCancel);
            mState = kStateItem;
            return Next::Visibility;
        }
        preLoadItemModel(0x71, items()->GetMainBag()->slot(mCursor).mId);
        SC_FXReq(kSoundDecide);
        mState = kStateDrop;
        return Next::Visibility;
    }

    /// State 10 (0x5E49F0): waits for the item's model (preLoadItemModel), then drops the item at the drop area
    /// (mDropArea) in front of the controlled character, deletes it from the bag and goes back to Bag.
    /// Next: Visibility.
    /// @address 0x5E49F0
    uGUISubMenu::Next uGUISubMenu::moveDrop()
    {
        if (!chara::sGameChara::m_instance->isLoadEnd())
            return Next::Visibility;
        chara::uPlayerBase* player = chara::sPlayer::m_instance->getMain();
        chara::cBaggage* bag = items()->GetMainBag();
        const int id = bag->slot(mCursor).mId;
        mt::MtMatrix matrix = mt::MtMatrix::Identity;
        mt::MtVector3 angle;
        matrix.mulRotTransXYZ(*player->getAngle(&angle), player->mPos);
        chara::sItemPut::m_instance->GetAreaMatrix(&matrix, &matrix, mDropArea);
        const float height = items()->Item2LeaveHeight(id);
        matrix.m[3][1] = height + matrix.m[3][1];
        chara::ItemData item;
        item.mId = id;
        item.mAmount = bag->slot(mCursor).mAmount;
        mt::MtVector3 position;
        position.x = matrix.m[3][0];
        position.y = matrix.m[3][1];
        position.z = matrix.m[3][2];
        position.w = matrix.m[3][3];
        mt::MtVector3 rotation;
        chara::sItemPut::m_instance->CreateItem(&item, &position, matrix.eulerAngleZXY(&rotation));
        bag->DelItem(mCursor);
        mCursorOnSecondHalf = 0;
        setupItemBag();
        endItemProperty();
        mState = kStateBag;
        return Next::Visibility;
    }

    /// State 11 (0x5E4BBA): picks the item to combine with, the target (mCombineCursor, or the personal item). It moves
    /// like the bag. Cancel goes back to Item, and confirm combines (combine). A click on a slot selects it, or
    /// combines
    /// when it is already selected. Next: Visibility, or Item on cancel.
    /// @address 0x5E4BBA
    uGUISubMenu::Next uGUISubMenu::moveCombine(Input& in)
    {
        if (gui()->Mes_isPadWait())
            return Next::Visibility;
        if (cancelPressed(in.trigger))
        {
            // 0x5E50F7
            mState = kStateItem;
            SC_FXReq(kSoundCancel);
            return Next::Visibility;
        }
        if (confirmPressed(in.trigger))
            return combine();

        chara::cBaggage* bag = nullptr;
        if ((in.repeat & kPadUp) != 0)
        {
            if (mCombineOnPersonal != 0)
                return Next::Visibility;
            if (positionOf(mCombineCursor) < 2) // SLOT: the top row
                return Next::Visibility;
            const int cursor = slotAt(positionOf(mCombineCursor) - 2); // SLOT: a row up
            mCombineCursor = cursor;
            if (cursor % 2 != 0) // SLOT: a row's second slot
            {
                bag = items()->GetMainBag();
                if (slotBlock(bag, cursor - 1) == 2)
                {
                    mCombineCursor--;
                    mCombineOnSecondHalf = 1;
                }
            }
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadDown) != 0)
        {
            if (mCombineOnPersonal != 0)
                return Next::Visibility;
            const int down = positionOf(mCombineCursor) + 2; // SLOT: a row down
            if (down >= slotCount(items()->GetMainBag()))   // SLOT: past the last row, the cursor stays
                return Next::Visibility;
            const int cursor = slotAt(down);
            mCombineCursor = cursor;
            if (mCombineOnSecondHalf == 1)
            {
                bag = items()->GetMainBag();
                if (slotBlock(bag, cursor) == 1) // SLOT: back to the row's second slot
                {
                    mCombineCursor++;
                    mCombineOnSecondHalf = 0;
                }
            }
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }
        if ((in.repeat & kPadLeft) != 0)
        {
            if (mCombineOnPersonal == 0)
            {
                // SLOT: from a row's first slot to the personal item, else to the row's first slot.
                if (mCombineCursor % 2 == 0)
                    mCombineOnPersonal = 1;
                else
                    mCombineCursor = mCombineCursor - 1;
                SC_FXReq(kSoundCursor);
            }
            mCombineOnSecondHalf = 0;
            return Next::Visibility;
        }
        if ((in.repeat & kPadRight) != 0)
        {
            if (mCombineOnPersonal == 1)
            {
                mCombineOnPersonal = 0;
                mCombineOnSecondHalf = 0;
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            bag = items()->GetMainBag();
            if (slotBlock(bag, mCombineCursor) == 2)
            {
                // SLOT: over a two-slot item, wrapping at the end.
                const int next = positionOf(mCombineCursor) + 2;
                mCombineCursor = next >= slotCount(bag) ? 0 : slotAt(next);
                if (next >= slotCount(bag))
                {
                    mCombineCursor = 0;
                    mCombineOnSecondHalf = 0;
                    SC_FXReq(kSoundCursor);
                    return Next::Visibility;
                }
                mCombineOnSecondHalf = 0;
                SC_FXReq(kSoundCursor);
                return Next::Visibility;
            }
            // SLOT: the next slot, wrapping at the end.
            const int next = positionOf(mCombineCursor) + 1;
            mCombineCursor = next >= slotCount(bag) ? 0 : slotAt(next);
            mCombineOnSecondHalf = 0;
            SC_FXReq(kSoundCursor);
            return Next::Visibility;
        }

        // 0x5E4E6E: a click.
        if (!isMouseClick())
            return Next::Visibility;
        getMousePos(in.mouse);
        const int slot = hitBagSlot(mMainBag, items()->GetMainBag(), *in.mouse); // SLOT: the slot under the mouse
        if (slot >= 0)
        {
            if (mCombineOnPersonal == 0 && mCombineCursor == slot)
                return combine();
            SC_FXReq(kSoundCursor);
            mCombineCursor = slot;
            mCombineOnPersonal = 0;
            mCombineOnSecondHalf = 0;
            return Next::Visibility;
        }
        if (!isHitMouse(mpPersonal, mpPersonalHit, *in.mouse, true))
            return Next::Visibility;
        if (mCombineOnPersonal == 1)
            return combine();
        mCombineCursor -= mCombineCursor % 2; // SLOT: the row's first slot stays the cursor's
        mCombineOnPersonal = 1;
        SC_FXReq(kSoundCursor);
        return Next::Visibility;
    }

    /// Combines the item the item window was opened for (the cursor's item, or the personal item) with the target
    /// (mCombineCursor, or the personal item) through executeCombine. The same slot (not in an item pickup), or an
    /// empty slot, refuses with a sound. On success an item pickup goes on in sub-flow 2 (step 7), else the state goes
    /// to Bag. Next: Visibility.
    /// @address 0x5E4FCB
    uGUISubMenu::Next uGUISubMenu::combine()
    {
        const int fromSlot = mCursorOnPersonal == 1 ? kPersonalSlot : mCursor;           // SLOT: the personal item
        const int withSlot = mCombineOnPersonal == 1 ? kPersonalSlot : mCombineCursor;   // SLOT: the personal item
        if (!subMenu()->isItemGetMenu() && fromSlot == withSlot)
        {
            SC_FXReq(kSoundRefuse);
            return Next::Visibility;
        }
        int id;
        int amount;
        if (mCombineOnPersonal == 1)
        {
            id = items()->GetMainBag()->mPersonal.mId;
            if (id == 0)
            {
                SC_FXReq(kSoundRefuse);
                return Next::Visibility;
            }
            amount = 1;
        }
        else
        {
            id = items()->GetMainBag()->slot(mCombineCursor).mId;
            if (id == 0)
            {
                SC_FXReq(kSoundRefuse);
                return Next::Visibility;
            }
            amount = items()->GetMainBag()->slot(mCombineCursor).mAmount;
        }
        if (executeCombine(id, amount) != 1)
            return Next::Visibility;
        endItemProperty();
        if (subMenu()->mMenuType != 0)
        {
            // 0x5E3787: an item pickup goes on in sub-flow 2.
            changeFlow(5);
            mSubFlow = 2;
            mPickupStep = 7;
            return Next::Visibility;
        }
        mState = kStateBag;
        return Next::Visibility;
    }

    /// Sets which cursors and commands show for mState, and where they are: the bag's cursor (on the personal item's
    /// icon or a slot's icon), the command highlight, the item window's cursor, the partner's bag cursor and the
    /// combine target. Called after each state that returns Visibility. The original's 0x5E510E, which itembox.cpp's
    /// cursor patches of the original jump to as "nothing to do".
    void uGUISubMenu::updateVisibility()
    {
        for (mt::cGUIInstAnimation* command : mpCommands)
            command->setVisible(false);
        setInstActiveEx(mMainBag.mpCursor, false);
        setInstActiveEx(mMainBag.mpCursor2, false);
        setInstActiveEx(mSubBag.mpCursor2, false);

        // The position of the personal item's slot, where a cursor on the personal item goes.
        auto personalPosition = [this] {
            mt::MtVector4 position;
            position.x = mpPersonalIcon->mPositionX + mpPersonal->mPositionX;
            position.y = mpPersonalIcon->mPositionY + mpPersonal->mPositionY;
            position.z = 0.0f;
            position.w = 0.0f;
            return position;
        };
        switch (mState)
        {
        case kStateBag:
            setInstActiveEx(mMainBag.mpCursor, true);
            if (mCursorOnPersonal == 1)
            {
                setCurrentFrameForce(mMainBag.mpCursor, 0.0f);
                const mt::MtVector4 position = personalPosition();
                mMainBag.mpCursor->setPosition(position);
            }
            else
            {
                // SLOT: the cursor's frame 1 is the two-slot size.
                chara::cBaggage* bag = items()->GetMainBag();
                setCurrentFrameForce(mMainBag.mpCursor, static_cast<float>(slotBlock(bag, mCursor) == 2));
                mMainBag.mpCursor->setPosition(slotIcon(mMainBag, mCursor)->position()); // SLOT: the slot's icon
            }
            break;
        case kStateCommands:
            mpCommands[mCommandCursor]->setVisible(true);
            break;
        case kStateItemOpen:
            if (!subMenu()->isItemGetMenu())
                setInstActiveEx(mMainBag.mpCursor, true);
            break;
        case kStateItem:
        {
            if (!subMenu()->isItemGetMenu())
                setInstActiveEx(mMainBag.mpCursor, true);
            // The item window's cursor on its row: 39 px apart in the tall layouts (8, 9), 5 px lower; else 31 px
            // (0xCC1AC8, 0xCBDF0C, 0xCE27FC; the Switch build's msfItemPropBigCursorMoveY, msfItemPropSmallOffsetY,
            // msfItemPropSmallCursorMoveY).
            float y;
            if (mItemPropMode == 8 || mItemPropMode == 9)
                y = static_cast<float>(mItemPropCursor) * 39.0f + mItemPropBaseY + 5.0f;
            else
                y = static_cast<float>(mItemPropCursor) * 31.0f + mItemPropBaseY;
            mpItemCursor->setPositionY(y);
            break;
        }
        case kStatePartnerBag:
        case kStateDivide:
        {
            setInstActiveEx(mMainBag.mpCursor, true);
            setInstActiveEx(mSubBag.mpCursor2, true);
            chara::cBaggage* subBag = items()->GetSubBag();
            if (subBag == nullptr)
            {
                // uGUISubMenu.cpp line 0x1A79: assert(pSubBag != nullptr).
                break;
            }
            setCurrentFrameForce(mSubBag.mpCursor2, static_cast<float>(slotBlock(subBag, mPartnerCursor) == 2));
            mSubBag.mpCursor2->setPosition(slotIcon(mSubBag, mPartnerCursor)->position()); // SLOT: the slot's icon
            break;
        }
        case kStateDropAsk:
        case kStateDrop:
            setInstActiveEx(mMainBag.mpCursor, true);
            break;
        case kStateCombine:
            if (!subMenu()->isItemGetMenu())
                setInstActiveEx(mMainBag.mpCursor, true);
            setInstActiveEx(mMainBag.mpCursor2, true);
            if (mCombineOnPersonal == 1)
            {
                setCurrentFrameForce(mMainBag.mpCursor2, 0.0f);
                const mt::MtVector4 position = personalPosition();
                mMainBag.mpCursor2->setPosition(position);
            }
            else
            {
                chara::cBaggage* bag = items()->GetMainBag();
                setCurrentFrameForce(mMainBag.mpCursor2, static_cast<float>(slotBlock(bag, mCombineCursor) == 2));
                // SLOT: the slot's icon
                mMainBag.mpCursor2->setPosition(slotIcon(mMainBag, mCombineCursor)->position());
            }
            break;
        default:
            break;
        }
    }

    /// Sets the description line for mState (0x5E5571): the item under the cursor or the personal item, the command's
    /// text, or the item window's row. The line is left alone while a message waits for a key, and cleared while a
    /// sub-flow runs.
    void uGUISubMenu::updateDescription()
    {
        if (gui()->Mes_isPadWait())
            return;
        if (mSubFlow != 0)
        {
            gui()->Mes_Done();
            return;
        }
        // An item's name, or nothing for an empty slot.
        auto describeItem = [this](int id) {
            if (id == 0)
                gui()->Mes_Done();
            else
                setDescriptionMessage(kMessageItem, gui()->getItemMessageId(id));
        };
        switch (mState)
        {
        case kStateBag:
        case kStateCombine:
        {
            int slot;
            uint8_t personal;
            if (mState == kStateBag)
            {
                slot = mCursor;
                personal = mCursorOnPersonal;
            }
            else
            {
                slot = mCombineCursor;
                personal = mCombineOnPersonal;
            }
            if (personal == 1)
            {
                if (items()->isSuitCase(true) == 1)
                {
                    setDescriptionMessage(kMessageItem, 0xB4);
                    break;
                }
                describeItem(items()->GetMainBag()->mPersonal.mId);
            }
            else if (personal == 0)
                describeItem(items()->GetMainBag()->slot(slot).mId);
            else
                describeItem(items()->GetMainBag()->mPersonal.mId);
            break;
        }
        case kStateCommands:
            setDescriptionMessage(kMessageStatus, saCommandMessage[mCommandCursor]);
            break;
        case kStateItem:
        {
            const int command = mItemPropCommands[mItemPropCursor];
            if (command == kPropUse && mCursorOnPersonal == 1 && items()->isSuitCase(true) == 1)
            {
                setDescriptionMessage(kMessageStatus, 0x49);
                break;
            }
            setDescriptionMessage(kMessageStatus, saItemPropMessage[command]);
            break;
        }
        case kStatePartnerBag:
        {
            chara::cBaggage* subBag = items()->GetSubBag();
            if (subBag == nullptr)
            {
                // uGUISubMenu.cpp line 0x1B19: assert(pSubBag != nullptr).
                break;
            }
            describeItem(subBag->slot(mPartnerCursor).mId);
            break;
        }
        case kStateDivide:
        case kStateDropAsk:
            break;
        default:
            gui()->Mes_Done();
            break;
        }
    }
}
