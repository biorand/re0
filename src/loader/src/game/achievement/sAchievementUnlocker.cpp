// prog\game\achievement\sAchievementUnlocker.cpp

#include "game/achievement/sAchievementUnlocker.h"

#include "interop/interop.h"

namespace game::achievement
{
    void sAchievementUnlocker::onUniqueAction(int32_t action, chara::uCharaBase* who, int32_t arg) { interop::call<0x403FE0, &sAchievementUnlocker::onUniqueAction>(this, action, who, arg); }
}
