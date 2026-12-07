// 2D canvas for the port's own menus: Direct2D + DirectWrite drawing into a WIC bitmap (software), so the same code
// renders the in-game overlay (the bitmap is copied into a D3D9 texture) and the offline previews (saved as PNG).
#pragma once

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace menuui {

struct Pt { float x, y; };
struct Box {
    float x = 0, y = 0, w = 0, h = 0;
    bool hit(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// 0xRRGGBB plus alpha 0..1
inline D2D1_COLOR_F rgb(uint32_t c, float a = 1.0f)
{
    return D2D1::ColorF(((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, a);
}

enum Align { Left = 0, Center = 1, Right = 2 };
enum Family { Sans = 0, Digits = 1 }; // Noto Sans SC (the game's Chinese face) / Bahnschrift (numbers, Latin)

class Canvas {
public:
    ~Canvas();
    bool init(int w, int h); // (re)creates the bitmap when the size changes
    int width() const { return w_; }
    int height() const { return h_; }
    float u() const { return u_; } // layout unit: 1 at 1080 lines
    void set_unit(float u) { u_ = u; } // a small canvas (the pointer) drawn at another canvas's scale

    void begin();
    void end();
    void clear(D2D1_COLOR_F c);

    // background: a BGRA frame (any size), blurred and scaled to cover the canvas
    void set_backdrop(const uint8_t *bgra, int w, int h, int stride, int blur_radius);
    void draw_backdrop(float opacity = 1.0f);
    // a sharp copy of a frame (previews draw the game's own picture under a page), drawn to cover the canvas
    void set_image(const uint8_t *bgra, int w, int h, int stride);
    void draw_image(float opacity = 1.0f);
    // drawing limited to a rectangle until pop_clip
    void push_clip(float x, float y, float w, float h);
    void pop_clip();

    // shapes (canvas pixels)
    void fill_rect(float x, float y, float w, float h, D2D1_COLOR_F c);
    void fill_poly(const std::vector<Pt> &p, D2D1_COLOR_F c);
    void fill_poly_hgrad(const std::vector<Pt> &p, float x0, float x1, D2D1_COLOR_F c0, D2D1_COLOR_F c1);
    void fill_poly_vgrad(const std::vector<Pt> &p, float y0, float y1, D2D1_COLOR_F c0, D2D1_COLOR_F c1);
    void stroke_poly(const std::vector<Pt> &p, D2D1_COLOR_F c, float width, bool closed = true);
    void stroke_poly_vgrad(const std::vector<Pt> &p, float y0, float y1, D2D1_COLOR_F c0, D2D1_COLOR_F c1, float width);
    void rect_hgrad(float x, float y, float w, float h, D2D1_COLOR_F l, D2D1_COLOR_F r);
    void rect_vgrad(float x, float y, float w, float h, D2D1_COLOR_F t, D2D1_COLOR_F b);
    void line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float width);
    void bezier(Pt a, Pt c, Pt b, D2D1_COLOR_F col, float width); // quadratic
    void round_rect(float x, float y, float w, float h, float r, D2D1_COLOR_F fill, D2D1_COLOR_F stroke, float sw);
    void ellipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F fill, D2D1_COLOR_F stroke, float sw);

    // text; px = font size in canvas pixels, weight 100..900. Returns the drawn width.
    float text(const std::wstring &s, float x, float y, float px, int weight, D2D1_COLOR_F c, Align a = Left,
               Family f = Sans);
    float text_shadow(const std::wstring &s, float x, float y, float px, int weight, D2D1_COLOR_F c, Align a = Left,
                      Family f = Sans, float alpha = 0.55f);
    float text_width(const std::wstring &s, float px, int weight, Family f = Sans);
    float line_height(float px, int weight, Family f = Sans); // DirectWrite's line box for this face and size
    // text centred vertically on yc (the line box's middle)
    float text_mid(const std::wstring &s, float x, float yc, float px, int weight, D2D1_COLOR_F c, Align a = Left,
                   Family f = Sans);
    // wrapped paragraph inside width w; returns the height used
    float paragraph(const std::wstring &s, float x, float y, float w, float px, int weight, D2D1_COLOR_F c,
                    float line_gap = 1.45f);
    // the height paragraph() would use, without drawing
    float paragraph_height(const std::wstring &s, float w, float px, int weight, float line_gap = 1.45f);

    // shapes used across pages
    static std::vector<Pt> chamfer(float x, float y, float w, float h, float tl, float tr, float br, float bl);
    static std::vector<Pt> slant(float x, float y, float w, float h, float skew); // parallelogram leaning right

    bool save_png(const std::wstring &path);
    // the finished picture (premultiplied BGRA); valid until the next begin()
    bool read_pixels(std::vector<uint8_t> &out, int &stride);

private:
    ID2D1Factory *factory_ = nullptr;
    IDWriteFactory *dwrite_ = nullptr;
    IWICImagingFactory *wic_ = nullptr;
    IWICBitmap *bitmap_ = nullptr;
    ID2D1RenderTarget *rt_ = nullptr;
    ID2D1SolidColorBrush *brush_ = nullptr;
    ID2D1Bitmap *backdrop_ = nullptr;
    ID2D1Bitmap *image_ = nullptr;
    int w_ = 0, h_ = 0;
    float u_ = 1;
    std::map<std::tuple<int, int, int>, IDWriteTextFormat *> formats_;

    IDWriteTextFormat *format(float px, int weight, Family f);
    ID2D1PathGeometry *path(const std::vector<Pt> &p, bool closed);
    void release_target();
};

} // namespace menuui
