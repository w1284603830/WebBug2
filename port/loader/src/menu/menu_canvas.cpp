// See menu_canvas.h.
#include "menu_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace menuui {

template <class T> static void release(T *&p)
{
    if (p) { p->Release(); p = nullptr; }
}

Canvas::~Canvas()
{
    release_target();
    for (auto &kv : formats_)
        if (kv.second) kv.second->Release();
    formats_.clear();
    release(wic_);
    release(dwrite_);
    release(factory_);
}

void Canvas::release_target()
{
    release(image_);
    release(backdrop_);
    release(brush_);
    release(rt_);
    release(bitmap_);
}

bool Canvas::init(int w, int h)
{
    if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &factory_))) return false;
    if (!dwrite_ && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                               reinterpret_cast<IUnknown **>(&dwrite_))))
        return false;
    if (!wic_ && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(&wic_))))
        return false;
    if (rt_ && w == w_ && h == h_) return true;
    release_target();
    w_ = w; h_ = h;
    u_ = h / 1080.0f;
    if (FAILED(wic_->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap_))) return false;
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(factory_->CreateWicBitmapRenderTarget(bitmap_, p, &rt_))) return false;
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->CreateSolidColorBrush(rgb(0xffffff), &brush_);
    return true;
}

void Canvas::begin() { rt_->BeginDraw(); rt_->SetTransform(D2D1::Matrix3x2F::Identity()); }
void Canvas::end() { rt_->EndDraw(); }
void Canvas::clear(D2D1_COLOR_F c) { rt_->Clear(c); }

// ---------------------------------------------------------------- backdrop
// Box blur on a quarter-size copy (three passes come close to a Gaussian); D2D scales it back up with linear filtering.
static void box_blur(std::vector<float> &img, int w, int h, int r)
{
    std::vector<float> tmp(img.size());
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++)
            for (int c = 0; c < 3; c++) {
                float acc = 0;
                int n = 0;
                for (int x = -r; x <= r; x++) { int xx = std::clamp(x, 0, w - 1); acc += img[(y * w + xx) * 3 + c]; n++; }
                for (int x = 0; x < w; x++) {
                    tmp[(y * w + x) * 3 + c] = acc / n;
                    int xo = std::clamp(x - r, 0, w - 1), xi = std::clamp(x + r + 1, 0, w - 1);
                    acc += img[(y * w + xi) * 3 + c] - img[(y * w + xo) * 3 + c];
                }
            }
        for (int x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) {
                float acc = 0;
                int n = 0;
                for (int y = -r; y <= r; y++) { int yy = std::clamp(y, 0, h - 1); acc += tmp[(yy * w + x) * 3 + c]; n++; }
                for (int y = 0; y < h; y++) {
                    img[(y * w + x) * 3 + c] = acc / n;
                    int yo = std::clamp(y - r, 0, h - 1), yi = std::clamp(y + r + 1, 0, h - 1);
                    acc += tmp[(yi * w + x) * 3 + c] - tmp[(yo * w + x) * 3 + c];
                }
            }
    }
}

void Canvas::set_backdrop(const uint8_t *bgra, int w, int h, int stride, int blur_radius)
{
    release(backdrop_);
    if (!bgra || w <= 0 || h <= 0) return;
    const int k = 4;
    int sw = std::max(1, w / k), sh = std::max(1, h / k);
    std::vector<float> img(sw * sh * 3);
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < sw; x++) {
            float a[3] = {0, 0, 0};
            for (int j = 0; j < k; j++)
                for (int i = 0; i < k; i++) {
                    const uint8_t *p = bgra + (size_t)(y * k + j) * stride + (size_t)(x * k + i) * 4;
                    a[0] += p[0]; a[1] += p[1]; a[2] += p[2];
                }
            for (int c = 0; c < 3; c++) img[(y * sw + x) * 3 + c] = a[c] / (k * k);
        }
    if (blur_radius > 0) box_blur(img, sw, sh, std::max(1, blur_radius / k));
    std::vector<uint8_t> out(sw * sh * 4);
    for (int i = 0; i < sw * sh; i++) {
        for (int c = 0; c < 3; c++) out[i * 4 + c] = (uint8_t)std::clamp(img[i * 3 + c] + 0.5f, 0.0f, 255.0f);
        out[i * 4 + 3] = 255;
    }
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    rt_->CreateBitmap(D2D1::SizeU(sw, sh), out.data(), sw * 4, bp, &backdrop_);
}

void Canvas::draw_backdrop(float opacity)
{
    if (!backdrop_) return;
    D2D1_SIZE_F s = backdrop_->GetSize();
    // cover: keep the frame's aspect, crop what does not fit
    float sc = std::max(w_ / s.width, h_ / s.height);
    float dw = s.width * sc, dh = s.height * sc;
    D2D1_RECT_F r = D2D1::RectF((w_ - dw) / 2, (h_ - dh) / 2, (w_ + dw) / 2, (h_ + dh) / 2);
    rt_->DrawBitmap(backdrop_, r, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

void Canvas::set_image(const uint8_t *bgra, int w, int h, int stride)
{
    release(image_);
    if (!bgra || w <= 0 || h <= 0 || !rt_) return;
    std::vector<uint8_t> out((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t *p = bgra + (size_t)y * stride + (size_t)x * 4;
            uint8_t *q = &out[((size_t)y * w + x) * 4];
            q[0] = p[0]; q[1] = p[1]; q[2] = p[2]; q[3] = 255;
        }
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    rt_->CreateBitmap(D2D1::SizeU(w, h), out.data(), w * 4, bp, &image_);
}

void Canvas::draw_image(float opacity)
{
    if (!image_) return;
    D2D1_SIZE_F s = image_->GetSize();
    float sc = std::max(w_ / s.width, h_ / s.height);
    float dw = s.width * sc, dh = s.height * sc;
    D2D1_RECT_F r = D2D1::RectF((w_ - dw) / 2, (h_ - dh) / 2, (w_ + dw) / 2, (h_ + dh) / 2);
    rt_->DrawBitmap(image_, r, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

void Canvas::push_clip(float x, float y, float w, float h)
{
    rt_->PushAxisAlignedClip(D2D1::RectF(x, y, x + w, y + h), D2D1_ANTIALIAS_MODE_ALIASED);
}

void Canvas::pop_clip() { rt_->PopAxisAlignedClip(); }

// ---------------------------------------------------------------- shapes
ID2D1PathGeometry *Canvas::path(const std::vector<Pt> &p, bool closed)
{
    ID2D1PathGeometry *g = nullptr;
    if (p.size() < 2 || FAILED(factory_->CreatePathGeometry(&g))) return nullptr;
    ID2D1GeometrySink *s = nullptr;
    g->Open(&s);
    s->BeginFigure(D2D1::Point2F(p[0].x, p[0].y), closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    for (size_t i = 1; i < p.size(); i++) s->AddLine(D2D1::Point2F(p[i].x, p[i].y));
    s->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    s->Close();
    s->Release();
    return g;
}

void Canvas::fill_rect(float x, float y, float w, float h, D2D1_COLOR_F c)
{
    brush_->SetColor(c);
    rt_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), brush_);
}

void Canvas::fill_poly(const std::vector<Pt> &p, D2D1_COLOR_F c)
{
    if (ID2D1PathGeometry *g = path(p, true)) {
        brush_->SetColor(c);
        rt_->FillGeometry(g, brush_);
        g->Release();
    }
}

static ID2D1LinearGradientBrush *lin(ID2D1RenderTarget *rt, float x0, float y0, float x1, float y1, D2D1_COLOR_F c0,
                                     D2D1_COLOR_F c1)
{
    D2D1_GRADIENT_STOP st[2] = {{0, c0}, {1, c1}};
    ID2D1GradientStopCollection *sc = nullptr;
    rt->CreateGradientStopCollection(st, 2, &sc);
    ID2D1LinearGradientBrush *b = nullptr;
    rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1)),
                                  sc, &b);
    sc->Release();
    return b;
}

void Canvas::fill_poly_hgrad(const std::vector<Pt> &p, float x0, float x1, D2D1_COLOR_F c0, D2D1_COLOR_F c1)
{
    if (ID2D1PathGeometry *g = path(p, true)) {
        ID2D1LinearGradientBrush *b = lin(rt_, x0, 0, x1, 0, c0, c1);
        rt_->FillGeometry(g, b);
        b->Release();
        g->Release();
    }
}

void Canvas::fill_poly_vgrad(const std::vector<Pt> &p, float y0, float y1, D2D1_COLOR_F c0, D2D1_COLOR_F c1)
{
    if (ID2D1PathGeometry *g = path(p, true)) {
        ID2D1LinearGradientBrush *b = lin(rt_, 0, y0, 0, y1, c0, c1);
        rt_->FillGeometry(g, b);
        b->Release();
        g->Release();
    }
}

void Canvas::stroke_poly(const std::vector<Pt> &p, D2D1_COLOR_F c, float width, bool closed)
{
    if (ID2D1PathGeometry *g = path(p, closed)) {
        brush_->SetColor(c);
        rt_->DrawGeometry(g, brush_, width);
        g->Release();
    }
}

void Canvas::stroke_poly_vgrad(const std::vector<Pt> &p, float y0, float y1, D2D1_COLOR_F c0, D2D1_COLOR_F c1,
                               float width)
{
    if (ID2D1PathGeometry *g = path(p, true)) {
        ID2D1LinearGradientBrush *b = lin(rt_, 0, y0, 0, y1, c0, c1);
        rt_->DrawGeometry(g, b, width);
        b->Release();
        g->Release();
    }
}

void Canvas::rect_hgrad(float x, float y, float w, float h, D2D1_COLOR_F l, D2D1_COLOR_F r)
{
    ID2D1LinearGradientBrush *b = lin(rt_, x, 0, x + w, 0, l, r);
    rt_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), b);
    b->Release();
}

void Canvas::rect_vgrad(float x, float y, float w, float h, D2D1_COLOR_F t, D2D1_COLOR_F bt)
{
    ID2D1LinearGradientBrush *b = lin(rt_, 0, y, 0, y + h, t, bt);
    rt_->FillRectangle(D2D1::RectF(x, y, x + w, y + h), b);
    b->Release();
}

void Canvas::line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float width)
{
    brush_->SetColor(c);
    rt_->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush_, width);
}

void Canvas::bezier(Pt a, Pt c, Pt b, D2D1_COLOR_F col, float width)
{
    ID2D1PathGeometry *g = nullptr;
    if (FAILED(factory_->CreatePathGeometry(&g))) return;
    ID2D1GeometrySink *s = nullptr;
    g->Open(&s);
    s->BeginFigure(D2D1::Point2F(a.x, a.y), D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(c.x, c.y), D2D1::Point2F(b.x, b.y)));
    s->EndFigure(D2D1_FIGURE_END_OPEN);
    s->Close();
    s->Release();
    brush_->SetColor(col);
    rt_->DrawGeometry(g, brush_, width);
    g->Release();
}

void Canvas::round_rect(float x, float y, float w, float h, float r, D2D1_COLOR_F fill, D2D1_COLOR_F stroke, float sw)
{
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r);
    if (fill.a > 0) { brush_->SetColor(fill); rt_->FillRoundedRectangle(rr, brush_); }
    if (stroke.a > 0 && sw > 0) { brush_->SetColor(stroke); rt_->DrawRoundedRectangle(rr, brush_, sw); }
}

void Canvas::ellipse(float cx, float cy, float rx, float ry, D2D1_COLOR_F fill, D2D1_COLOR_F stroke, float sw)
{
    D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry);
    if (fill.a > 0) { brush_->SetColor(fill); rt_->FillEllipse(e, brush_); }
    if (stroke.a > 0 && sw > 0) { brush_->SetColor(stroke); rt_->DrawEllipse(e, brush_, sw); }
}

std::vector<Pt> Canvas::chamfer(float x, float y, float w, float h, float tl, float tr, float br, float bl)
{
    std::vector<Pt> p;
    p.push_back({x + tl, y});
    p.push_back({x + w - tr, y});
    if (tr > 0) p.push_back({x + w, y + tr});
    p.push_back({x + w, y + h - br});
    if (br > 0) p.push_back({x + w - br, y + h});
    p.push_back({x + bl, y + h});
    if (bl > 0) p.push_back({x, y + h - bl});
    p.push_back({x, y + tl});
    return p;
}

std::vector<Pt> Canvas::slant(float x, float y, float w, float h, float skew)
{
    return {{x + skew, y}, {x + w + skew, y}, {x + w, y + h}, {x, y + h}};
}

// ---------------------------------------------------------------- text
IDWriteTextFormat *Canvas::format(float px, int weight, Family f)
{
    int key_px = (int)std::lround(px * 4);
    auto key = std::make_tuple(key_px, weight, (int)f);
    auto it = formats_.find(key);
    if (it != formats_.end()) return it->second;
    IDWriteTextFormat *tf = nullptr;
    const wchar_t *family = f == Digits ? L"Bahnschrift" : L"Noto Sans SC";
    if (FAILED(dwrite_->CreateTextFormat(family, nullptr, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, px, L"zh-cn", &tf))) {
        // Noto Sans SC is installed with the port's fonts on most machines; fall back to Microsoft YaHei
        dwrite_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, px, L"zh-cn", &tf);
    }
    if (tf) tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    formats_[key] = tf;
    return tf;
}

float Canvas::text_width(const std::wstring &s, float px, int weight, Family f)
{
    IDWriteTextFormat *tf = format(px, weight, f);
    IDWriteTextLayout *l = nullptr;
    if (!tf || FAILED(dwrite_->CreateTextLayout(s.c_str(), (UINT32)s.size(), tf, 10000, 1000, &l))) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.widthIncludingTrailingWhitespace;
}

float Canvas::line_height(float px, int weight, Family f)
{
    IDWriteTextFormat *tf = format(px, weight, f);
    IDWriteTextLayout *l = nullptr;
    if (!tf || FAILED(dwrite_->CreateTextLayout(L"\x56fdHg", 3, tf, 10000, 1000, &l))) return px * 1.4f;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.height;
}

float Canvas::text_mid(const std::wstring &s, float x, float yc, float px, int weight, D2D1_COLOR_F c, Align a,
                       Family f)
{
    return text(s, x, yc - line_height(px, weight, f) / 2, px, weight, c, a, f);
}

// y is the top of the line box (DirectWrite's layout box), as for HTML text
float Canvas::text(const std::wstring &s, float x, float y, float px, int weight, D2D1_COLOR_F c, Align a, Family f)
{
    IDWriteTextFormat *tf = format(px, weight, f);
    IDWriteTextLayout *l = nullptr;
    if (!tf || FAILED(dwrite_->CreateTextLayout(s.c_str(), (UINT32)s.size(), tf, 10000, 1000, &l))) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    float w = m.widthIncludingTrailingWhitespace;
    float ox = a == Center ? x - w / 2 : a == Right ? x - w : x;
    brush_->SetColor(c);
    rt_->DrawTextLayout(D2D1::Point2F(ox, y), l, brush_, D2D1_DRAW_TEXT_OPTIONS_NONE);
    l->Release();
    return w;
}

float Canvas::text_shadow(const std::wstring &s, float x, float y, float px, int weight, D2D1_COLOR_F c, Align a,
                          Family f, float alpha)
{
    float o = std::max(1.0f, px / 22.0f);
    text(s, x + o, y + o * 1.4f, px, weight, D2D1::ColorF(0, 0, 0, alpha * c.a), a, f);
    return text(s, x, y, px, weight, c, a, f);
}

float Canvas::paragraph(const std::wstring &s, float x, float y, float w, float px, int weight, D2D1_COLOR_F c,
                        float line_gap)
{
    IDWriteTextFormat *base = format(px, weight, Sans);
    if (!base) return 0;
    IDWriteTextLayout *l = nullptr;
    if (FAILED(dwrite_->CreateTextLayout(s.c_str(), (UINT32)s.size(), base, w, 10000, &l))) return 0;
    l->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    l->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, px * line_gap, px * line_gap * 0.8f);
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    brush_->SetColor(c);
    rt_->DrawTextLayout(D2D1::Point2F(x, y), l, brush_, D2D1_DRAW_TEXT_OPTIONS_NONE);
    l->Release();
    return m.height;
}

float Canvas::paragraph_height(const std::wstring &s, float w, float px, int weight, float line_gap)
{
    IDWriteTextFormat *base = format(px, weight, Sans);
    if (!base) return 0;
    IDWriteTextLayout *l = nullptr;
    if (FAILED(dwrite_->CreateTextLayout(s.c_str(), (UINT32)s.size(), base, w, 10000, &l))) return 0;
    l->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    l->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, px * line_gap, px * line_gap * 0.8f);
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    l->Release();
    return m.height;
}

// ---------------------------------------------------------------- output
bool Canvas::save_png(const std::wstring &path)
{
    IWICStream *st = nullptr;
    IWICBitmapEncoder *enc = nullptr;
    IWICBitmapFrameEncode *fr = nullptr;
    bool ok = false;
    if (SUCCEEDED(wic_->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(wic_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
        SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(w_, h_))) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
        fr->SetPixelFormat(&pf);
        IWICFormatConverter *cv = nullptr;
        if (SUCCEEDED(wic_->CreateFormatConverter(&cv)) &&
            SUCCEEDED(cv->Initialize(bitmap_, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(fr->WriteSource(cv, nullptr)) && SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit()))
            ok = true;
        release(cv);
    }
    release(fr);
    release(enc);
    release(st);
    return ok;
}

bool Canvas::read_pixels(std::vector<uint8_t> &out, int &stride)
{
    WICRect r = {0, 0, w_, h_};
    IWICBitmapLock *lk = nullptr;
    if (FAILED(bitmap_->Lock(&r, WICBitmapLockRead, &lk))) return false;
    UINT size = 0, st = 0;
    BYTE *p = nullptr;
    lk->GetStride(&st);
    lk->GetDataPointer(&size, &p);
    out.assign(p, p + size);
    stride = (int)st;
    lk->Release();
    return true;
}

} // namespace menuui
