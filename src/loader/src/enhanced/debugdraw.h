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

    // Simple shapes drawn over the game by a provider (the larger inventory's scroll bar), in
    // back-buffer fractions (0..1). The provider runs in the Present hook each frame and returns how many
    // shapes it wrote (at most max).
    enum class Shape : unsigned char
    {
        Rect,
        TriangleUp,
        TriangleDown,
    };
    struct OverlayShape
    {
        float x0, y0, x1, y1;
        unsigned int color; // 0xAARRGGBB
        Shape shape;
    };
    // Fills shapes (at most max; coordinates 0..1 of the back buffer, which is width x height pixels) and returns
    // how many.
    using OverlayProvider = int (*)(OverlayShape* shapes, int max, int width, int height);
    void SetOverlayProvider(OverlayProvider provider);

    // Hooks the game's Direct3D 9 device (Present, Reset) once it exists. Call each frame from the
    // game thread; returns true once hooked (or once it gave up).
    bool TryInstall();
}
