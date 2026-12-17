#pragma once

// prog\game\config\sGameConfig.cpp (the symbols' game::config::sGameConfig).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::config
{
    /// The options saved in data0.bin's system data (control type, vibration, volumes, subtitles, brightness...):
    /// inputSaveData (0x544FC0) sets them from the save file (cSaveManager::applySystemData), outputSaveData (0x545360)
    /// copies them out for a save and for the Options' compare on closing (uOptionManager::start).
    class sGameConfig
    {
    public:
        /// The options as the save file's system data holds them (its first 0x40 bytes; outputSaveData copies
        /// +0x20..+0x48 and +0x54..+0x5C here, all dwords).
        struct SaveData
        {
            uint32_t mWords[16];
        };

        /// Sets the options from the save file's (the control type through setControlType, the volumes, ...).
        /// @address 0x544FC0
        void inputSaveData(const SaveData& data);

        /// Copies the options out (for a save, and for the Options' compare: uOptionManager::start 0x5CC3B2).
        /// @address 0x545360
        void outputSaveData(SaveData& data);

        uint8_t _00[0x34];
        /// +0x34, the gamepad control type (0..4), set by setControlType (0x5453F0), which also gives it to both
        /// players' controls (sGamePad::setControlType).
        uint32_t mControlType;

        /// The options.
        /// @address 0xDCC06C
        static inline sGameConfig*& m_instance = interop::ref<sGameConfig*>(0xDCC06C);
    };
    static_assert(offsetof(sGameConfig, mControlType) == 0x34);
    static_assert(sizeof(sGameConfig::SaveData) == 0x40);
}
