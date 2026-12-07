// The cover column of SM2Launcher.exe (included by launcher.cpp, inside its anonymous namespace).
//
// A spider (an original silhouette drawn here, not any existing logo: a black badge with a crimson edge, crimson eyes
// and chevrons) lowers itself on a thread from the top edge and stops in the middle of the column, turning from edge-on
// to face the viewer as it comes to rest; then the title SPIDER-MAN 2 lands under it, letter by letter, as extruded
// pseudo-3D type.
//
//  * The spider is a flat badge with depth: yaw scales its width by cos (its back is dark crimson), the same outline
//    stacked behind it is its edge, and it is rolled to hang along its thread. Its eight legs turn about their roots
//    (folded while dropping or held, quivering while hovered). Nothing in it is a bitmap.
//  * The thread is a pendulum with an elastic length: angle phi from the vertical and length r, integrated in 4 ms steps.
//    While the spider is grabbed it follows the pointer through a stiff spring (direct manipulation); on release it
//    keeps that velocity and swings and bobs back. A click without a drag makes it run a little way up its thread.
//    Hovering makes it turn toward the pointer and draw its legs in a little.
//  * The title takes no input. Its letters flip up from their baselines (scaled by cos of the angle) while their
//    extrusion grows; one light sweep crosses the faces once they are down.
//  * When everything has come to rest nothing is redrawn; every 5-9 s the spider shifts one leg (0.5 s).

constexpr float kCoverCX = CW * 0.5f;      // the column's centre line
constexpr float kAnchorY = -26;            // where the thread is fixed (above the top edge)
constexpr float kRestR = 300;              // thread length at rest: the body's centre ends at y = 274
constexpr float kDropT0 = 0.15f, kDropDur = 2.6f; // the descent
constexpr float kTitleT0 = 2.05f;          // the first letter starts here
constexpr float kSpiderSize = 1.3f;        // the badge's local units -> DIPs

// ---------------------------------------------------------------- state
struct SpiderState {
    float r = 30, rv = 0;          // thread length and its rate
    float phi = 0.085f, phiv = 0;  // swing angle (radians, + = to the right) and its rate
    float spool = 30;              // silk paid out: the length r springs toward
    bool grabbed = false;
    float gx = 0, gy = 0, gvx = 0, gvy = 0; // body position / velocity while grabbed
    float grab_dx = 0, grab_dy = 0;          // pointer minus body at the grab
    float down_x = 0, down_y = 0;
    double down_t = 0;
    bool moved = false;
    bool hover = false;
    double twitch_t = -10, next_twitch = 7.5;
    int twitch_leg = 0, twitch_side = 1;
    double last_motion = 0;        // last frame anything moved (for the idle twitches)
    bool settled = false;
    float bob_z = 0.62f;           // damping of r: lower after a throw (a bungee bob)
} g_sp;
Spring *g_sp_yaw, *g_sp_pitch, *g_sp_tuck, *g_sp_flutter, *g_sp_title;
unsigned g_sp_rand = 0x2545F491u;
float sp_rand01()
{
    g_sp_rand ^= g_sp_rand << 13;
    g_sp_rand ^= g_sp_rand >> 17;
    g_sp_rand ^= g_sp_rand << 5;
    return (g_sp_rand & 0xFFFFFF) / 16777216.0f;
}

void cover_init()
{
    g_sp_yaw = spring(2.15f, 2.4f, 0.78f);   // starts nearly side-on, turns to face the viewer
    g_sp_yaw->to(0);
    g_sp_pitch = spring(0, 8, 0.9f);
    g_sp_tuck = spring(0.7f, 6.5f, 0.72f);    // legs drawn in while dropping
    g_sp_flutter = spring(0.3f, 5, 1.0f);
    g_sp_title = spring(0, 6, 1.0f);
}

// the body's centre on the screen
float sp_x() { return g_sp.grabbed ? g_sp.gx : kCoverCX + g_sp.r * std::sin(g_sp.phi); }
float sp_y() { return g_sp.grabbed ? g_sp.gy : kAnchorY + g_sp.r * std::cos(g_sp.phi); }
bool cover_grabbed() { return g_sp.grabbed; }
bool sp_visible() { return g_time - g_start_t > kDropT0; }

// the silk paid out during the descent: starts gently, glides, and slows to a stop (no bounce in the curve itself)
float drop_curve(float t)
{
    float u = std::clamp((t - kDropT0) / kDropDur, 0.0f, 1.0f);
    const float a = 3.0f;
    return 1 - std::pow(1 - u, a) * (1 + a * u);
}

void cover_grab(float x, float y)
{
    SpiderState &s = g_sp;
    float bx = sp_x(), by = sp_y();
    float c = std::cos(s.phi), sn = std::sin(s.phi);
    s.gvx = s.rv * sn + s.r * s.phiv * c;
    s.gvy = s.rv * c - s.r * s.phiv * sn;
    s.gx = bx;
    s.gy = by;
    s.grab_dx = x - bx;
    s.grab_dy = y - by;
    s.down_x = x;
    s.down_y = y;
    s.down_t = g_time;
    s.moved = false;
    s.grabbed = true;
    s.settled = false;
}

void cover_release(float x, float y)
{
    SpiderState &s = g_sp;
    if (!s.grabbed) return;
    s.grabbed = false;
    float dx = s.gx - kCoverCX, dy = s.gy - kAnchorY;
    s.r = std::max(40.0f, std::sqrt(dx * dx + dy * dy));
    s.phi = std::atan2(dx, dy);
    float c = std::cos(s.phi), sn = std::sin(s.phi);
    s.rv = s.gvx * sn + s.gvy * c;
    s.phiv = std::clamp((s.gvx * c - s.gvy * sn) / s.r, -7.0f, 7.0f);
    s.bob_z = 0.5f;
    g_sp_flutter->snap(1.0f);
    if (!s.moved && g_time - s.down_t < 0.35) { // a click: run up the thread a little, with a half turn
        s.rv = -560;
        g_sp_yaw->v += 9.0f;
    }
    (void)x; (void)y;
}

// physics, once per frame before painting
void cover_step(float dt)
{
    SpiderState &s = g_sp;
    float t = (float)(g_time - g_start_t);
    float dc = drop_curve(t);
    s.spool = 30 + (kRestR - 30) * dc;
    bool dropping = t < kDropT0 + kDropDur * 0.8f;

    // pointer
    float mx = g_mx, my = g_my;
    float bx = sp_x(), by = sp_y();
    const float hr = 60 * kSpiderSize;
    s.hover = !s.grabbed && sp_visible() && mx >= 0 && mx < CW && (mx - bx) * (mx - bx) + (my - by) * (my - by) < hr * hr;
    if (s.grabbed && (std::fabs(mx - s.down_x) > 4 || std::fabs(my - s.down_y) > 4)) s.moved = true;

    // the look: toward the pointer while it is near or holding, else face the viewer
    bool near_ptr = mx >= 0 && mx < CW && (s.hover || s.grabbed || (std::fabs(mx - bx) < 150 && std::fabs(my - by) < 170));
    if (!dropping) {
        g_sp_yaw->to(near_ptr ? std::clamp((mx - bx) / 170.0f, -0.55f, 0.55f) : 0.0f);
        g_sp_pitch->to(near_ptr ? std::clamp((my - by) / 240.0f, -0.35f, 0.35f) : 0.0f);
    }
    g_sp_tuck->to(dropping && !s.grabbed ? 0.7f : s.grabbed ? 0.62f : s.hover ? 0.16f : 0.0f);
    g_sp_flutter->to(s.grabbed ? 1.0f : s.hover ? 0.32f : dropping ? 0.3f : 0.0f);
    g_sp_title->to(t > kTitleT0 ? 1.0f : 0.0f);

    // integrate in small steps
    int n = std::max(1, (int)std::ceil(dt / 0.004f));
    float h = dt / n;
    for (int i = 0; i < n; i++) {
        if (s.grabbed) {
            float tx = mx - s.grab_dx, ty = my - s.grab_dy;
            // keep the target on a stretchy thread under the anchor
            float dx = tx - kCoverCX, dy = std::max(40.0f, ty - kAnchorY);
            float d = std::sqrt(dx * dx + dy * dy), lim = kRestR * 1.25f;
            if (d > lim) {
                float k = (lim + (d - lim) * 0.3f) / d;
                dx *= k;
                dy *= k;
            }
            tx = kCoverCX + dx;
            ty = kAnchorY + dy;
            const float w = 26, z = 0.85f;
            s.gvx += (-w * w * (s.gx - tx) - 2 * z * w * s.gvx) * h;
            s.gvy += (-w * w * (s.gy - ty) - 2 * z * w * s.gvy) * h;
            s.gx += s.gvx * h;
            s.gy += s.gvy * h;
            continue;
        }
        // length: a spring toward the silk paid out (a little bob when it stops or is thrown)
        const float w = 7.5f;
        float ra = -w * w * (s.r - s.spool) - 2 * s.bob_z * w * s.rv;
        s.rv += ra * h;
        s.r += s.rv * h;
        if (s.r < 36) { s.r = 36; s.rv = std::max(0.0f, s.rv); }
        // swing: a damped pendulum of length r (with the term for a changing length)
        float pa = -(2400.0f / s.r) * std::sin(s.phi) - 1.3f * s.phiv - 2 * (s.rv / s.r) * s.phiv;
        s.phiv += pa * h;
        s.phi += s.phiv * h;
        if (std::fabs(s.phi) > 1.25f) { s.phi = std::copysign(1.25f, s.phi); s.phiv *= -0.3f; }
    }
    if (std::fabs(s.rv) < 1 && std::fabs(s.r - s.spool) < 0.5f) s.bob_z = std::min(0.62f, s.bob_z + dt);

    bool still = !s.grabbed && !dropping && std::fabs(s.rv) < 0.05f && std::fabs(s.r - s.spool) < 0.05f &&
                 std::fabs(s.phi) < 0.003f && std::fabs(s.phiv) < 0.006f && !g_sp_yaw->active() && !g_sp_pitch->active() &&
                 !g_sp_tuck->active() && !g_sp_flutter->active() && !s.hover;
    if (!still) s.last_motion = g_time;
    s.settled = still && t > kTitleT0 + 2.5f;

    // the idle leg shift: only when nothing else moves
    if (s.settled && g_time >= s.next_twitch && g_time - s.twitch_t > 0.6) {
        s.twitch_t = g_time;
        s.twitch_leg = (int)(sp_rand01() * 4) & 3;
        s.twitch_side = sp_rand01() < 0.5f ? -1 : 1;
        s.next_twitch = g_time + 5.0 + 4.0 * sp_rand01();
    }
    if (!still) s.next_twitch = std::max(s.next_twitch, g_time + 4.0);
}

// does the cover need another frame? (t: now, in the launcher's clock)
bool cover_busy(double t)
{
    const SpiderState &s = g_sp;
    if (t - g_start_t < kTitleT0 + 2.6) return true; // descent, title, light sweep
    if (!s.settled || s.grabbed || s.hover) return true;
    if (t - s.twitch_t < 0.62) return true;
    return t >= s.next_twitch;
}

// ---------------------------------------------------------------- device resources (made per render target)
ID2D1GradientStopCollection *g_cv_thread_stops, *g_cv_spot_stops, *g_cv_body_stops, *g_cv_face_stops, *g_cv_face2_stops,
    *g_cv_sheen_stops, *g_cv_face_emb, *g_cv_back_emb;
void cover_discard()
{
    release(g_cv_thread_stops);
    release(g_cv_spot_stops);
    release(g_cv_body_stops);
    release(g_cv_face_stops);
    release(g_cv_face2_stops);
    release(g_cv_sheen_stops);
    release(g_cv_face_emb);
    release(g_cv_back_emb);
}
ID2D1GradientStopCollection *stops(ID2D1GradientStopCollection *&c, std::initializer_list<D2D1_GRADIENT_STOP> s)
{
    if (!c) g_rt->CreateGradientStopCollection(s.begin(), (UINT32)s.size(), &c);
    return c;
}

// ---------------------------------------------------------------- the title's glyph outlines (device independent)
struct TitleGlyph {
    ID2D1PathGeometry *g = nullptr;
    float x = 0, w = 0; // pen position and advance (DIPs, from the string's left)
    bool accent = false;
};
std::vector<TitleGlyph> g_title;
float g_title_w = 0, g_title_cap = 0;

void build_title()
{
    if (!g_title.empty() || !g_dw || !g_d2d) return;
    IDWriteFontCollection *fc = nullptr;
    g_dw->GetSystemFontCollection(&fc);
    if (!fc) return;
    IDWriteFontFace *face = nullptr;
    const wchar_t *families[] = {L"Bahnschrift", L"Arial Black", L"Segoe UI"};
    for (const wchar_t *fam_name : families) {
        UINT32 idx = 0;
        BOOL ok = FALSE;
        if (FAILED(fc->FindFamilyName(fam_name, &idx, &ok)) || !ok) continue;
        IDWriteFontFamily *fam = nullptr;
        IDWriteFont *font = nullptr;
        if (SUCCEEDED(fc->GetFontFamily(idx, &fam)) &&
            SUCCEEDED(fam->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STRETCH_SEMI_CONDENSED, DWRITE_FONT_STYLE_NORMAL, &font)))
            font->CreateFontFace(&face);
        release(font);
        release(fam);
        if (face) break;
    }
    release(fc);
    if (!face) return;
    DWRITE_FONT_METRICS fm = {};
    face->GetMetrics(&fm);
    const wchar_t *s = L"SPIDER-MAN 2";
    const UINT32 n = (UINT32)wcslen(s);
    std::vector<UINT32> cps(n);
    std::vector<UINT16> gi(n);
    std::vector<DWRITE_GLYPH_METRICS> gm(n);
    for (UINT32 i = 0; i < n; i++) cps[i] = s[i];
    face->GetGlyphIndices(cps.data(), n, gi.data());
    face->GetDesignGlyphMetrics(gi.data(), n, gm.data(), FALSE);
    // size: as large as fits the column with 30 DIP margins, at most 60
    const float track = 0.04f; // letter spacing, in ems
    float adv_em = 0;
    for (UINT32 i = 0; i < n; i++) adv_em += gm[i].advanceWidth / (float)fm.designUnitsPerEm + (i + 1 < n ? track : 0);
    float em = std::min(60.0f, (CW - 60) / adv_em);
    float x = 0;
    for (UINT32 i = 0; i < n; i++) {
        TitleGlyph tg;
        tg.x = x;
        tg.w = gm[i].advanceWidth * em / fm.designUnitsPerEm;
        tg.accent = s[i] == L'2';
        if (s[i] != L' ') {
            g_d2d->CreatePathGeometry(&tg.g);
            ID2D1GeometrySink *k = nullptr;
            if (tg.g && SUCCEEDED(tg.g->Open(&k))) {
                k->SetFillMode(D2D1_FILL_MODE_WINDING); // variable-font outlines overlap: alternate fill would punch holes
                face->GetGlyphRunOutline(em, &gi[i], nullptr, nullptr, 1, FALSE, FALSE, k);
                k->Close();
                k->Release();
            }
        }
        g_title.push_back(tg);
        x += tg.w + (i + 1 < n ? track * em : 0);
    }
    g_title_w = x;
    g_title_cap = fm.capHeight * em / fm.designUnitsPerEm;
    face->Release();
}

void free_title()
{
    for (TitleGlyph &g : g_title) release(g.g);
    g_title.clear();
}

// ---------------------------------------------------------------- the spider: a flat badge with depth
// The silhouette is an original design: a round abdomen on top, the thorax and a small head with fangs below (it hangs
// head down, as a spider on its thread does), eight legs of two straight tapered segments meeting at sharp knees, crimson
// eyes and two crimson chevrons on its back. Local units, y down, the origin between abdomen and thorax.

struct EmbLeg {
    D2D1_POINT_2F root;
    ID2D1PathGeometry *g = nullptr;
};
EmbLeg g_emb_legs[8];          // 0-3 left (back to front), 4-7 right
ID2D1Geometry *g_emb_parts[5]; // abdomen, thorax, head, two fangs
bool g_emb_built;
float g_leg_rot[8];            // this frame's turn of each leg about its root (degrees)

// a filled outline through n points with a width at each (miter at the inner points); a near-zero last width = a point
ID2D1PathGeometry *tapered(const D2D1_POINT_2F *p, const float *w, int n)
{
    D2D1_POINT_2F L[4], R[4];
    for (int i = 0; i < n; i++) {
        float dx, dy;
        if (i == 0) { dx = p[1].x - p[0].x; dy = p[1].y - p[0].y; }
        else if (i == n - 1) { dx = p[i].x - p[i - 1].x; dy = p[i].y - p[i - 1].y; }
        else {
            float ax = p[i].x - p[i - 1].x, ay = p[i].y - p[i - 1].y, bx = p[i + 1].x - p[i].x, by = p[i + 1].y - p[i].y;
            float la = std::sqrt(ax * ax + ay * ay) + 1e-4f, lb = std::sqrt(bx * bx + by * by) + 1e-4f;
            dx = ax / la + bx / lb;
            dy = ay / la + by / lb;
        }
        float l = std::sqrt(dx * dx + dy * dy) + 1e-4f;
        float nx = -dy / l * w[i] * 0.5f, ny = dx / l * w[i] * 0.5f;
        L[i] = D2D1::Point2F(p[i].x + nx, p[i].y + ny);
        R[i] = D2D1::Point2F(p[i].x - nx, p[i].y - ny);
    }
    ID2D1PathGeometry *g = nullptr;
    g_d2d->CreatePathGeometry(&g);
    ID2D1GeometrySink *k = nullptr;
    if (!g || FAILED(g->Open(&k))) { release(g); return nullptr; }
    k->SetFillMode(D2D1_FILL_MODE_WINDING);
    k->BeginFigure(L[0], D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 1; i < n; i++) k->AddLine(L[i]);
    for (int i = n - 1; i >= 0; i--) k->AddLine(R[i]);
    k->EndFigure(D2D1_FIGURE_END_CLOSED);
    k->Close();
    k->Release();
    return g;
}

void build_emblem()
{
    if (g_emb_built || !g_d2d) return;
    g_emb_built = true;
    // the right side's legs, back to front: root, knee, foot (the left side mirrors them)
    const float legs[4][6] = {
        {11, 3, 41, -26, 47, -70},
        {14, 8, 51, -9, 79, -36},
        {14, 16, 51, 25, 78, 49},
        {11, 22, 40, 47, 46, 91},
    };
    const float lw[3] = {7.4f, 5.0f, 0.6f};
    for (int side = 0; side < 2; side++)
        for (int i = 0; i < 4; i++) {
            float sg = side ? 1.0f : -1.0f;
            D2D1_POINT_2F p[3] = {D2D1::Point2F(sg * legs[i][0], legs[i][1]), D2D1::Point2F(sg * legs[i][2], legs[i][3]),
                                  D2D1::Point2F(sg * legs[i][4], legs[i][5])};
            EmbLeg &l = g_emb_legs[side * 4 + i];
            l.root = p[0];
            l.g = tapered(p, lw, 3);
        }
    ID2D1EllipseGeometry *e = nullptr;
    g_d2d->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(0, -22), 23, 27), &e);
    g_emb_parts[0] = e;
    e = nullptr;
    g_d2d->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(0, 13), 14.5f, 15), &e);
    g_emb_parts[1] = e;
    e = nullptr;
    g_d2d->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(0, 31), 8.5f, 7.5f), &e);
    g_emb_parts[2] = e;
    const float fw[3] = {2.8f, 2.0f, 0.4f};
    for (int side = 0; side < 2; side++) {
        float sg = side ? 1.0f : -1.0f;
        D2D1_POINT_2F p[3] = {D2D1::Point2F(sg * 3.6f, 35), D2D1::Point2F(sg * 5.8f, 41), D2D1::Point2F(sg * 2.4f, 46.5f)};
        g_emb_parts[3 + side] = tapered(p, fw, 3);
    }
}

void free_emblem()
{
    for (EmbLeg &l : g_emb_legs) release(l.g);
    for (ID2D1Geometry *&g : g_emb_parts) release(g);
    g_emb_built = false;
}

// every part of the silhouette through transform m (each leg also turned about its root)
void fill_emblem(const D2D1_MATRIX_3X2_F &m, ID2D1Brush *b)
{
    for (int i = 0; i < 8; i++) {
        if (!g_emb_legs[i].g) continue;
        g_rt->SetTransform(D2D1::Matrix3x2F::Rotation(g_leg_rot[i], g_emb_legs[i].root) * m);
        g_rt->FillGeometry(g_emb_legs[i].g, b);
    }
    g_rt->SetTransform(m);
    for (ID2D1Geometry *g : g_emb_parts)
        if (g) g_rt->FillGeometry(g, b);
}

// the thread from the anchor to `top`, fading in from the top edge; it bows out when the spider is above its length
void draw_thread(D2D1_POINT_2F top)
{
    SpiderState &s = g_sp;
    D2D1_POINT_2F anc = D2D1::Point2F(kCoverCX, kAnchorY);
    float dist = std::sqrt((top.x - anc.x) * (top.x - anc.x) + (top.y - anc.y) * (top.y - anc.y));
    float slack = s.grabbed ? 0.0f : std::max(0.0f, s.spool - s.r);
    float stretch = std::clamp(dist / std::max(1.0f, s.spool) - 1.0f, 0.0f, 0.4f);
    ID2D1LinearGradientBrush *lb = nullptr;
    D2D1_GRADIENT_STOP st[3] = {{0, rgba(255, 255, 255, 0)}, {0.35f, rgba(235, 235, 240, 0.55f * g_alpha)},
                                {1, rgba(255, 255, 255, 0.75f * g_alpha)}};
    release(g_cv_thread_stops);
    g_rt->CreateGradientStopCollection(st, 3, &g_cv_thread_stops);
    if (g_cv_thread_stops) g_rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(anc, top), g_cv_thread_stops, &lb);
    if (!lb) return;
    float wdt = 1.15f * (1 - stretch * 1.2f);
    if (slack > 1.5f) {
        float sag = std::min(46.0f, slack * 0.45f) * (s.phiv >= 0 ? -1.0f : 1.0f);
        float mxp = (anc.x + top.x) / 2, myp = (anc.y + top.y) / 2;
        float nx = -(top.y - anc.y) / (dist + 1e-3f), ny = (top.x - anc.x) / (dist + 1e-3f);
        ID2D1PathGeometry *g = nullptr;
        g_d2d->CreatePathGeometry(&g);
        ID2D1GeometrySink *k = nullptr;
        if (g && SUCCEEDED(g->Open(&k))) {
            k->BeginFigure(anc, D2D1_FIGURE_BEGIN_HOLLOW);
            k->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(mxp + nx * sag, myp + ny * sag), top));
            k->EndFigure(D2D1_FIGURE_END_OPEN);
            k->Close();
            k->Release();
            g_rt->DrawGeometry(g, lb, wdt, g_round);
        }
        release(g);
    } else g_rt->DrawLine(anc, top, lb, wdt, g_round);
    release(lb);
}

void paint_spider(float a_scene)
{
    build_emblem();
    SpiderState &s = g_sp;
    float t = (float)g_time, k = kSpiderSize;
    float cx = sp_x(), cy = sp_y();
    float yaw = g_sp_yaw->x, pitch = g_sp_pitch->x;
    float cyw = std::cos(yaw), syw = std::sin(yaw);
    float roll = -std::atan2(cx - kCoverCX, cy - kAnchorY) * 57.29578f; // hang along the thread
    float sx = k * cyw, sy = k * std::cos(pitch * 0.7f);
    if (std::fabs(sx) < 0.03f * k) sx = std::copysign(0.03f * k, sx); // edge on: keep the matrix invertible
    D2D1_MATRIX_3X2_F m0;
    g_rt->GetTransform(&m0);
    auto place = [&](float dx, float dy) {
        return D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(dx, dy) * D2D1::Matrix3x2F::Rotation(roll) *
               D2D1::Matrix3x2F::Translation(cx, cy);
    };
    D2D1::Matrix3x2F face = place(0, 0);

    // the legs: folded in while dropping or held, quivering while hovered, one shifting now and then at rest
    float tuck = std::clamp(g_sp_tuck->x, -0.2f, 1.2f), fl = g_sp_flutter->x;
    float tw_u = (float)(g_time - s.twitch_t) / 0.5f;
    for (int side = 0; side < 2; side++)
        for (int i = 0; i < 4; i++) {
            float sg = side ? 1.0f : -1.0f, toward = (i < 2 ? -1.0f : 1.0f) * sg; // the turn that folds it to the body
            float r = tuck * 24 * toward + fl * 6 * std::sin(t * 15 + i * 1.9f + side * 1.1f);
            if (tw_u >= 0 && tw_u < 1 && i == s.twitch_leg && (int)sg == s.twitch_side) r += 13 * std::sin(3.14159f * tw_u) * toward;
            g_leg_rot[side * 4 + i] = r;
        }

    float sa = g_alpha;
    g_alpha *= a_scene;
    draw_thread(face.TransformPoint(D2D1::Point2F(0, -48)));

    // the edge: the outline stacked behind the face (toward the side it is turned from, and a little down)
    const int layers = 8;
    for (int j = layers; j >= 1; j--) {
        float f = (j - 1) / (float)(layers - 1);
        brush(mix(rgba(176, 26, 30), rgba(34, 5, 7), f));
        fill_emblem(place(-syw * j * 1.15f, j * 0.5f) * m0, g_brush);
    }
    // the face: black enamel lit from the upper left (the light slides as it turns); its back is dark crimson
    {
        bool front = cyw >= 0;
        ID2D1GradientStopCollection *&sc = front ? g_cv_face_emb : g_cv_back_emb;
        if (front) stops(sc, {{0, rgba(70, 68, 78)}, {0.45f, rgba(20, 20, 24)}, {1, rgba(4, 4, 6)}});
        else stops(sc, {{0, rgba(96, 16, 20)}, {1, rgba(22, 4, 6)}});
        ID2D1LinearGradientBrush *lb = nullptr;
        float hx = -55 + 70 * syw;
        if (sc) g_rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(hx, -60), D2D1::Point2F(hx + 95, 80)), sc, &lb);
        if (lb) {
            lb->SetOpacity(g_alpha);
            fill_emblem(face * m0, lb);
        }
        release(lb);
    }
    // markings on the front: a gloss spot, two chevrons, the eyes
    if (cyw > 0.12f) {
        float a = std::clamp((cyw - 0.12f) * 3.5f, 0.0f, 1.0f);
        g_rt->SetTransform(face * m0);
        brush(rgba(255, 255, 255, 0.13f * a));
        g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(-9, -35), 7.5f, 4.5f), g_brush);
        D2D1_COLOR_F red = alpha(rgba(196, 28, 32), a);
        line(-8.5f, -29, 0, -22.5f, red, 2.6f);
        line(0, -22.5f, 8.5f, -29, red, 2.6f);
        line(-6.5f, -18, 0, -13, red, 2.4f);
        line(0, -13, 6.5f, -18, red, 2.4f);
        for (int side = 0; side < 2; side++) {
            float ex = side ? 3.4f : -3.4f;
            circle(ex, 31.5f, 2.0f, red);
            circle(ex - 0.6f, 30.9f, 0.65f, alpha(rgba(255, 236, 236), 0.9f * a));
        }
    }
    g_rt->SetTransform(m0);
    g_alpha = sa;
    if (a_scene > 0.5f) hit(rect(cx - 80 * k, cy - 60 * k, 160 * k, 154 * k), 11);
}

// ---------------------------------------------------------------- the title
void paint_title(float base_y)
{
    build_title();
    if (g_title.empty()) return;
    float t = (float)(g_time - g_start_t);
    float x0 = kCoverCX - g_title_w / 2;
    const int layers = 12;
    const float ex = 0.42f, ey = 0.82f; // the extrusion per layer (down and to the right)
    D2D1_MATRIX_3X2_F m0;
    g_rt->GetTransform(&m0);
    struct G {
        float e, a;
        D2D1_MATRIX_3X2_F m;
    };
    std::vector<G> gs(g_title.size());
    for (size_t i = 0; i < g_title.size(); i++) {
        float ti = t - kTitleT0 - i * 0.05f;
        float e = settle(ti, 9.5f);
        float ang = (1 - e) * 1.45f; // from lying back (about 83 degrees) to upright
        float sy = std::max(0.02f, std::cos(ang));
        float lift = (1 - e) * 18;
        float gx = x0 + g_title[i].x;
        // flip about the baseline, then place
        gs[i].m = D2D1::Matrix3x2F::Scale(1, sy) * D2D1::Matrix3x2F::Translation(gx, base_y + lift) * m0;
        gs[i].e = e;
        gs[i].a = std::clamp(e * 1.6f, 0.0f, 1.0f);
    }
    // extrusions (all of them first: they fall behind every face)
    for (int l = layers; l >= 1; l--) {
        float f = l / (float)layers;
        for (size_t i = 0; i < g_title.size(); i++) {
            TitleGlyph &tg = g_title[i];
            if (!tg.g || gs[i].a <= 0) continue;
            float depth = l * gs[i].e;
            g_rt->SetTransform(gs[i].m * D2D1::Matrix3x2F::Translation(ex * depth, ey * depth));
            D2D1_COLOR_F near_c = tg.accent ? rgba(118, 14, 14) : rgba(150, 20, 24);
            D2D1_COLOR_F far_c = tg.accent ? rgba(26, 4, 5) : rgba(44, 6, 8);
            brush(alpha(mix(near_c, far_c, f), gs[i].a));
            g_rt->FillGeometry(tg.g, g_brush);
        }
    }
    // faces
    for (size_t i = 0; i < g_title.size(); i++) {
        TitleGlyph &tg = g_title[i];
        if (!tg.g || gs[i].a <= 0) continue;
        g_rt->SetTransform(gs[i].m);
        ID2D1LinearGradientBrush *lb = nullptr;
        ID2D1GradientStopCollection *&sc = tg.accent ? g_cv_face2_stops : g_cv_face_stops;
        if (tg.accent) stops(sc, {{0, rgba(255, 86, 70)}, {1, rgba(196, 22, 20)}});
        else stops(sc, {{0, rgba(255, 255, 255)}, {1, rgba(206, 206, 214)}});
        if (sc)
            g_rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, -g_title_cap), D2D1::Point2F(0, 0)), sc, &lb);
        if (lb) {
            lb->SetOpacity(gs[i].a * g_alpha);
            g_rt->FillGeometry(tg.g, lb);
        }
        release(lb);
    }
    // one light sweep across the faces after they land
    float sw = (t - kTitleT0 - 0.85f) / 0.9f;
    if (sw > 0 && sw < 1) {
        float cx = x0 - 60 + (g_title_w + 120) * sw;
        ID2D1LinearGradientBrush *lb = nullptr;
        stops(g_cv_sheen_stops, {{0, rgba(255, 255, 255, 0)}, {0.45f, rgba(255, 255, 255, 0)}, {0.5f, rgba(255, 255, 255, 0.55f)},
                                 {0.55f, rgba(255, 255, 255, 0)}, {1, rgba(255, 255, 255, 0)}});
        g_rt->SetTransform(m0);
        if (g_cv_sheen_stops)
            g_rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - 50, base_y - g_title_cap - 20),
                                                                                D2D1::Point2F(cx + 50, base_y + 20)),
                                            g_cv_sheen_stops, &lb);
        if (lb) {
            lb->SetOpacity(g_alpha * std::sin(3.14159f * sw));
            for (size_t i = 0; i < g_title.size(); i++) {
                if (!g_title[i].g) continue;
                // the brush is in screen space: draw the glyph through a geometry transform instead of the target's
                ID2D1TransformedGeometry *tgeo = nullptr;
                g_d2d->CreateTransformedGeometry(g_title[i].g, D2D1::Matrix3x2F::Translation(x0 + g_title[i].x, base_y), &tgeo);
                if (tgeo) g_rt->FillGeometry(tgeo, lb);
                release(tgeo);
            }
        }
        release(lb);
    }
    g_rt->SetTransform(m0);
}

// ---------------------------------------------------------------- the backdrop (the spider and the title are drawn over it by paint_cover)
void paint_cover_scene(float px, float py)
{
    float t = (float)(g_time - g_start_t);
    fill_rr(rect(0, 0, CW, H), 0, rgba(11, 10, 12));
    // a dim crimson pool of light behind where the spider stops
    {
        ID2D1RadialGradientBrush *rb = nullptr;
        stops(g_cv_spot_stops, {{0, rgba(96, 14, 18, 0.5f)}, {0.55f, rgba(40, 8, 10, 0.22f)}, {1, rgba(11, 10, 12, 0)}});
        if (g_cv_spot_stops)
            g_rt->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(D2D1::Point2F(kCoverCX + px * 0.4f, kAnchorY + kRestR + py * 0.4f),
                                                                                D2D1::Point2F(0, 0), 250, 290),
                                            g_cv_spot_stops, &rb);
        if (rb) {
            rb->SetOpacity(g_alpha * settle(t, 3));
            g_rt->FillRectangle(rect(0, 0, CW, H), rb);
        }
        release(rb);
    }
    float sa = g_alpha;
    g_alpha *= 0.42f * settle(t, 4);
    paint_web(px, py);
    g_alpha = sa;
}
