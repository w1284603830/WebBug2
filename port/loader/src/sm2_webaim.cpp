// World retail XBE. Scope crosshair targeting to the player's web and melee actions.
#include "common.h"
#include "sm2_camera.h"
#include "sm2_webaim.h"
#include "sm2_menu.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace sm2web {
namespace {
using Obj = uint8_t *;
struct Vec { float x, y, z; };
struct Ray { Vec eye, dir; };
template<class T> T at(Obj o, unsigned n) { return *reinterpret_cast<T *>(o + n); }
Obj global(uintptr_t a) { return *reinterpret_cast<Obj *>(a); }
template<class F> F slot(Obj o, unsigned n) { return at<F>(at<Obj>(o, 0), n); }
using Getter = Obj (__thiscall *)(Obj);
using Predicate = uint8_t (__thiscall *)(Obj);
using Point = Vec *(__thiscall *)(Obj);
using Resolve = Obj (__thiscall *)(const uint32_t *);
using Select = uint32_t *(__thiscall *)(Obj, uint32_t *, int, int);
using Score = double (__thiscall *)(Obj, Obj, float, float, int);
using Cast = uint8_t (__cdecl *)(const Vec *, const Vec *, Obj, uint32_t, Vec *, Vec *, Obj *, Obj *, Obj *);
const auto select_native = reinterpret_cast<Select>(0x1725C0);
const auto score_native = reinterpret_cast<Score>(0x156DE0);
const auto pos = reinterpret_cast<Point>(0x119D0);
const auto resolve = reinterpret_cast<Resolve>(0x2880F0);
const auto cast = reinterpret_cast<Cast>(0x2A6CB0);
constexpr float kCosSquared = 0.9924038765f; // cos(5 degrees)^2
bool installed;
std::atomic<bool> pad_source, modifier_down;
std::atomic<uint32_t> attack_input{~0u};
uint32_t shots;

Obj hero() { Obj w = global(0x4F6EA8); return w ? at<Obj>(w, 428) : nullptr; }
Vec difference(Vec a, Vec b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
float dot(Vec a, Vec b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Vec along(const Ray &r, float length)
{
    return {r.eye.x+r.dir.x*length, r.eye.y+r.dir.y*length, r.eye.z+r.dir.z*length};
}
bool get_ray(Ray &ray)
{
    const float *m = sm2camera::presented_view(sm2mouse::owned_view());
    if (!m || !*reinterpret_cast<uint8_t *>(0x4B1B70) || sm2menu::blocking()) return false;
    Obj g = global(0x500E90), ui = global(0x4F6AE0), hud = global(0x4F6ADC), scene = global(0x4F6AE8);
    if (!g || !ui || !hud || !scene || g[487] || g[498] || scene[30] || at<int>(ui, 24) >= 0 || ui[99]) return false;
    Obj lock = at<Obj>(hud, 52), page = at<Obj>(hud, 84);
    if (!lock || lock[44] || (page && (page[20472] || page[20473]))) return false;
    float slope = 0;
    if (!sm2camera::aim_slope(slope)) return false;
    ray = {{m[12], m[13], m[14]}, {m[8]+slope*m[4], m[9]+slope*m[5], m[10]+slope*m[6]}};
    float norm = std::sqrt(dot(ray.dir, ray.dir));
    if (!(norm > 0.001f)) return false;
    ray.dir = {ray.dir.x/norm, ray.dir.y/norm, ray.dir.z/norm};
    return true;
}

// The hero entity's actor (+260) owns the goal list searched by sub_26AF0.
// Reacquire SPIDERMANX per query so a level change cannot leave a dangling controller.
Obj controller(Obj h)
{
    if (!h || !slot<Predicate>(h, 256)(h)) return nullptr;
    Obj actor = slot<Getter>(h, 260)(h);
    Obj list = actor ? at<Obj>(actor, 72) : nullptr;
    if (!list) return nullptr;
    auto end = at<Obj *>(list, 8);
    for (auto p = at<Obj *>(list, 4); p != end; ++p)
        if (*p && at<uintptr_t>(*p, 0) == 0x462EB8 && at<Obj>(*p, 4) == actor) return *p;
    return nullptr;
}
struct Query {
    Obj hero;
    Ray ray;
    Vec origin;
    float range;
    bool trace;
    bool melee = false;
    Vec surface{};
};
// These calls run synchronously on the game thread inside selector cases 1 and 2.
Query *query;

float melee_alignment(Obj entity, const Query &q)
{
    if (!entity || entity == q.hero) return -FLT_MAX;
    Vec offset = difference(*pos(entity), q.origin);
    if (dot(q.surface,q.surface)>.5f) {
        const Vec n=q.surface;
        auto tangent=[n](Vec v) {
            const float d=dot(n,v);
            return Vec{v.x-d*n.x,v.y-d*n.y,v.z-d*n.z};
        };
        Vec v=tangent(offset), aim=tangent(q.ray.dir);
        if (dot(aim,aim)<.0076f) {
            const float *pose=at<float *>(q.hero,48);
            aim=tangent({pose[8],pose[9],pose[10]});
        }
        const float d=std::sqrt(dot(v,v)*dot(aim,aim));
        if (d<.001f) return -FLT_MAX;
        const float cosine=dot(v,aim)/d;
        return cosine>=.45f ? cosine : -FLT_MAX;
    }
    float length = std::hypot(offset.x, offset.z) * std::hypot(q.ray.dir.x, q.ray.dir.z);
    if (length < .001f) return -FLT_MAX;
    float cosine = (offset.x*q.ray.dir.x + offset.z*q.ray.dir.z) / length;
    // Use character-to-target bearings for strikes at arm's length. Camera parallax
    // would otherwise rank a target behind the shoulder above an enemy straight ahead.
    return cosine >= .45f ? cosine : -FLT_MAX;
}
float alignment(Obj entity)
{
    if (query->melee) return melee_alignment(entity, *query);
    if (!entity || entity == query->hero) return -FLT_MAX;
    Vec point = *pos(entity);
    Vec offset = difference(point, query->origin);
    if (!(dot(offset, offset) <= query->range * query->range)) return -FLT_MAX;
    // The same body point that targeted impact web and normal web FX use (not the actor's feet).
    if (slot<Predicate>(entity, 80)(entity) && slot<Predicate>(entity, 256)(entity))
        reinterpret_cast<Vec *(__cdecl *)(Vec *, Obj, int)>(0x1DCA0)(&point, entity, 1);
    Vec v = difference(point, query->ray.eye);
    float depth = dot(v, query->ray.dir), len2 = dot(v,v);
    if (query->trace && len2>0) {
        float cosine=std::clamp(depth/std::sqrt(len2),-1.0f,1.0f);
        logf("[web-candidate] frame=%u name=%.32s point=%.5f,%.5f,%.5f angle=%.3f distance=%.3f",
             g_frame_count.load(), reinterpret_cast<char *>(entity+16), point.x,point.y,point.z,
             std::acos(cosine)*57.2957795f,std::sqrt(dot(offset,offset)));
    }
    if (!(depth > 0 && len2 > 0 && depth*depth >= kCosSquared*len2)) return -FLT_MAX;
    return depth*depth / len2;
}

double __fastcall web_score(Obj ctl, void *, Obj entity, float angle_weight, float distance_weight, int stick)
{
    double native = score_native(ctl, entity, angle_weight, distance_weight, stick);
    if (!query || native <= -FLT_MAX) return native; // self, invalid location and zero target priority stay excluded
    return alignment(entity);
}
double __fastcall melee_score(Obj ctl, void *, Obj entity, float aw, float dw, int stick)
{
    if (!query || !query->melee) return score_native(ctl, entity, aw, dw, stick);
    float bearing = melee_alignment(entity, *query);
    if (bearing < 0) return -FLT_MAX;
    // Distance and native target priority come from the same selector. It still
    // enforces its own reach, line of sight, actor class and damageability.
    double priority = score_native(ctl, entity, 0, 1, 0);
    return priority > 0 ? priority * bearing * bearing * bearing : -FLT_MAX;
}
// Only the first fetch on each native early-out is filtered. An off-centre focus/grab falls
// through to the normal candidate list, with all its faction, range and obstruction tests.
template<unsigned Offset> Obj __fastcall focus(Obj actor, void *)
{
    Obj found = slot<Getter>(actor, Offset)(actor);
    if (!query || !found) return found;
    Obj entity = Offset == 316 ? at<Obj>(found, 4) : found;
    return alignment(entity) > 0 ? found : nullptr;
}

uint32_t pick(Obj ctl, int type, int flags, const Ray &ray, float &range, bool trace=false)
{
    Obj actor = at<Obj>(ctl, 4);
    Obj h = at<Obj>(actor, 4);
    if (type == 1) {
        Obj settings = slot<Getter>(actor, 436)(actor);
        range = settings ? at<float>(settings, 96) : 0;
    } else range = at<float>(ctl, 1548);
    if (!(range > 0 && std::isfinite(range))) return 0;
    Query q{h, ray, *pos(h), range, trace};
    auto previous = query;
    query = &q;
    uint32_t handle = 0;
    select_native(ctl, &handle, type, flags);
    query = previous;
    return handle;
}

struct Aim { Obj controller{}, action{}; Ray ray{}; bool enabled{}; };
Aim normal, impact;
Ray presented_ray;
uint32_t presented_frame;
bool presented_owned;
bool shot_ray(Ray &ray)
{
    if (!get_ray(ray)) return false;
    // World motion can update the camera's translation between Present and the input poll.
    // The player clicked the picture already on screen. Keep the live ownership checks.
    if (presented_owned && g_frame_count.load() - presented_frame <= 1) ray = presented_ray;
    return true;
}
bool mouse_attack_recent()
{
    uint32_t last = attack_input.load();
    return last != ~0u && g_frame_count.load() - last <= 20;
}
bool melee_owner(Obj ctl, bool active)
{
    Obj h = hero();
    if (!sm2camera::action_owned(h,active) || !ctl || at<uintptr_t>(ctl,0) != 0x462EB8) return false;
    Obj actor = at<Obj>(ctl,4);
    return actor && at<Obj>(actor,4) == h && !ctl[1999] && !slot<Getter>(actor,316)(actor);
}
uint32_t melee_target(Obj ctl, const Ray &ray, int flags = 0, bool wall_attack = false)
{
    Obj h = hero();
    Query q{h, ray, *pos(h), 0, false, true};
    sm2camera::wall_normal(h,q.surface.x,q.surface.y,q.surface.z,wall_attack);
    Query *previous = query;
    query = &q;
    uint32_t handle = 0;
    select_native(ctl, &handle, 4, flags);
    query = previous;
    Obj target = handle ? resolve(&handle) : nullptr;
    return melee_alignment(target,q) > 0 ? handle : 0;
}
struct Strike {
    Obj action{}, move{};
    Vec aim{};
    ULONGLONG until{};
    bool contact{};
    bool wall{};
};
Strike strike;

// The action object is shared by all blows in a queued combo. Each accepted move
// gets a new target before the native animation and hit logic consume +344.
void steer_strike(Obj action, const Ray &ray, const char *phase)
{
    Obj ctl = at<Obj>(action,20);
    uint32_t old = at<uint32_t>(action,344);
    uint32_t target = melee_target(ctl,ray,0,strike.wall);
    *reinterpret_cast<uint32_t *>(action+344) = target;
    sm2camera::face_action(hero(),ray.dir.x,ray.dir.y,ray.dir.z,phase,strike.wall);
    strike.aim = ray.dir;
    if (g_cfg.mouse_trace) {
        Obj e = target ? resolve(&target) : nullptr;
        logf("[strike] frame=%u phase=%s move=%08x from=%08x to=%08x name=%.32s",g_frame_count.load(),phase,
             (unsigned)at<uintptr_t>(action,336),old,target,e ? reinterpret_cast<char *>(e+16) : "-");
    }
}
Obj __stdcall begin_attack(Obj ctl, uint32_t explicit_target)
{
    Obj action = reinterpret_cast<Obj(__cdecl *)(Obj)>(0x90690)(ctl);
    if (strike.action == action) strike = {};
    if (!explicit_target && mouse_attack_recent() && melee_owner(ctl,false)) {
        strike = {action};
        Vec n{};
        strike.wall=sm2camera::wall_normal(hero(),n.x,n.y,n.z,false);
    }
    return action;
}
// At World 179F10 the caller's second argument is the explicitly scripted
// target. Keep it native even if a mouse button happens to be down this tick.
__declspec(naked) void begin_player_attack()
{
    __asm {
        push dword ptr [esp+58h]
        push dword ptr [esp+8]
        call begin_attack
        ret
    }
}
using BeginMove = int (__thiscall *)(Obj,int,int);
int __fastcall begin_move(Obj action, void *, int first, int changed)
{
    if (first && action == strike.action && strike.move) strike = {};
    if (action == strike.action) {
        Obj move = at<Obj>(action,336);
        Ray ray;
        if (move && !(at<uint32_t>(move,112) & 0x2000) && attack_input.load() != ~0u &&
            melee_owner(at<Obj>(action,20),true) && shot_ray(ray)) {
            uint32_t old = at<uint32_t>(action,344);
            strike.move = move;
            strike.contact = false;
            strike.until = GetTickCount64() + 150;
            steer_strike(action,ray,first ? "attack" : "combo");
            changed |= old != at<uint32_t>(action,344);
        } else strike.until = 0;
    }
    return reinterpret_cast<BeginMove>(0xFB1E0)(action,first,changed);
}
int __fastcall attack_tick(Obj action, void *, int dt)
{
    if (g_cfg.mouse_trace && action == strike.action && strike.move == at<Obj>(action,336) &&
        !strike.contact && action[476]) {
        strike.contact = true;
        uint32_t handle=at<uint32_t>(action,344);
        Obj target=handle ? resolve(&handle) : nullptr;
        logf("[strike-contact] frame=%u target=%08x name=%.32s",g_frame_count.load(),handle,
             target ? reinterpret_cast<char *>(target+16) : "-");
    }
    if (action == strike.action && strike.until) {
        Obj ctl = at<Obj>(action,20);
        Obj h = hero();
        // The native contact flags latch on a hit. Stop on the opening of the
        // hit window as well, including a missed blow or a paired animation.
        if (GetTickCount64() > strike.until || strike.move != at<Obj>(action,336) || action[470] ||
            action[474] || action[476] || !h || (at<uint32_t>(h,104) & 0x02000000) ||
            attack_input.load() == ~0u || !melee_owner(ctl,true)) {
            strike.until = 0;
        } else {
            Ray ray;
            if (!shot_ray(ray)) strike.until = 0;
            else {
                float d = std::atan2(ray.dir.x*strike.aim.z - ray.dir.z*strike.aim.x,
                                     ray.dir.x*strike.aim.x + ray.dir.z*strike.aim.z);
                if (strike.wall ? dot(ray.dir,strike.aim)<.9996875f : std::fabs(d)>.025f)
                    steer_strike(action,ray,"windup");
            }
        }
    }
    return reinterpret_cast<int(__thiscall *)(Obj,int)>(0x69450)(action,dt);
}
// Run the original selector exactly once per actual action. The fallback returns through a
// tail jump so all the entry registers, flags and original stack arguments reach the XBE.
bool __stdcall select_action(Obj ctl, uint32_t *out, int type, int flags)
{
    if (type == 4) {
        Ray ray;
        if (!mouse_attack_recent() || !melee_owner(ctl,true) || !shot_ray(ray)) return false;
        *out = melee_target(ctl,ray,flags);
        return true;
    }
    Aim &aim = type == 1 ? impact : normal;
    aim = {};
    aim.controller = ctl;
    Obj actor = at<Obj>(ctl, 4);
    bool owned = !pad_source && actor && at<Obj>(actor,4) == hero() && shot_ray(aim.ray);
    if (owned && sm2camera::action_owned(hero()))
        sm2camera::face_action(hero(),aim.ray.dir.x,aim.ray.dir.y,aim.ray.dir.z,"web");
    if (!g_cfg.web_aim_crosshair || !owned) {
        if (g_cfg.mouse_trace) logf("[web-select] frame=%u kind=%d mode=game pad=%d", g_frame_count.load(), type, int(pad_source.load()));
        return false;
    }
    aim.enabled = true;
    float range = 0;
    if (g_cfg.mouse_trace) {
        // Compare the two selectors on this same moving actor, camera and game tick.
        // Only the result picked below is given to the action state machine.
        uint32_t original = 0;
        select_native(ctl, &original, type, flags);
        Obj native = resolve(&original);
        logf("[web-reference] frame=%u kind=%d target=%.32s handle=%08x",g_frame_count.load(),type,
             native ? reinterpret_cast<char *>(native+16) : "-",original);
    }
    *out = pick(ctl, type, flags, aim.ray, range, g_cfg.mouse_trace);
    if (g_cfg.mouse_trace) {
        Obj target = resolve(out);
        logf("[web-select] frame=%u kind=%d mode=crosshair target=%.32s handle=%08x range=%.3f eye=%.5f,%.5f,%.5f dir=%.7f,%.7f,%.7f",
            g_frame_count.load(), type, target ? reinterpret_cast<char *>(target + 16) : "-", *out, range,
            aim.ray.eye.x, aim.ray.eye.y, aim.ray.eye.z, aim.ray.dir.x, aim.ray.dir.y, aim.ray.dir.z);
    }
    return true;
}
__declspec(naked) void select_entry()
{
    __asm {
        pushfd
        pushad
        push dword ptr [esp+48]
        push dword ptr [esp+48]
        push dword ptr [esp+48]
        push ecx
        call select_action
        test al,al
        jz original
        popad
        popfd
        mov eax,[esp+4]
        ret 12
    original:
        popad
        popfd
        jmp dword ptr [select_native]
    }
}
Obj __cdecl new_tie(Obj ctl)
{
    Obj action = reinterpret_cast<Obj (__cdecl *)(Obj)>(0x18AD20)(ctl);
    normal.action = normal.controller == ctl ? action : nullptr;
    return action;
}

void note_shot(int kind, Obj entity, bool aimed, const Vec &end, Obj physics)
{
    ++shots;
    if (g_cfg.mouse_trace)
        logf("[web-shot] frame=%u kind=%d mode=%s target=%.32s end=%.5f,%.5f,%.5f state=%d",
             g_frame_count.load(), kind, aimed ? "crosshair" : "game",
             entity ? reinterpret_cast<char *>(entity+16) : "-", end.x,end.y,end.z,physics ? at<int>(physics,6340) : -1);
}
bool still_owned(const Aim &aim)
{
    Ray live;
    return aim.enabled && g_cfg.web_aim_crosshair && !pad_source && get_ray(live);
}
const Ray *tie_ray; // only set around a WEB_TIE event, including its native collision and FX
using Spawn = Obj (__thiscall *)(Obj, Obj, int);
Obj __stdcall fire_tie(Obj action, Obj physics, Obj entity, int hand)
{
    bool aimed = normal.action == action && still_owned(normal);
    auto saved = tie_ray;
    tie_ray = aimed && !entity ? &normal.ray : nullptr;
    Obj web = reinterpret_cast<Spawn>(0x143390)(physics, entity, hand);
    tie_ray = saved;
    note_shot(2, entity, aimed, at<Vec>(web,16), physics);
    return web;
}
// The tie state machine keeps the action object in ESI and the owner physics in ECX.
__declspec(naked) void tie_entry()
{
    __asm {
        push dword ptr [esp+8]
        push dword ptr [esp+8]
        push ecx
        push esi
        call fire_tie
        ret 8
    }
}
uint8_t __cdecl tie_cast(const Vec *start, Vec *end, Obj region, uint32_t mask, Vec *hit, Vec *normal_out,
                         Obj *area, Obj *entity, Obj *material)
{
    if (tie_ray) {
        // The mesh still starts at the animated wrist. Trace the displayed ray so nearby
        // floors and walls receive the impact at the point underneath the centre dot.
        start = &tie_ray->eye;
        *end = along(*tie_ray, 30);
    }
    uint8_t result = cast(start, end, region, mask, hit, normal_out, area, entity, material);
    if (tie_ray && g_cfg.mouse_trace)
        logf("[web-ray] frame=%u length=30 requested=%.5f,%.5f,%.5f hit=%u",
             g_frame_count.load(),end->x,end->y,end->z,result);
    return result;
}
using ImpactPoint = int (__thiscall *)(Obj, Obj, const Vec *, int);
using ImpactEntity = int (__thiscall *)(Obj, Obj, Obj, int);
int __fastcall impact_point(Obj web, void *, Obj owner, const Vec *end, int flags)
{
    bool aimed = still_owned(impact);
    Vec point = aimed ? along(impact.ray, 1000) : *end;
    int result = reinterpret_cast<ImpactPoint>(0xE0860)(web, owner, &point, flags);
    note_shot(1, nullptr, aimed, point, impact.controller ? at<Obj>(impact.controller,1456) : nullptr);
    return result;
}
int __fastcall impact_target(Obj web, void *, Obj owner, Obj entity, int flags)
{
    int result = reinterpret_cast<ImpactEntity>(0xE9FD0)(web, owner, entity, flags);
    note_shot(1, entity, still_owned(impact), at<Vec>(web,56), impact.controller ? at<Obj>(impact.controller,1456) : nullptr);
    return result;
}

struct Hook { uintptr_t site, original, replacement; unsigned slot; };
} // namespace

void input(bool key, bool pad, bool modifier, bool key_attack, bool pad_attack)
{
    if (key || pad) pad_source = pad;
    if (key_attack || pad_attack) attack_input = pad_attack ? ~0u : g_frame_count.load();
    modifier_down = modifier;
}
Reticle reticle()
{
    presented_owned = installed && get_ray(presented_ray);
    presented_frame = g_frame_count.load()+1;
    if (!presented_owned || !g_cfg.crosshair) return {false,false,shots};
    uint32_t target = 0;
    Obj ctl = controller(hero());
    float range = 0;
    if (ctl) target = pick(ctl, modifier_down ? 1 : 2, 0, presented_ray, range);
    return {true,target != 0,shots};
}
void install()
{
    const Hook hooks[] = {
        {0x179BC3,0x1725C0,(uintptr_t)select_entry}, {0x179F10,0x90690,(uintptr_t)begin_player_attack},
        {0xFF0D0,0xFB1E0,(uintptr_t)begin_move}, {0x10F378,0xFB1E0,(uintptr_t)begin_move},
        {0x10D083,0x69450,(uintptr_t)attack_tick}, {0x173B46,0,(uintptr_t)focus<276>,276},
        {0x173DD8,0x156DE0,(uintptr_t)melee_score}, {0x173DFD,0x156DE0,(uintptr_t)melee_score},
        {0x173FC2,0x156DE0,(uintptr_t)melee_score},
        {0x179959,0x1725C0,(uintptr_t)select_entry}, {0x17554A,0x1725C0,(uintptr_t)select_entry},
        {0x172B14,0x156DE0,(uintptr_t)web_score}, {0x172F66,0x156DE0,(uintptr_t)web_score},
        {0x173346,0x156DE0,(uintptr_t)web_score}, {0x1734D5,0x156DE0,(uintptr_t)web_score},
        {0x172820,0,(uintptr_t)focus<276>,276}, {0x172BEF,0,(uintptr_t)focus<276>,276},
        {0x172B66,0,(uintptr_t)focus<316>,316}, {0x17995F,0x18AD20,(uintptr_t)new_tie},
        {0x175D11,0x143390,(uintptr_t)tie_entry}, {0x175D3E,0x143390,(uintptr_t)tie_entry},
        {0x1762AF,0x143390,(uintptr_t)tie_entry}, {0x17689B,0x143390,(uintptr_t)tie_entry},
        {0x177598,0x143390,(uintptr_t)tie_entry}, {0x177C4B,0x143390,(uintptr_t)tie_entry},
        {0x1422C8,0x2A6CB0,(uintptr_t)tie_cast}, {0x175630,0xE0860,(uintptr_t)impact_point},
        {0x17556D,0xE9FD0,(uintptr_t)impact_target}
    };
    for (auto h : hooks) {
        Obj p = reinterpret_cast<Obj>(h.site);
        bool match = h.slot ? p[0]==0xFF && p[1]==0x92 && at<uint32_t>(p,2)==h.slot
                            : p[0]==0xE8 && h.site+5+at<uint32_t>(p,1)==h.original;
        if (!match) { logf("sm2: web aim signature mismatch at %08x", h.site); return; }
    }
    for (auto h : hooks) {
        Obj p = reinterpret_cast<Obj>(h.site);
        uint32_t offset = h.replacement-h.site-5;
        p[0]=0xE8;
        memcpy(p+1,&offset,4);
        if (h.slot) p[5]=0x90;
        FlushInstructionCache(GetCurrentProcess(),p,h.slot ? 6 : 5);
    }
    installed = true;
    logf("sm2: mouse web aim ready (World, 5 degree half-angle)");
}
}
