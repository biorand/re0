#pragma once

// aTitle: the exe has no path for it; the folder is a guess.

#include "interop/interop.h"
#include "mt/MtDTI.h"

#include <cstdint>

namespace game::area
{
    /// The title screen's area.
    /// @address vtable 0xCB5DA0
    class aTitle
    {
    public:
        /// Its vtable: an area's first word.
        static constexpr uintptr_t kVtable = 0xCB5DA0;

        /// Its type, to change to it (mt::sArea::jump).
        /// @address 0xDCC140
        static inline mt::MtDTI& DTI = interop::ref<mt::MtDTI>(0xDCC140);
    };
}
