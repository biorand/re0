// prog\game\config\sGameConfig.cpp

#include "game/config/sGameConfig.h"

namespace game::config
{
    void sGameConfig::inputSaveData(const SaveData& data) { interop::call<0x544FC0, &sGameConfig::inputSaveData>(this, data); }
    void sGameConfig::outputSaveData(SaveData& data) { interop::call<0x545360, &sGameConfig::outputSaveData>(this, data); }
}
