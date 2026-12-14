#pragma once

namespace enhanced
{
    // Item names by item id (0..180). 180 is the bag's second-slot filler.
    constexpr int kItemNameCount = 181;
    extern const char* const kItemNames[kItemNameCount];

    struct RoomName
    {
        int index; // room index (stage base index + room number)
        const char* name;
    };
    constexpr int kRoomNameCount = 239;
    extern const RoomName kRoomNames[kRoomNameCount];
}
