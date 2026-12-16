#pragma once

// prog\game\chara\cCharaResource.cpp

#include "interop/interop.h"
#include "mt/rModel.h"

#include <cstddef>
#include <cstdint>

namespace game::chara
{
    /// A chara's resource: its model and motion lists, bound to a unit by uCharaBase::setCharaResource (sGameChara
    /// keeps them, see sGameChara::mpResourceMap).
    class cCharaResource
    {
    public:
        /// The chara type the resource is for.
        /// @address vtable +0x18
        int getCharaID() { return interop::vcall<0x18, &cCharaResource::getCharaID>(this); }

        uint8_t _00[0x630];
        mt::rModel* mpModel; ///< +0x630
        uint8_t _634[0x1290 - 0x634];
        /// +0x1290, the effect provider (an rEffectProvider; resource data 17, as mpModel is data 5: each data entry
        /// is 0x108 bytes from +0x04, its resource at +0x104). setCharaResource (0x5291A0) gives it to the unit only if
        /// it is loaded then (mState bit 0x1, as rModel's), else the unit's provider stays null.
        mt::rModel* mpEffectProvider;
        uint8_t _1294[0x1AE0 - 0x1294];
        uint32_t mId; ///< +0x1AE0, with the type, its key.
    };
    static_assert(offsetof(cCharaResource, mpModel) == 0x630);
    static_assert(offsetof(cCharaResource, mpEffectProvider) == 0x1290);
    static_assert(offsetof(cCharaResource, mId) == 0x1AE0);
}
