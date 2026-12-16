#pragma once

#include "interop/interop.h"
#include "mt/cGUIInstance.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    class uGUIMapCommon
    {
    public:
        uint8_t _00[0x128C];
        mt::cGUIInstNull* mpRebecca;
        mt::cGUIInstNull* mpBilly;
    };
    static_assert(offsetof(uGUIMapCommon, mpRebecca) == 0x128C);

    class uMapManager
    {
    public:
        struct Floor
        {
            uint8_t _00[0x10];
            float mOriginX;
            float mOriginY;
        };

        static constexpr int kStages = 6;
        static constexpr int kFloors = 12;

        /// Floor origins used by uGUIMapCommon::onChangeFloor at 0x5B7478.
        /// @address 0xD9E1D8
        static inline const auto& sFloors = interop::ref<const Floor* const[kStages][kFloors]>(0xD9E1D8);

        /// Gets the room image's offset on this stage and floor.
        /// @address 0x5BB8C0
        void getRoomOffset(uint16_t stage, int floor, int room, float* x, float* y);

        /// Applies the original adjustments for special rooms to the marker's map coordinates.
        /// @address 0x5BD390
        void setPlayerItemHosei(int stage, int floor, int room, float* x, float* y);

        uint8_t _00[0x30];
        int32_t mState;             ///< +0x30, 5 is the open map.
        uint8_t _34[0x44 - 0x34];
        int32_t mStage;             ///< +0x44, the stage displayed now.
        int32_t mFloor;             ///< +0x48, the floor displayed now.
        uint8_t _4C;
        uint8_t mRotatedAxes;       ///< +0x4D, bit 1 rotates the partner's axes on pivoted maps.
        uint8_t _4E[0x94 - 0x4E];
        uGUIMapCommon* mpCommon;    ///< +0x94, owns the two player markers.
    };
    static_assert(offsetof(uMapManager, mStage) == 0x44);
    static_assert(offsetof(uMapManager, mRotatedAxes) == 0x4D);
    static_assert(offsetof(uMapManager, mpCommon) == 0x94);
}
