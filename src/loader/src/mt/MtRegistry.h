#pragma once

// mt\system\MtRegistry.cpp

#include "interop/interop.h"

namespace mt
{
    /// An ini file the game reads and writes key by key (GetPrivateProfileStringA, WritePrivateProfileStringA).
    class MtRegistry
    {
    public:
        /// config.ini's path (%LOCALAPPDATA%\CAPCOM\RESIDENT EVIL 0 HD REMASTER\config.ini), kept at +0x04 of the
        /// config.ini MtRegistry at 0xDC1FA0 (sApp's items are read and written through it). Our name.
        /// @address 0xDC1FA4
        static inline const char& mConfigPath = interop::ref<const char>(0xDC1FA4);
    };
}