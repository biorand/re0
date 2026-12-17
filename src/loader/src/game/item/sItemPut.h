#pragma once

// sItemPut: the exe has no path for it; the folder is a guess, next to prog\game\item\rItemAngle.cpp.

#include "game/item/ItemData.h"
#include "interop/interop.h"
#include "mt/MtMatrix.h"
#include "mt/MtVector3.h"

#include <cstdint>

namespace game::scene
{
    class SceneInfo;
}

namespace game::chara
{
    class uItem;

    /// The floor items of the current room.
    class sItemPut
    {
    public:
        /// Whether scene can take another floor item.
        /// @return 0 yes, 1 or 2 the two limits (the inventory's messages 0x43 and 0x44).
        /// @address 0x4DE4A0
        int CheckNumLimit(scene::SceneInfo* scene);

        /// Drops item at pos, turned by rot: creates its uItem and takes a free sArrange node.
        /// @return the unit, or null.
        /// @address 0x4DE500
        uItem* CreateItem(ItemData* item, const mt::MtVector3* pos, const mt::MtVector3* rot);

        /// out = in moved to free area (an index from GetFreeArea): where a dropped item goes.
        /// @address 0x4DE860
        void GetAreaMatrix(mt::MtMatrix* out, const mt::MtMatrix* in, int area);

        /// A free place near the player for item id, or -1.
        /// @address 0x4DEC90
        int GetFreeArea(int id);

        /// The floor items.
        /// @address 0xDCE0A8
        static inline sItemPut*& m_instance = interop::ref<sItemPut*>(0xDCE0A8);
    };
}
