#pragma once
// Item box placements (Box mode): one per typewriter room, room-local position of the box's origin
// (the model's centre at floor level), yaw 0 or pi/2 (turned: the long side along z). The base room's
// record spawns in its variants too. tr04 has none: the full-size box doesn't fit there.
// dm03 has none: no spot passes against a wall; every spot that passes stands free in the middle of the room,
//   across the way from the corridor (entry 0) to the typewriter.
// Chosen with the reachability model in test/BioRand.RE0.Tests/ItemBoxReachabilityTests.cs, which reads this file.
namespace enhanced::itembox_places
{
    struct Place
    {
        char room[5]; // e.g. "bt04"
        float x, y, z;
        bool turned;
        unsigned short savePoint; // the room's typewriter save point (the operand of its save_point)
    };
    constexpr Place kPlaces[] = {
        // bt04: no variants.
        // Moved from (265, 0, 220, turned): x 265 -> 245: the full-size box would run through the desk's west face;
        //   this keeps it against it.
        {"bt04", 245.0f, 0.0f, 220.0f, true, 8},
        // ch05: variants ch17, ch18, ch19.
        // Moved from (640, 0, 130): at full size the old spot crosses the north wall, and moved south to clear the
        //   wall the box blocks the Empty Bottle; now against the hall's west wall, south of the alcove by examine
        //   zone 4.
        {"ch05", 635.0f, 0.0f, 270.0f, false, 6},
        // ch0d: no variants.
        // Moved from (220, 0, 305): at full size the old spot fills the corner where the way from the entrance turns
        //   north to the typewriter, so the characters go round it; now in the south-east corner of the same area,
        //   against the south wall.
        {"ch0d", 400.0f, 0.0f, 440.0f, false, 7},
        // ch0f: no variants.
        // Moved from (190, 0, 100): at full size the old spot crosses the north wall, and moved south to clear the
        //   wall the box keeps the Ink Ribbon (on the shelf behind that wall) out of reach; now in the south-west
        //   corner, against the west and south walls.
        {"ch0f", 75.0f, 0.0f, 320.0f, true, 5},
        // dm05: no variants.
        // Moved from (220, 0, 50): z 50 -> 75: keeps the full-size box against the north wall.
        {"dm05", 220.0f, 0.0f, 75.0f, false, 13},
        // pl01: variants pl1a.
        // Moved from (440, 475, 165, turned): the full-size box doesn't fit the old alcove west of the entrance (60
        //   wide); now in the south-west corner of the upper floor's south hall, against the west and south walls.
        {"pl01", 220.0f, 475.0f, 920.0f, false, 9},
        // pl07: no variants.
        // Moved from (480, 0, 360): z 360 -> 340: keeps the full-size box against the wall south of the corridor.
        {"pl07", 480.0f, 0.0f, 340.0f, false, 10},
        // pl20: no variants.
        // Moved from (50, 0, 450, turned): x 50 -> 70: keeps the full-size box against the west wall.
        {"pl20", 70.0f, 0.0f, 450.0f, true, 11},
        // sh00: variants sh0a, sh29.
        // Moved from (690, 0, 1200, turned): at full size the old spot fills the way along the south wall between the
        //   west door and the south passage, so the characters go round it; now against the east wall of the hall's
        //   south-east corner.
        {"sh00", 1345.0f, 0.0f, 1180.0f, true, 2},
        // sh0b: variants sh22, sh23, sh24.
        // Moved from (230, 0, 1200): z 1200 -> 1215: keeps the full-size box against the south wall.
        {"sh0b", 230.0f, 0.0f, 1215.0f, false, 3},
    };
}
