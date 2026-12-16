#pragma once

// prog\game\achievement\sAchievementUnlocker.cpp

#include "game/chara/uCharaBase.h"

#include <cstdint>

namespace game::achievement
{
    /// Counts the actions some achievements ask for (the instance is *0xDCBF38).
    class sAchievementUnlocker
    {
    public:
        /// One unique action `action` by `who` (e.g. a zombie's head burst, from uEnemy10::effectBomb).
        /// @address 0x403FE0
        void onUniqueAction(int32_t action, chara::uCharaBase* who, int32_t arg);
        static constexpr uintptr_t kOnUniqueAction = 0x403FE0;
    };
}
