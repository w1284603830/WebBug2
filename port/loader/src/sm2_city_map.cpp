#include "sm2_city_map.h"
#include "common.h"
#include "sm2_hud.h"
#include "sm2_map_bar.h"
#include "sm2_prompts.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace sm2map {
namespace {
using Object = uintptr_t;
template<class T> T &at(Object p, unsigned offset = 0) { return *reinterpret_cast<T *>(p+offset); }
using Project = float *(__cdecl *)(float *, const float *);
const auto project = reinterpret_cast<Project>(0x344960);
struct Point { double x,z; };
float clip[16];
Point pan{};
Object sampled_map;
unsigned sampled_frame = ~0u;
int sampled_zoom;
bool installed;

Object city_map()
{
    Object hud = at<Object>(0x4F6ADC);
    return hud ? at<Object>(hud,84) : 0;
}

bool custom_panel()
{
    return g_cfg.port_menu && sm2ui::native::custom_map_visible() &&
           sm2prompt::display_mode()!=sm2prompt::Mode::Original;
}

// The native full-page panel owns its border, clock, ruler, tabs and compass.
// Draw the game's rotating compass once in the new corner, retaining its artwork and angle.
bool __cdecl draw_compass(Object map)
{
    if (!custom_panel()) return false;
    Object panel=at<Object>(map), compass=panel ? at<Object>(panel,220) : 0;
    if (!compass) return false;
    Object table=at<Object>(compass);
    using Position=void(__thiscall *)(Object,float,float);
    auto move=at<Position>(table,148);
    float x=at<float>(compass,100), y=at<float>(compass,104);
    const float base=sm2ui::native::map_legend_open() ? detail : foot;
    move(compass,320.f-half_width()+33.f,base-29.f);
    at<void(__thiscall *)(Object)>(table,68)(compass);
    move(compass,x,y);
    return true;
}

// 1FD150 has already queued the city pins and district names. Its remaining draw
// calls submit the old layout, clock and footer as a group. No game state is advanced here.
__declspec(naked) void map_panel()
{
    __asm {
        pushad
        push edi
        call draw_compass
        add esp,4
        test al,al
        popad
        jz native_panel
        push 01FD268h
        ret
    native_panel:
        mov edi,[edi]
        push 0
        mov ecx,edi
        push 01FD233h
        ret
    }
}

float *project_pin(float *out, const float *world)
{
    project(out,world);
    Object map = city_map();
    const unsigned frame = g_frame_count.load();
    if (map && (sampled_frame!=frame || sampled_map!=map)) {
        Object scene = at<Object>(0x50BDF0);
        memcpy(clip,reinterpret_cast<void *>(scene+192),sizeof(clip));
        sampled_map=map;
        sampled_frame=frame;
        sampled_zoom=at<int>(map,20188);
    }
    // NGL returns an X inside its 640-pixel render target. The FE then centres a
    // 4:3 canvas inside that target. Undo that conversion for the anchor only.
    if (g_cfg.widescreen) out[0] = 320.f + (out[0]-320.f)*(4.f/3.f);
    return out;
}

float *__cdecl project_label(float *out, const float *world)
{
    Object map = city_map();
    if (map && at<unsigned char>(map,20473) && at<unsigned char>(map,20474))
        return project_pin(out,world);
    return project(out,world);
}

// Intersect the pointer ray with the street plane using the exact native city scene matrix.
bool street(float x,float y,Point &p)
{
    const double nx = (x-320.)/(g_cfg.widescreen ? 1280./3. : 320.), ny = 1.-y/240.;
    const double a=clip[0]-nx*clip[3], b=clip[8]-nx*clip[11], c=nx*clip[15]-clip[12];
    const double d=clip[1]-ny*clip[3], e=clip[9]-ny*clip[11], f=ny*clip[15]-clip[13];
    const double det=a*e-b*d;
    if (std::abs(det)<1.e-8) return false;
    p={(c*e-b*f)/det,(a*f-c*d)/det};
    return std::isfinite(p.x) && std::isfinite(p.z);
}

void __fastcall map_input(Object map, void *, float dt)
{
    reinterpret_cast<void(__thiscall *)(Object,float)>(0x1FDBD0)(map,dt);
    Point move = pan;
    pan={};
    if ((!move.x && !move.z) || sampled_map!=map || at<unsigned char>(map,20472)
            || sampled_zoom!=at<int>(map,20188) || dt<=0) return;
    Object cam=at<Object>(at<Object>(0x4F6EA8),152);
    const float *m=at<const float *>(cam,48);
    // Supply this frame's two native pan axes. The game applies its radial clamp
    // and updates both the eye and the look-at before drawing any city geometry.
    const double det=m[0]*m[6]-m[2]*m[4];
    if (std::abs(det)<1.e-6) return;
    at<float>(map,20184) += float((move.x*m[6]-move.z*m[4])/(150.*dt*det));
    at<float>(map,20180) -= float((m[0]*move.z-m[2]*move.x)/(150.*dt*det));
}
}
bool drag(float x0,float y0,float x1,float y1)
{
    if (!installed || !sampled_map || g_frame_count.load()-sampled_frame>2) return false;
    Point a,b;
    if (!street(x0,y0,a) || !street(x1,y1,b)) return false;
    pan.x += a.x-b.x;
    pan.z += a.z-b.z;
    return true;
}
void cancel_drag() { sampled_map=0; pan={}; }

bool project_objective(float *out, float x, float y, float z, int entity, uint8_t *offscreen)
{
    Object map=city_map();
    if (!installed || !map || !at<uint8_t>(map,20473) || !at<uint8_t>(map,20474)) return false;
    const float world[]={x,y,z,1};
    float point[4];
    project_pin(point,world);
    const bool behind=!(point[2]>0);
    if (behind) {
        // A high target above the map camera still has a bearing on the city map.
        const float street_point[]={x,at<float>(map,20136),z,1};
        project_pin(point,street_point);
    }
    if (!std::isfinite(point[0]) || !std::isfinite(point[1]) || !(point[2]>0)) return false;
    // Preserve the POI's actual object offset. Clamp along its bearing only once it
    // leaves the usable page. The caller owns a three-float output, unlike NGL's four.
    const bool modern=custom_panel();
    const float limit_x=half_width()-(modern ? 12.f : 66.f);
    const float dy=point[1]-240.f;
    const float limit_y=modern ? (dy<0 ? 240.f-top_end-12 : (sm2ui::native::map_legend_open()?detail:foot)-252.f) : 184.f;
    const float dx=point[0]-320.f;
    const float edge_scale=std::max(std::fabs(dx)/limit_x,std::fabs(dy)/limit_y);
    const float scale=behind && edge_scale>.0001f ? edge_scale : std::max(1.f,edge_scale);
    out[0]=320.f+dx/scale; out[1]=240.f+dy/scale; out[2]=point[2];
    *offscreen=behind || edge_scale>1.f;
    if (g_cfg.ws_audit && !(g_frame_count.load()%5)) {
        logf("[map-poi] frame=%u entity=%08x world=%.4f,%.4f,%.4f pin=%.4f,%.4f depth=%.2f edge=%d",
             g_frame_count.load(),entity,x,y,z,out[0],out[1],out[2],int(*offscreen));
        static unsigned audit_frame=~0u;
        if (sampled_frame!=audit_frame) {
            audit_frame=sampled_frame;
            logf("[map-matrix] frame=%u clip=%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g",
                audit_frame,clip[0],clip[1],clip[2],clip[3],clip[4],clip[5],clip[6],clip[7],
                clip[8],clip[9],clip[10],clip[11],clip[12],clip[13],clip[14],clip[15]);
        }
    }
    return true;
}

// The full-screen map is up or moving in or out: byte 20473 while it is up, 20472 while its camera moves.
bool open()
{
    if (!g_cfg.known_build) return false;
    __try {
        const Object map = city_map();
        return map && (at<unsigned char>(map,20472) || at<unsigned char>(map,20473));
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

Readout readout()
{
    Object map=city_map();
    const int metres=map ? int(std::lround(at<float>(map,20124))) : 0;
    const unsigned seconds=reinterpret_cast<unsigned(__cdecl *)()>(0x2A8140)();
    return {metres,int(seconds/60)};
}

void install()
{
    struct Site { Object site, expected, replacement; };
    const Site sites[]={{0x1FC876,0x344960,(Object)project_pin}, {0x1E9E68,0x344960,(Object)project_label},
                        {0x20ADC8,0x1FDBD0,(Object)map_input},
                        {0x203A51,0x1FDFA0,(Object)sm2hud::project_objective}};
    const uint8_t panel_code[]={0x8b,0x3f,0x6a,0,0x8b,0xcf};
    auto *panel=reinterpret_cast<uint8_t *>(0x1FD22D);
    if (memcmp(panel,panel_code,sizeof(panel_code))) {
        logf("[city-map] World map panel differs");
        return;
    }
    for (auto s:sites) if (at<uint8_t>(s.site)!=0xe8 || s.site+5+at<uint32_t>(s.site,1)!=s.expected) {
        logf("[city-map] World call differs at %06x",s.site);
        return;
    }
    for (auto s:sites) {
        uint32_t rel=uint32_t(s.replacement-s.site-5);
        memcpy(reinterpret_cast<void *>(s.site+1),&rel,4);
        FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void *>(s.site),5);
    }
    panel[0]=0xe9;
    uint32_t jump=uint32_t((Object)map_panel-(Object)panel-5);
    memcpy(panel+1,&jump,4); panel[5]=0x90;
    FlushInstructionCache(GetCurrentProcess(),panel,sizeof(panel_code));
    installed=true;
}
}
