#pragma once

// prog\game\achievement\sAchievementUnlocker.cpp

#include "interop/interop.h"

#include <cstdint>

namespace game::achievement
{
    /// Counts the actions some achievements ask for.
    class sAchievementUnlocker
    {
    public:
        /// Item id was used (the inventory's recovery items).
        /// @address 0x4041E0
        void onUseItem(int id);

        /// The achievements' counters.
        /// @address 0xDCBF38
        static inline sAchievementUnlocker*& m_instance = interop::ref<sAchievementUnlocker*>(0xDCBF38);
    };
}
