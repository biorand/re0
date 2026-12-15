// The path is a guess (see sGameOver.h).

#include "game/system/sGameOver.h"

namespace game::gui
{
    void sGameOver::initGameOver(chara::uCharaBase* unit, int cause) { interop::call<0x5ADCA0, &sGameOver::initGameOver>(this, unit, cause); }
}
