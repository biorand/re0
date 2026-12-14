#pragma once

namespace enhanced::debugdraw
{
    enum class Style : unsigned char
    {
        Normal,
        Title,
        Selected,
        Dim,
        Status,
    };

    constexpr int kMaxLines = 24;
    constexpr int kMaxColumns = 64;

    struct Line
    {
        char text[kMaxColumns + 1];
        Style style;
    };

    // Replaces the text drawn over the game. count 0 hides the panel. Any thread.
    void SetLines(const Line* lines, int count);

    // One small status line at the bottom left of the screen, drawn whether or not the panel is
    // shown (co-op state). nullptr or "" hides it. Any thread.
    void SetStatus(const char* text);

    // Hooks the game's Direct3D 9 device (Present, Reset) once it exists. Call each frame from the
    // game thread; returns true once hooked (or once it gave up).
    bool TryInstall();
}
