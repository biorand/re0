#pragma once

// prog\game\gui\costume\uGUICostume.cpp: the path is a guess, after the other GUI units in gui\.

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace game::gui
{
    /// The costume change screen the suitcase opens. The inventory adds it to move line 22 (sGameUnit::addBottom).
    /// @address vtable 0xCD9A70
    class uGUICostume
    {
    public:
        /// The size of the object (0x470 bytes), for operatorNew.
        static constexpr uint32_t kSize = 0x470;
        /// The alignment of the object, for operatorNew.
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
