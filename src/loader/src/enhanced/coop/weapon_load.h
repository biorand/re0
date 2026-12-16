#pragma once

// Co-op: a weapon worn from the network waits for its resource, as the inventory's does (no game code here;
// coop_game_test).
//
// equipWeapon (0x50D870) makes the weapon in the hand with sGameChara::create(0x74, weapon), which binds the weapon's
// chara resource to the new unit once, as it is at that moment (charLoad 0x51F570 -> setCharaResource 0x5291A0): a
// resource data that isn't loaded yet (mState bit 0x1) stays null in the unit for good. The molotov's flame is effect 6
// of the bottle unit's effect provider (resource data 17, cCharaResource +0x1290), lit by equipFireBottle (0x50D6E0)
// inside equipWeapon; with a null provider it spawns nothing and the game doesn't try again (only on a relight after a
// throw 0x504462, a hit, resetPlayerState or a demo). The weapon's model file is usually loaded anyway (the floor and
// inventory item models read it), so the bottle shows, unlit.
//
// The inventory loads first: sSubMenu::move preLoads both players' new weapons (sGameChara::preLoad 0x5203D0, at
// 0x5D8686 / 0x5D86D2), polls sGameChara::isLoadEnd (0x520240, at 0x5D8955: it asks for every registered resource and
// says whether all are loaded) and only then equips them (applyPlayerStatus 0x5D7720). preLoad alone only registers the
// resource (the 15 Dec attempt stopped there: the entry appeared but nothing ever loaded its provider). A weapon worn
// from the network (the puppet, the spectated player, the swap) or by a test action did neither, so its effects
// were missing on that PC: the lit molotov, and (uBullet::setBulletParam 0x535142 copies the weapon unit's provider)
// whatever a projectile spawns from it.
//
// So such a wear goes the inventory's way: Start (after preLoad), then Tick every frame with isLoadEnd until it says
// loaded, and equip then. kMaxFrames bounds the wait (a resource that never loads, as a missing file): the weapon is
// worn anyway, as before.
//
// The weapon's motions come with it too: equipWeapon sets the player's weapon motion lists (uModel +0xEF4 banks 2 and 3,
// setPlayerWeaponMotionList 0x517360), which it only looks up (sResource +0x30 with flag 0x80: no load) and sets null
// when they aren't loaded; the player then can't play its weapon's walk (the bot's SMG before the load came first:
// Open items day, the SMG walk).
//
// The test wear (CoopTest 41) equips as the inventory's Equip does: the item's slot in the bag (BagSlotOf) becomes the
// equipped one (cBaggage::EquipWeapon 0x4DB2F0), so the bag and the hand agree.

#include <cstdint>

namespace enhanced::coop
{
    // The bag's grid (cBaggage +0x04, then the personal slot); the second half of a two-slot item holds kBagFiller.
    constexpr int kBagGridSlots = 6;
    constexpr int32_t kBagFiller = 180;

    // The first grid slot holding item, or -1 (none, or item is empty or the filler).
    inline int BagSlotOf(const int32_t (&ids)[kBagGridSlots], int32_t item)
    {
        if (item <= 0 || item == kBagFiller)
            return -1;
        for (int i = 0; i < kBagGridSlots; i++)
            if (ids[i] == item)
                return i;
        return -1;
    }

    class WeaponLoad
    {
    public:
        static constexpr uint32_t kNone = 0xFFFFFFFF;
        static constexpr uint32_t kMaxFrames = 300; // 5 s at 60 fps

        enum class Step
        {
            Idle,    // nothing waits
            Wait,    // still loading
            Wear,    // loaded: wear it now
            WearLate // gave up waiting: wear it anyway
        };

        // A new weapon to wear (preLoad called for it), replacing any that waits.
        void Start(uint32_t weapon)
        {
            m_weapon = weapon;
            m_frames = 0;
        }
        void Cancel() { m_weapon = kNone; }
        bool Waiting() const { return m_weapon != kNone; }
        uint32_t Weapon() const { return m_weapon; }

        // One frame: loaded is isLoadEnd's answer (asked only while a weapon waits: pass a callable). On Wear or WearLate,
        // weapon is the one to wear and frames how long it waited; the wait is over.
        template <typename LoadedFn> Step Tick(LoadedFn loaded, uint32_t& weapon, uint32_t& frames)
        {
            if (m_weapon == kNone)
                return Step::Idle;
            bool done = loaded();
            if (!done && ++m_frames < kMaxFrames)
                return Step::Wait;
            weapon = m_weapon;
            frames = m_frames;
            m_weapon = kNone;
            return done ? Step::Wear : Step::WearLate;
        }

    private:
        uint32_t m_weapon = kNone;
        uint32_t m_frames = 0;
    };
}
