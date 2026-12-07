// Spider-Man 2 World. FE builds HUD widgets on the game thread. NGL copies their
// quads and strings into a frame arena, sorts them, then renders them later.
#include "sm2_hud.h"
#include "common.h"
#include "sm2_city_map.h"

#include <algorithm>
#include <cstring>

namespace sm2hud {
namespace {
using Address = uintptr_t;
using Draw = int(__thiscall *)(Address);
template<class T> T &field(Address p, unsigned offset = 0) { return *reinterpret_cast<T *>(p + offset); }

constexpr float width = 640, height = 480;
// squeeze_2d already multiplies guest X by 3/4. This guest displacement
// therefore becomes exactly one eighth of the output width after presentation.
constexpr float extension = width / 6;
struct Transform {
    float scale = 1, dx = 0, dy = 0;
    bool identity() const { return scale == 1 && dx == 0 && dy == 0; }
};
Transform about(float x, float y)
{
    const float s = g_cfg.hud_scale;
    return {s, (1-s)*x + (x-width/2) * (extension/(width/2)) * g_cfg.hud_edge, (1-s)*y};
}
thread_local Transform submitting;
struct Scope {
    Transform previous = submitting;
    explicit Scope(Transform next) { submitting = next; }
    ~Scope() { submitting = previous; }
};

enum class Place { TopLeft, TopRight, TopCentre };
struct Widget { Address table, draw; Place place; };
constexpr Widget widgets[] = {
    {0x46E728,0x1E3040,Place::TopLeft},     // life, charge, hero and highlight
    {0x46E760,0x1F06F0,Place::TopCentre},   // counter_bar, timer digits and punctuation
    {0x46EDEC,0x1E1F70,Place::TopRight},    // vehicle life
    {0x46EE08,0x1E2010,Place::TopRight},    // pizzas
    {0x46EE20,0x1E22C0,Place::TopRight},    // camera / monitor
    {0x46E690,0x1E21A0,Place::TopRight},    // story_14 score
    {0x46E678,0x1E2130,Place::TopRight},    // Quentin lives and hits
    {0x46E660,0x1E2090,Place::TopRight},    // Quentin score
    {0x46E6E0,0x1E2640,Place::TopRight},    // both Black Cat distance meters
    {0x46E700,0x1E2850,Place::TopLeft},     // collectibles, authored at (105,276): the left column under the life gauge
    {0x46E628,0x1E1CE0,Place::TopRight},    // boss frame centre (536,94)
    {0x46E648,0x1EDA40,Place::TopRight},    // Mysterio frame spans x=195..575, y=63..127
};

int __fastcall draw_widget(Address self, void *)
{
    if (!g_cfg.hud_show) return 0;
    for (const auto &w : widgets) {
        if (field<Address>(self) != w.table) continue;
        float x = width;
        if (w.place == Place::TopLeft) x = 0;
        if (w.place == Place::TopCentre) x = width/2;
        Scope scope(about(x,0));
        return reinterpret_cast<Draw>(w.draw)(self);
    }
    return 0;
}

int __fastcall draw_points(Address text, void *)
{
    if (!g_cfg.hud_show) return 0;
    Scope scope(about(0,0));
    return reinterpret_cast<Draw>(field<Address>(field<Address>(text),60))(text);
}

// Only the private copies are mutable here. The source PANEL can be reused
// for several POIs in the same frame or redrawn unchanged on a menu.
int __cdecl queue_node(Address node, unsigned sort_key)
{
    const Transform &t = submitting;
    if (!t.identity()) {
        if (field<Address>(node) == 0x48ECE8) {
            for (unsigned i = 8; i < 88; i += 20) {
                field<float>(node,i) = field<float>(node,i)*t.scale + t.dx;
                field<float>(node,i+4) = field<float>(node,i+4)*t.scale + t.dy;
            }
        } else if (field<Address>(node) == 0x480B2C) {
            field<float>(node,16) = field<float>(node,16)*t.scale + t.dx;
            field<float>(node,20) = field<float>(node,20)*t.scale + t.dy;
            field<float>(node,28) *= t.scale;
            field<float>(node,32) *= t.scale;
        }
    }
    return reinterpret_cast<int(__cdecl *)(Address,unsigned)>(0x30D2A0)(node,sort_key);
}

struct Rect { float left, top, right, bottom; };
using Viewport = int(__cdecl *)(float,float,float,float);
const auto viewport = reinterpret_cast<Viewport>(0x343D50);
thread_local Rect map_rect;
int __fastcall draw_minimap(Address self, void *)
{
    if (!g_cfg.hud_show) return 0;
    Scope scope({}); // terrain and mask first go to their own texture
    return reinterpret_cast<Draw>(0x20F970)(self);
}
int __cdecl map_viewport(float l, float t, float r, float b)
{
    map_rect = {l,t,r,b};
    // Only the final radar scene sees 4:3. Its camera tilt, meshes, depth,
    // and the projection used to position height stems all remain native.
    field<float>(field<Address>(0x50BDF0),524) = 4.0f/3.0f;
    return viewport(l,t,r,b);
}
int __cdecl end_map_scene()
{
    const Transform t = about(width,height);
    const auto x = [t](float v) { return width/2 + .75f*(v*t.scale + t.dx - width/2); };
    const auto y = [t](float v) { return v*t.scale + t.dy; };
    // World-to-panel positions have now been calculated in the original
    // viewport. Resize the actual 3D viewport and give the 2D pins the same
    // transform after the scene is popped. No change to the city-map page.
    viewport(x(map_rect.left), y(map_rect.top), x(map_rect.right), y(map_rect.bottom));
    int result = reinterpret_cast<int(__cdecl *)()>(0x344300)();
    submitting = t;
    return result;
}

int __fastcall draw_poi(Address self, void *)
{
    const auto original = reinterpret_cast<Draw>(0x1F2190);
    const Address map = field<Address>(field<Address>(0x4F6ADC),84);
    if (field<uint8_t>(map,20472) || field<uint8_t>(map,20473)) return original(self);
    if (!g_cfg.hud_show) return 0;
    // State +36 selects the normal, off-screen or behind-camera artwork.
    // All layers were given the same centre by 0x1E5360, including the label.
    if (field<int>(self,36) == 0) return original(self);
    const Address quad = field<Address>(self,12);
    const float x = std::clamp((field<float>(quad,100)-66)/508, 0.f, 1.f)*width;
    const float y = std::clamp((field<float>(quad,104)-56)/368, 0.f, 1.f)*height;
    Scope scope(about(x,y));
    return original(self);
}

// The POI and combat code both call the stock projection. Only intercept the
// POI call site. Keep its usual aim point, vertical margins, behind-camera
// test and arrow direction; recover a front-facing point in the added sides.
using Project = float *(__cdecl *)(float *,float,float,float,int,float,float,float,uint8_t *);
} // namespace
float *project_objective(float *out, float x, float y, float z, int entity,
                           float eye_x, float eye_y, float eye_z, uint8_t *offscreen)
{
    if (sm2map::project_objective(out,x,y,z,entity,offscreen)) return out;
    auto *result = reinterpret_cast<Project>(0x1FDFA0)(out,x,y,z,entity,eye_x,eye_y,eye_z,offscreen);
    if (!g_cfg.widescreen || !*offscreen || g_cfg.hud_edge == 0) return result;
    const auto *camera = reinterpret_cast<const float *>(field<Address>(field<Address>(0x4F9B14),4));
    const auto dot = [](const float *m, float a, float b, float c) {
        return ((m[4]*b + m[8]*c) + m[0]*a) + m[12];
    };
    const float vx = dot(camera+80,x,y,z), vy = dot(camera+81,x,y,z), vz = dot(camera+82,x,y,z);
    if (vz <= 0) return result;
    const float w = dot(camera+99,vx,vy,vz);
    if (w <= 0) return result;
    const float px = dot(camera+96,vx,vy,vz)/w, py = dot(camera+97,vx,vy,vz)/w;
    const float extra = extension * g_cfg.hud_edge;
    if ((px < 66 || px > 574) && px >= 66-extra && px <= 574+extra && py >= 56 && py <= 424) {
        out[0] = px;
        out[1] = py;
        *offscreen = 0;
        if (g_cfg.ws_audit) {
            static unsigned reports;
            if (reports++ < 24) logf("[hud] frame %u side POI visible at %.2f %.2f",g_frame_count.load(),px,py);
        }
    }
    return result;
}

namespace {
struct CallSite { Address site, destination; uint8_t original[5]; };
const CallSite calls[] = {
    {0x34CDAD,(Address)queue_node,    {0xe8,0xee,0x04,0xfc,0xff}},
    {0x34520A,(Address)queue_node,    {0xe8,0x91,0x80,0xfc,0xff}},
    {0x20A063,(Address)draw_points,   {0x8b,0x11,0xff,0x52,0x3c}}, // style_text
    {0x20A1F6,(Address)draw_points,   {0x8b,0x11,0xff,0x52,0x3c}}, // points_total
    {0x20A207,(Address)draw_points,   {0x8b,0x01,0xff,0x50,0x3c}}, // points_received
    {0x20FA58,(Address)map_viewport,  {0xe8,0xf3,0x42,0x13,0x00}},
    {0x20FA99,(Address)end_map_scene, {0xe8,0x62,0x48,0x13,0x00}},
    {0x203836,(Address)draw_poi,      {0xe8,0x55,0xe9,0xfe,0xff}},
};
} // namespace

void install()
{
    for (const auto &s : calls)
        if (memcmp(reinterpret_cast<const void *>(s.site),s.original,5)) {
            logf("[hud] World call site %06x differs, keeping original HUD",s.site);
            return;
        }
    for (const auto &w : widgets)
        if (field<Address>(w.table,12) != w.draw) {
            logf("[hud] World widget %06x differs, keeping original HUD",w.table);
            return;
        }
    if (field<Address>(0x46F3AC) != 0x20F970) {
        logf("[hud] World minimap differs, keeping original HUD");
        return;
    }
    // The supported XBE is already mapped writable/executable by image.cpp.
    for (const auto &w : widgets) field<Address>(w.table,12) = (Address)draw_widget;
    field<Address>(0x46F3AC) = (Address)draw_minimap;
    for (const auto &s : calls) {
        auto *p = reinterpret_cast<uint8_t *>(s.site);
        p[0] = 0xe8;
        const uint32_t rel = static_cast<uint32_t>(s.destination-s.site-5);
        memcpy(p+1,&rel,sizeof(rel));
        FlushInstructionCache(GetCurrentProcess(),p,5);
    }
    logf("[hud] World 16:9 widgets installed: edge %.2f scale %.2f show %d",
         g_cfg.hud_edge,g_cfg.hud_scale,g_cfg.hud_show);
}
} // namespace sm2hud
