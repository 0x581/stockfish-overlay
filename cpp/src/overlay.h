// Transparent, click-through, always-on-top overlay that only *draws* (port of overlay.py / winflags.py).
//
// Own window only: WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE.
// Rendered with Direct2D into a premultiplied 32-bit DIB and shown via UpdateLayeredWindow.
// It never receives input, never sends input, and is not hidden from screen capture.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX  // keep <windows.h> min/max macros from breaking std::min/std::max
#endif
#include <windows.h>

#include <memory>
#include <string>
#include <vector>

namespace co {

struct Color {
    float r = 1, g = 1, b = 1, a = 1;
};

struct PointF {
    float x = 0, y = 0;
};

// All coordinates are physical pixels relative to the overlay's top-left corner.
struct ArrowShape {
    PointF from, to;
    float width = 8.0f;
    Color color;
};

struct PolyShape {
    std::vector<PointF> pts;
    Color fill;
};

struct TextShape {
    PointF pos;                 // top-left of the text box
    std::wstring text;
    float size = 14.0f;         // pixel height
    Color color{1, 1, 1, 1};
    Color background{0.08f, 0.08f, 0.08f, 0.66f};
};

struct Scene {
    std::vector<PolyShape> polys;   // drawn first
    std::vector<ArrowShape> arrows;
    std::vector<TextShape> texts;   // drawn last
    float opacity = 1.0f;
};

// Colours from overlay.py
inline constexpr Color kGreen{46 / 255.f, 204 / 255.f, 64 / 255.f, 200 / 255.f};
inline constexpr Color kBlue{52 / 255.f, 152 / 255.f, 255 / 255.f, 200 / 255.f};
inline constexpr Color kRed{255 / 255.f, 59 / 255.f, 48 / 255.f, 200 / 255.f};
inline constexpr Color kOrangeTint{255 / 255.f, 140 / 255.f, 0.f, 95 / 255.f};

class Overlay {
public:
    Overlay();
    ~Overlay();
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    bool create(HINSTANCE instance);          // call on the UI thread
    void set_bounds(const RECT& screen_rect); // UI thread; no-op if unchanged
    void set_scene(Scene scene);              // any thread
    void set_visible(bool visible);           // UI thread
    bool visible() const;
    HWND hwnd() const;
    std::wstring error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace co
