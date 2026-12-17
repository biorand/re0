#pragma once

// prog\game\chara\sGameChara.cpp

#include "interop/interop.h"

#include <cstdint>

namespace game::chara
{
    /// Creates, binds and deletes the character units and keeps their resources.
    class sGameChara
    {
    public:
        /// Loads every registered chara resource (preLoad) and tells whether all of them are: the inventory polls it
        /// before it drops an item (preLoadItemModel registers the item's model). Our name: the symbol list's match
        /// (isExistPlayerLoadError(CharaID::Type*)) is wrong, this takes no argument; the Switch build calls it load.
        /// @address 0x520240
        bool isLoadEnd();

        /// The character units: game::utility::cGameSystem<sGameChara>::m_instance.
        /// @address 0xDCC0D0
        static inline sGameChara*& m_instance = interop::ref<sGameChara*>(0xDCC0D0);
    };
}
