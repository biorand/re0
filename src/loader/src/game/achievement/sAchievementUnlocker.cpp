// prog\game\achievement\sAchievementUnlocker.cpp

#include "game/achievement/sAchievementUnlocker.h"

namespace game::achievement
{
    void sAchievementUnlocker::onUseItem(int id) { interop::call<0x4041E0, &sAchievementUnlocker::onUseItem>(this, id); }
}
