#pragma once

// uItem: the exe has no path for it; the folder is a guess, next to prog\game\item\rItemAngle.cpp.

#include "game/chara/uCharaBase.h"
#include "game/item/sItemPut.h"

#include <cstddef>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof" // a subclass isn't standard-layout; the offsets are the exe's
#endif

namespace game::chara
{
    /// A floor item (chara type 0x71, 0x78 for a script's item). Its vtable +0x90 (0x4E0180) fills its sItemPut
    /// data from the sArrange record, +0x94 (0x4E01E0) writes it back.
    /// @address vtable 0xCC7CE0
    class uItem : public uCharaBase
    {
    public:
        sItemPut::Item* mpItem; ///< +0x67A0

        /// uItem's vtable: what a unit's first word is.
        static constexpr uintptr_t kVtable = 0xCC7CE0;
    };
    static_assert(offsetof(uItem, mpItem) == 0x67A0);
}

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
