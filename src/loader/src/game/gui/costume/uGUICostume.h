#pragma once

// uGUICostume: the path is a guess (prog\game\gui\costume\uGUICostume.cpp, next to the other GUI units).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The costume change screen the suitcase opens (0x470 bytes; on move line 22).
    /// @address vtable 0xCD9A70
    class uGUICostume
    {
    public:
        static constexpr uint32_t kSize = 0x470;
        static constexpr uint32_t kAlign = 0x10;

        /// The constructor: makes this (the memory operatorNew gave) a uGUICostume and returns it.
        /// @address 0x5A0F10
        uGUICostume* construct();

        /// The class's operator new(size_t, align): MT's allocator for GUI units. Named apart from operator new so
        /// that the wrapper can't be picked up by a new-expression.
        /// @address 0x5A15E0
        static void* operatorNew(uint32_t size, uint32_t align);
    };
}
