#pragma once

// prog\game\chara\sWeapon.cpp: the path is a guess, next to the other game::chara classes. The weapons' shared
// functions (bullets, hit checks, sounds); only the sound request is used here.

#include <cstdint>

namespace game::chara
{
    /// The weapons.
    class sWeapon
    {
    public:
        /// The weapon sound request: __thiscall (uCharaBase* unit, u32 se, float), `ret 0xC`, se 0x1E00..0x290C.
        /// The fire routines call it (cPlayerThink::thinkMotWAttackHandGun / SMG / Knife / Bullet, attackCheck,
        /// thinkMotWMchange: 8 call sites), so it runs wherever they run. The symbol list puts the name
        /// sWeapon::weaponSERequest(uCharaBase*, unsigned int, float) on 0x531C50, the sound table lookup this one
        /// calls (one argument); the signature is this function's.
        /// @address 0x532BB0
        static constexpr uintptr_t kWeaponSeRequest = 0x532BB0;
    };
}
