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
        uint8_t _634[0x1AE0 - 0x634];
        uint32_t mId; ///< +0x1AE0, with the type, its key.
    };
    static_assert(offsetof(cCharaResource, mpModel) == 0x630);
    static_assert(offsetof(cCharaResource, mId) == 0x1AE0);
}
