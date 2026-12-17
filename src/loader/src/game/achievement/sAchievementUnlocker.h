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
        /// Counts the use of item id. The inventory calls it when a recovery item is used.
        /// @address 0x4041E0
        void onUseItem(int id);

        /// The achievement counters (the singleton).
        /// @address 0xDCBF38
        static inline sAchievementUnlocker*& m_instance = interop::ref<sAchievementUnlocker*>(0xDCBF38);
    };
}
