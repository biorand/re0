#pragma once

// Files built into dinput8.dll (RCDATA, res/embedded.rc.in): the item box's model archive and its list
// screen's GUI file and textures. mods.cpp serves them as a built-in mod, listed before every mod in
// mods\, so a mod's own copy of a file wins.

namespace enhanced::embedded
{
    struct File
    {
        int id;           // the RCDATA resource id in res/embedded.rc.in
        const char* path; // the game path, as a zip entry name
    };

    constexpr File kFiles[] = {
        {201, "nativePC/arc/game/ia/ia7f/ia7f.arc"},
        {202, "nativePC/id/e_rom/common/gui/sub/other_box.gui"},
        {203, "nativePC/id/e_rom/common/tex/common/dummy/dummy_00_ID.tex"},
        {204, "nativePC/id/e_rom/common/tex/jpn/sub/map/map_00_ID_HQ.tex"},
    };

    /// The built-in mod's name in the mod list and the log.
    constexpr const wchar_t* kModName = L"(built in)";
}
