#pragma once

// MtProperty: a named, typed field of an MtObject (MtPropertyList). Only the value getters that sApp's config.ini
// writer (sApp::saveItem, 0x756A40) uses are wrapped; their names are ours (the Switch build's symbols don't match
// them).

#include "interop/interop.h"

#include <cstddef>
#include <cstdint>

namespace mt
{
    /// A property: name +0x00, type and flags +0x04, owner +0x08, field or getter +0x0C.
    class MtProperty
    {
    public:
        /// The value as a bool (sApp::saveItem writes ON or OFF with it). Our name.
        /// @address 0x6FBD60
        bool getBool() const;

        /// The value as a double, read through the property's getter if it has one (saveItem writes "%f"). Our name.
        /// @address 0x6FD2C0
        double getF64() const;

        /// The value as an integer, converted from the property's type (saveItem writes "%d", or looks the value up
        /// in an item's names). Our name.
        /// @address 0x6FD420
        int32_t getS32() const;

        uint8_t _00[0x38];
    };
    static_assert(sizeof(MtProperty) == 0x38);
}
