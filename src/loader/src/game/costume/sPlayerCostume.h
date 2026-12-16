#pragma once

#include "interop/interop.h"

#include <cstdint>

namespace game::costume
{
    class sPlayerCostume
    {
    public:
        struct Costume
        {
            uint8_t mId;
        };

        /// The registered outfit currently selected for this character.
        /// @address 0x546B20
        const Costume* getCurrentCostume(uint32_t charaId) const;

        /// Selects a registered outfit and records it in GameState. Returns false if unavailable.
        /// @address 0x547130
        bool setCostume(uint32_t charaId, uint8_t costume);

        /// @address 0xDCC00C
        static inline sPlayerCostume*& m_instance = interop::ref<sPlayerCostume*>(0xDCC00C);
    };
}
