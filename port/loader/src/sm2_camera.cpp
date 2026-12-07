// World XBE. Apply framing to the displayed follow camera after native collision and input.
#include "sm2_camera.h"
#include "common.h"
#include "sm2_menu.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwchar>

namespace sm2camera
{
namespace
{
using Object = unsigned char *;
template <class T> T &field(Object obj, unsigned n)
{
    return *reinterpret_cast<T *>(obj + n);
}
Object global(uintptr_t address)
{
    return *reinterpret_cast<Object *>(address);
}
template <class F> F slot(Object obj, unsigned n)
{
    return field<F>(field<Object>(obj, 0), n);
}
struct Vec
{
    float x, y, z;
};
struct alignas(16) Pose
{
    float a[16];
};
Vec add(Vec a, Vec b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec sub(Vec a, Vec b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec times(Vec a, float s)
{
    return {a.x * s, a.y * s, a.z * s};
}
float dot(Vec a, Vec b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
float length(Vec v)
{
    return std::sqrt(dot(v, v));
}
Vec cross(Vec a, Vec b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec unit(Vec a)
{
    float n = length(a);
    return n > 1e-6f ? times(a, 1 / n) : Vec{};
}
Vec row(const Pose &p, unsigned i)
{
    return {p.a[i], p.a[i + 1], p.a[i + 2]};
}
void set_row(Pose &p, unsigned i, Vec v)
{
    p.a[i] = v.x;
    p.a[i + 1] = v.y;
    p.a[i + 2] = v.z;
}
using GetObject = Object(__thiscall *)(Object);
using Draw = int(__thiscall *)(Object);
using Lens = double(__thiscall *)(Object);
constexpr float degrees = 57.2957795131f;
struct Framing
{
    float up = 0, distance = 1, height = 0, shoulder = 0, min_range = 0;
    bool operator==(const Framing &) const = default;
};
struct Overrides
{
    float up = NAN, height = NAN, shoulder = NAN, raised_distance = NAN, fov = 0;
    bool trace = false;
} debug;
Framing requested()
{
    const bool raised = g_cfg.cam_framing == 1, shoulder = g_cfg.cam_framing == 2;
    const bool modern = raised && (g_cfg.mouse_look || g_cfg.camera_options.projection == Projection::HorPlus);
    const float arm = raised && std::isfinite(debug.raised_distance) ? debug.raised_distance : modern ? 1.45f : 1.f;
    return {std::isfinite(debug.up) ? debug.up : modern ? 1.65f : (raised || shoulder ? 1.f : 0.f), g_cfg.cam_distance * arm,
            std::isfinite(debug.height) ? debug.height : modern ? 1.35f : (raised || shoulder ? .8f : 0.f),
            std::isfinite(debug.shoulder) ? debug.shoulder : (shoulder ? 0.75f : 0.0f), raised ? 4.4f : 0.f};
}

// Rendering stops inside the pause overlay. Start from the last displayed settings on the
// first draw that observes an edit, so time spent in the menu never skips the transition.
using Clock = std::chrono::steady_clock;
struct Transition
{
    Framing start, current, target;
    Clock::time_point changed;
    float progress = 1;
    explicit Transition(Framing initial) : start(initial), current(initial), target(initial)
    {
    }
    void update(Framing next)
    {
        if (target == next && progress == 1)
            return;
        auto now = Clock::now();
        if (target != next)
        {
            start = current;
            target = next;
            changed = now;
        }
        progress = std::min(1.0f, std::chrono::duration<float>(now - changed).count() / 0.25f);
        if (progress == 1)
        {
            current = target;
            return;
        }
        float t = progress * progress * (3 - 2 * progress);
        current = {std::lerp(start.up, target.up, t), std::lerp(start.distance, target.distance, t),
                   std::lerp(start.height, target.height, t), std::lerp(start.shoulder, target.shoulder, t),
                   std::lerp(start.min_range, target.min_range, t)};
    }
};
struct Frame
{
    Object camera{}, role{}, subject{};
    Pose pose{};
    uint32_t number{};
    bool composed{};
    float tan_vertical{};
} display;
Object rendering;
float applied_fov, native_fov;
float projection_aspect, projection_x, projection_y;
Object lens_scene;
float guest_height_ratio = .75f, negative_height_ratio = -.75f;
bool wide_lens;
bool checked_optics;
void install_optics();
constexpr float pi = 3.14159265358979323846f;

bool modern_lens()
{
    const auto &c = g_cfg.camera_options;
    return c.projection == Projection::HorPlus ||
           (c.projection == Projection::Auto && (g_cfg.mouse_look || c.view != 90));
}

// The retail camera uses these same candidate lists, collision filter and sphere test
// at 0x15A152-0x15A19D. Release every list to the game's own pool.
bool geometry(Object cam, Vec point, float radius)
{
    using Build = Object(__cdecl *)(const Vec *, float, uint32_t, const void *);
    using Test = unsigned char(__cdecl *)(Object, const Vec *, float, Vec *, Vec *);
    Object list = reinterpret_cast<Build>(0x26D990)(&point, radius, field<uint32_t>(cam, 2696),
                                                    reinterpret_cast<void *>(0x4B1490));
    Vec hit{}, normal{};
    bool result = reinterpret_cast<Test>(0x2723D0)(list, &point, radius, &hit, &normal) != 0;
    reinterpret_cast<void(__cdecl *)(Object *)>(0x24B660)(&list);
    return result;
}

// The bounding sphere contains the complete swept eye sphere over this interval.
// Empty intervals are accepted in one query. Only occupied intervals are subdivided,
// in travel order, and the eye stops on the safe side of the first contact.
float clear_fraction(Object cam, Vec start, Vec delta, float distance, float radius, float lo, float hi)
{
    const float half = (hi - lo) * 0.5f, mid = lo + half;
    if (!geometry(cam, add(start, times(delta, mid)), radius + distance * half))
        return hi;
    if (distance * half < 0.015f)
        return lo;
    float first = clear_fraction(cam, start, delta, distance, radius, lo, mid);
    return first < mid ? first : clear_fraction(cam, start, delta, distance, radius, mid, hi);
}

// Ignore authored shots even if the old player entity is still alive.
Object live_mode(Object game, Object &cam, Object &hero)
{
    Object w = global(0x4F6EA8), scene = global(0x4F6AE8), ui = global(0x4F6AE0), hud = global(0x4F6ADC);
    if (!w || !game || !scene || !ui || !hud || !game[494] || game[487] || game[498] || scene[30] ||
        field<int>(ui, 24) >= 0 || ui[99] || sm2menu::blocking())
        return nullptr;
    cam = field<Object>(game, 84);
    hero = field<Object>(w, 428);
    if (!cam || !hero || cam != field<Object>(w, 444) || field<uintptr_t>(cam, 0) != 0x4629F8 ||
        hero != field<Object>(cam, 364) || !cam[2352] || cam[2702] || field<Object>(cam, 160))
        return nullptr;
    Object lock = field<Object>(hud, 52), page = field<Object>(hud, 84);
    if (!lock || lock[44] || (page && (page[20472] || page[20473])))
        return nullptr;
    Object mode = field<Object>(cam, 572);
    if (!mode)
        return nullptr;
    // Passive, manual, wall-follow and loop-swing. Everything else retains authored composition.
    for (unsigned s : {512u, 516u, 528u, 536u, 560u})
        if (mode == field<Object>(cam, s))
            return mode;
    return nullptr;
}

// Sample actual retail skeleton transforms for the contact sheets. Lookups are read-only,
// on the game thread and only for trace frames. No pointers are retained across levels.
Vec bone(Object hero, const char *name)
{
    uint32_t id[8]{};
    reinterpret_cast<void(__thiscall *)(void *, const char *, char)>(0x219E20)(id, name, 44);
    Object node = reinterpret_cast<Object(__thiscall *)(Object, const void *, int)>(0x19CF50)(hero, id, 1);
    if (!node)
        return {NAN, NAN, NAN};
    if (field<uint32_t>(node, 8) & 0x10000000)
        reinterpret_cast<void(__thiscall *)(Object)>(0x1AC0E0)(node);
    return row(*field<Pose *>(node, 48), 12);
}

double __fastcall lens(Object cam, void *)
{
    const auto original = reinterpret_cast<Lens>(0x260310);
    wide_lens = false;
    guest_height_ratio = .75f;
    negative_height_ratio = -.75f;
    const bool adjust = modern_lens() && (g_cfg.widescreen || g_cfg.camera_options.view != 90);
    if (!adjust && cam != rendering) return original(cam);
    Object world = global(0x4F6EA8), game = global(0x500E90), cutscene = global(0x4F6AE8);
    bool player = world && game && cam && game[494] && cutscene && !cutscene[30] &&
                  cam == field<Object>(world, 444) && cam == field<Object>(game, 84) &&
                  field<uintptr_t>(cam, 0) == 0x4629F8 && !field<Object>(cam, 160);
    Object scene = global(0x50BDF0);
    const float aspect = scene ? field<float>(scene, 524) : 0;
    const double native = original(cam);
    double output = native;
    if (player && std::isfinite(native) && native > 0 && native < pi && aspect > 1 && aspect <= 3) {
        if (debug.fov && cam == rendering) output = debug.fov / degrees;
        else if (adjust) {
            // Multiply the original focal-length ratio. Sprint, swing and height-driven zoom survive.
            const double scale = std::tan(g_cfg.camera_options.view * (3.141592653589793 / 360.0));
            output = 2 * std::atan(std::tan(native * .5) * scale * (g_cfg.widescreen ? aspect * .75 : 1.0));
            wide_lens = g_cfg.widescreen && aspect > 1.5f;
        }
        if (wide_lens) {
            guest_height_ratio = 1.f / aspect;
            negative_height_ratio = -guest_height_ratio;
        }
        if (cam == rendering) {
            native_fov = static_cast<float>(native) * degrees;
            applied_fov = static_cast<float>(output) * degrees;
            projection_aspect = aspect;
            lens_scene = scene;
            display.tan_vertical = static_cast<float>(std::tan(output * .5) / aspect);
        }
    }
    return output;
}

// Retail world markers are projected to a 640-wide 4:3 UI plane before the host centres that
// plane in the wide picture. Supply its equivalent 4:3 lens; the world frustum still uses the full angle.
void __fastcall hud_projection(Object matrix, void *, float angle, float ratio, float near_z, float far_z, float bias)
{
    if (wide_lens && ratio == .75f)
        angle = 2.f * std::atan(std::tan(angle * .5f) * (guest_height_ratio / .75f));
    using Matrix = void(__thiscall *)(Object, float, float, float, float, float);
    reinterpret_cast<Matrix>(0x2861E0)(matrix, angle, ratio, near_z, far_z, bias);
}

float *__stdcall observed_projection(float *m, float vertical, float aspect, float near_z, float far_z)
{
    using Build = float *(__stdcall *)(float *, float, float, float, float);
    auto result = reinterpret_cast<Build>(0x396DAB)(m, vertical, aspect, near_z, far_z);
    if (rendering && lens_scene && m == reinterpret_cast<float *>(lens_scene + 64) && m[5] > 0) {
        projection_x = m[0];
        projection_y = m[5];
    }
    return result;
}

// Retract to the safe point immediately, then release the extension over 350 ms.
struct ArmRecovery {
    Object camera{}, hero{}, mode{};
    Vec pivot{}, eye{};
    Clock::time_point time{};
    unsigned frame{};
    float applied = 1;

    float update(Object c, Object h, Object m, unsigned n, Vec p, Vec e, float limit) {
        const auto now = Clock::now();
        const float dt = std::chrono::duration<float>(now - time).count();
        // Native follow and manual orbit exchange ownership when the right stick moves.
        // Both use the same player and collision geometry. Carry the safe extension across that handoff.
        const auto orbit_mode = [c](Object v) { return v == field<Object>(c,512) || v == field<Object>(c,516); };
        if (c == camera && h == hero && (m == mode || (orbit_mode(m) && orbit_mode(mode))) && n - frame <= 1 &&
            length(sub(p, pivot)) <= 5 && length(sub(e, eye)) <= 5 && dt < .5f)
            applied = std::min(limit, applied + std::max(0.f, dt) / .35f);
        else
            applied = limit;
        camera = c; hero = h; mode = m; frame = n; pivot = p; eye = e; time = now;
        return applied;
    }
} recovery;

float yaw_of(const Pose &pose) { return std::atan2(pose.a[8], pose.a[10]); }

// Rotate the three world-space axes about +Y. Keep the native lean, scale and translation.
Pose turned(Pose p, float yaw)
{
    float delta = yaw - yaw_of(p);
    const float s = std::sin(delta), c = std::cos(delta);
    for (unsigned i : {0u, 4u, 8u}) {
        const float x = p.a[i], z = p.a[i+2];
        p.a[i] = c*x + s*z;
        p.a[i+2] = c*z - s*x;
    }
    return p;
}
Object physics_of(Object hero)
{
    Object actor = slot<GetObject>(hero, 260)(hero);
    return actor ? field<Object>(actor, 68) : nullptr;
}
void refresh_world(Object hero)
{
    if (field<uint32_t>(hero, 8) & 0x10000000)
        reinterpret_cast<void(__thiscall *)(Object)>(0x1AC0E0)(hero);
}

int __fastcall draw(Object game, void *)
{
    auto native = reinterpret_cast<Draw>(0x26E050);
    // A controller-only launch has the previous binary's actual guest call sites. A lens edit
    // from the pause menu can opt in once, on the game thread, before the first new world draw.
    if (!checked_optics && (g_cfg.mouse_look || modern_lens() || debug.fov || debug.trace))
        install_optics();
    const Framing goal = requested();
    static Transition transition(goal);
    const bool was_moving = transition.progress < 1;
    transition.update(goal);
    const Framing &opt = transition.current;
    const bool change_pose = opt != Framing{};
    display.composed = false;
    // Exact native path, including the game's own dirty-matrix update and web aim.
    if (!change_pose && !g_cfg.mouse_look && !debug.fov && !debug.trace)
        return native(game);
    const uint32_t number = g_frame_count.load() + 1;
    bool trace = debug.trace && (number % 6 == 0 || transition.progress < 1 || was_moving);
    Object cam = nullptr, hero = nullptr;
    Object mode = live_mode(game, cam, hero);
    if (!mode)
    {
        recovery.camera = nullptr;
        if (debug.trace)
        {
            Object world = global(0x4F6EA8), scene = global(0x4F6AE8);
            Object player = world ? field<Object>(world, 444) : nullptr;
            Object active = player && field<uintptr_t>(player, 0) == 0x4629F8 ? field<Object>(player, 572) : nullptr;
            int slot_of = -1; // which of the camera's mode slots is active (+512 passive ... +568)
            for (unsigned s = 480; active && s < 572; s += 4)
                if (field<Object>(player, s) == active) slot_of = (int)s;
            const bool stick = active && player[2652];
            if (trace || stick) logf("[composition-skip] frame=%u view=%p player=%p scene=%d mode=%08x slot=%d stick=%d", number,
                 game ? field<Object>(game, 84) : nullptr, player, scene ? scene[30] : -1,
                 active ? field<uintptr_t>(active, 0) : 0, slot_of, int(stick));
        }
        return native(game);
    }
    if (field<uint32_t>(cam, 8) & 0x10000000)
        reinterpret_cast<void(__thiscall *)(Object)>(0x1AC0E0)(cam);
    Pose *original = field<Pose *>(cam, 48);
    if (!original) {
        if (debug.trace && cam[2652]) logf("[camera-stick] frame=%u composed=0 reason=no_pose", number);
        recovery.camera = nullptr;
        return native(game);
    }
    Pose &p = display.pose;
    std::memcpy(&p, original, sizeof p);
    const Vec eye = row(p, 12), forward = unit(row(p, 8)), side = unit(row(p, 0)), up = {0, 1, 0};
    // The native update has just cached the mode's +64 pivot in the owning camera.
    Vec pivot = field<Vec>(cam, 672);
    const Vec arm = sub(eye, pivot);
    const float range = length(arm);
    if (!std::isfinite(range) || range > 100 || dot(forward, forward) < 0.99f) {
        if (debug.trace && cam[2652]) logf("[camera-stick] frame=%u composed=0 reason=invalid_pose", number);
        recovery.camera = nullptr;
        return native(game);
    }
    const float target_range = std::max(range, opt.min_range) * opt.distance;
    const Vec outward = range > .0001f ? times(arm, 1.f / range) : times(forward, -1.f);
    const Vec shift = add(times(up, opt.height), times(side, opt.shoulder));
    const Vec delta = add(times(outward, target_range - range), shift);
    const float travel = length(delta);
    float radius = field<float>(cam, 2656);
    if (!(radius > 0 && radius < 3)) radius = .25f;
    radius *= .9f; // allow the sweep to start tangent to the native collision sphere
    const float limit = travel > .0001f ? clear_fraction(cam, eye, delta, travel, radius, 0, 1) : 1.f;
    const float fraction = change_pose ? recovery.update(cam, hero, mode, number, pivot, eye, limit) : 1.f;
    if (!change_pose) recovery.camera = nullptr;
    const Vec final_eye = add(eye, times(delta, fraction));
    const float actual_range = length(sub(final_eye, pivot));
    Vec direction = forward;
    if (opt.up != opt.height)
    {
        const float focus_range = std::max(1.5f, actual_range);
        const float lift = std::min(fraction, actual_range / std::max(.001f, target_range));
        direction = unit(add(times(forward, focus_range), times(up, (opt.up - opt.height) * lift)));
        Vec right = unit(cross(row(p, 4), direction));
        if (dot(right, right) > 0.99f)
        {
            set_row(p, 0, right);
            set_row(p, 4, unit(cross(direction, right)));
            set_row(p, 8, direction);
        }
        else
            direction = forward;
    }
    set_row(p, 12, final_eye);
    display.camera = cam;
    display.subject = hero;
    display.role = mode;
    display.number = number;
    display.composed = change_pose;
    display.tan_vertical = 0;
    if (debug.trace && cam[2652])
        logf("[camera-stick] frame=%u mode=%08x framing=%d composed=%d distance=%.4f limit=%.4f fraction=%.4f",
             number,field<uintptr_t>(mode,0),g_cfg.cam_framing,int(display.composed),actual_range,limit,fraction);
    rendering = cam;
    native_fov = applied_fov = 0;
    lens_scene = nullptr;
    projection_x = projection_y = 0;
    // Preserve native orbit, input and collision feedback. All world render passes see this pose.
    if (display.composed)
        field<Pose *>(cam, 48) = &p;
    int result = native(game);
    if (display.composed)
        field<Pose *>(cam, 48) = original;
    rendering = nullptr;
    if (trace)
    {
        auto actor = slot<GetObject>(hero, 260)(hero);
        Object physics = actor ? field<Object>(actor, 68) : nullptr;
        Object combat = physics ? field<Object>(physics, 7388) : nullptr;
        Vec head = bone(hero, "BIP01 HEAD"), pelvis = bone(hero, "BIP01 PELVIS");
        Vec left = bone(hero, "BIP01 L FOOT"), right = bone(hero, "BIP01 R FOOT");
        Vec side_out = row(p, 0), up_out = row(p, 4);
        Object render_world = global(0x4F9B14);
        Vec render_eye = render_world ? field<Vec>(render_world, 8) : Vec{};
        Vec render_dir = render_world ? field<Vec>(render_world, 32) : Vec{};
        const Pose &root = *field<Pose *>(hero, 48);
        Vec right_hand = bone(hero, "BIP01 R HAND"), left_hand = bone(hero, "BIP01 L HAND");
        logf("[camera-measure] frame=%u aspect=%.7f m00=%.7f m11=%.7f tanV=%.7f face=%d simYaw=%.6f bodyYaw=%.6f "
             "desired=%.6f origin=%.5f,%.5f,%.5f hands=%.5f,%.5f,%.5f/%.5f,%.5f,%.5f",
             number, projection_aspect, projection_x, projection_y, display.tan_vertical, 0,
             yaw_of(root), yaw_of(root), std::atan2(direction.x,direction.z),
             root.a[12],root.a[13],root.a[14],left_hand.x,left_hand.y,left_hand.z,right_hand.x,right_hand.y,right_hand.z);
        Object focus = actor ? slot<GetObject>(actor, 264)(actor) : nullptr;
        Object web_focus = actor ? slot<GetObject>(actor, 276)(actor) : nullptr;
        logf("[composition] frame=%u mode=%08x state=%d target=%08x special=%d actorVT=%08x "
             "combat264=%08x focus276=%08x "
             "native=%.5f,%.5f,%.5f eye=%.5f,%.5f,%.5f forward=%.7f,%.7f,%.7f "
             "side=%.7f,%.7f,%.7f up=%.7f,%.7f,%.7f "
             "pivot=%.5f,%.5f,%.5f range=%.4f move=%.4f fraction=%.5f limit=%.5f actual=%.4f radius=%.3f fov=%.4f,%.4f "
             "head=%.5f,%.5f,%.5f pelvis=%.5f,%.5f,%.5f left=%.5f,%.5f,%.5f right=%.5f,%.5f,%.5f "
             "renderEye=%.5f,%.5f,%.5f renderDir=%.7f,%.7f,%.7f "
             "setting=%d,%.3f applied=%.5f,%.5f,%.5f,%.5f transition=%.5f",
             number, field<uintptr_t>(mode, 0), physics ? field<int>(physics, 6340) : -99,
             combat ? field<uint32_t>(combat, 1780) : 0, combat ? combat[1999] : 0,
             actor ? field<uintptr_t>(actor, 0) : 0, (uintptr_t)focus, (uintptr_t)web_focus, eye.x, eye.y, eye.z,
             final_eye.x, final_eye.y, final_eye.z, direction.x, direction.y, direction.z, side_out.x, side_out.y,
             side_out.z, up_out.x, up_out.y, up_out.z, pivot.x, pivot.y, pivot.z, range, travel, fraction, limit, actual_range, radius,
             native_fov, applied_fov, head.x, head.y, head.z, pelvis.x, pelvis.y, pelvis.z, left.x, left.y, left.z,
             right.x, right.y, right.z, render_eye.x, render_eye.y, render_eye.z, render_dir.x, render_dir.y,
             render_dir.z, g_cfg.cam_framing, g_cfg.cam_distance, opt.up, opt.height, opt.shoulder, opt.distance,
             transition.progress);
    }
    return result;
}

struct Call
{
    uintptr_t address, native, hook;
};
} // namespace

bool parameter(std::wstring_view name, const wchar_t *value)
{
    struct Param
    {
        std::wstring_view name;
        float *dest, min, max;
    };
    const Param list[] = {{L"--cam-target-up", &debug.up, -2, 3},
                          {L"--cam-height", &debug.height, -2, 3},
                          {L"--cam-raised-distance", &debug.raised_distance, 0.8f, 2.4f},
                          {L"--cam-shoulder", &debug.shoulder, -2, 2},
                          {L"--cam-fov", &debug.fov, 45, 120}};
    wchar_t *end = nullptr;
    const float v = std::wcstof(value, &end);
    if (!end || end == value || *end || !std::isfinite(v))
        return false;
    for (const Param &p : list)
        if (p.name == name && v >= p.min && v <= p.max)
        {
            *p.dest = v;
            return true;
        }
    return false;
}
void enable_trace()
{
    debug.trace = true;
}
bool aim_slope(float &offset)
{
    offset = 0;
    if (g_cfg.camera_options.crosshair_y == 50) return true;
    Object game = global(0x500E90), world = global(0x4F6EA8);
    if (!game || !world || !display.camera || field<Object>(game,84) != display.camera ||
        field<Object>(world,428) != display.subject || field<Object>(display.camera,572) != display.role ||
        g_frame_count.load()+1 - display.number > 2 || !(display.tan_vertical > 0)) return false;
    offset = (1.f - g_cfg.camera_options.crosshair_y * .02f) * display.tan_vertical;
    return true;
}
bool action_owned(void *subject, bool active_attack)
{
    if (!g_cfg.mouse_look || !g_cfg.camera_options.face || !subject || !sm2mouse::owned_view()) return false;
    Object hero = nullptr, cam = nullptr;
    Object mode = live_mode(global(0x500E90), cam, hero);
    // A right stick owns its native actions even when the render camera is raised or over the shoulder.
    if (!mode || hero != subject || cam[2652]) return false;
    Object physics = physics_of(hero);
    if (!physics) return false;
    int state = field<int>(physics, 6340);
    if (state==2) return mode==field<Object>(cam,516) || mode==field<Object>(cam,528);
    if (mode!=field<Object>(cam,516) || field<Object>(hero,60)) return false;
    return state == 1 || state == 4 || state == 5 || (active_attack && state == -1);
}
bool wall_normal(void *subject, float &x, float &y, float &z, bool active_attack)
{
    Object hero = static_cast<Object>(subject);
    Object physics=physics_of(hero);
    if (!physics) return false;
    int state=field<int>(physics,6340);
    if (state!=2 && !(active_attack && state==-1)) return false;
    // The native wall follower (189F50) reads the subject's local up axis in world space.
    // During a transition only treat a tilted basis as attached.
    refresh_world(hero);
    Vec n=unit(row(*field<Pose *>(hero,48),4));
    if (!(dot(n,n)>.99f) || (state==-1 && n.y>.8f)) return false;
    x=n.x; y=n.y; z=n.z;
    return true;
}
void face_action(void *subject, float x, float y, float z, const char *action, bool wall_attack)
{
    Object hero = static_cast<Object>(subject);
    refresh_world(hero);
    Pose p=*field<Pose *>(hero,48);
    Vec n{},forward=row(p,8);
    const bool attached=wall_normal(subject,n.x,n.y,n.z,wall_attack);
    if (attached) {
        Vec direction{x,y,z};
        Vec tangent=sub(direction,times(n,dot(n,direction)));
        if (dot(tangent,tangent)<.0076f) return; // head-on ray has no stable along-wall direction
        tangent=unit(tangent);
        forward=unit(sub(forward,times(n,dot(n,forward))));
        if (dot(forward,forward)<.99f) return;
        const float sine=dot(n,cross(forward,tangent)), cosine=std::clamp(dot(forward,tangent),-1.f,1.f);
        for (unsigned i : {0u,8u}) {
            Vec axis=row(p,i);
            set_row(p,i,add(add(times(axis,cosine),times(cross(n,axis),sine)),times(n,dot(n,axis)*(1.f-cosine))));
        }
    } else {
        if (!(x*x+z*z>.000001f)) return;
        p=turned(p,std::atan2(x,z));
    }
    // 1A4AF0 accepts a world pose and converts it through an attached parent's inverse.
    reinterpret_cast<void(__cdecl *)(Object,const Pose *)>(0x1A4AF0)(hero,&p);
    if (debug.trace && attached) logf("[wall-strike] frame=%u kind=%s normal=%.5f,%.5f,%.5f aim=%.5f,%.5f,%.5f forward=%.5f,%.5f,%.5f",
        g_frame_count.load(),action,n.x,n.y,n.z,x,y,z,p.a[8],p.a[9],p.a[10]);
    if (debug.trace) logf("[camera-action] frame=%u kind=%s yaw=%.7f state=%d", g_frame_count.load(), action, yaw_of(p),
                          field<int>(physics_of(hero),6340));
}
const float *presented_view(const float *owned)
{
    if (!owned || !display.composed)
        return owned;
    Object game = global(0x500E90), world = global(0x4F6EA8);
    uint32_t n = g_frame_count.load();
    if (game && world && field<Object>(game, 84) == display.camera && field<Object>(world, 428) == display.subject &&
        field<Object>(display.camera, 572) == display.role && (n == display.number || n + 1 == display.number))
        return display.pose.a;
    return owned;
}
namespace {
void patch_call(const Call &s)
{
    uint32_t off = s.hook - (s.address + 5);
    memcpy(reinterpret_cast<void *>(s.address + 1), &off, sizeof off);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(s.address), 5);
}
bool matched(const Call &s)
{
    auto at = reinterpret_cast<Object>(s.address);
    return at[0] == 0xe8 && s.address + 5 + field<uint32_t>(at, 1) == s.native;
}
void install_optics()
{
    checked_optics = true;
    const Call sites[] = {{0x26BF58, 0x260310, (uintptr_t)&lens},
                          {0x26BFF9,0x2861E0,(uintptr_t)&hud_projection},
                          {0x343AB6,0x396DAB,(uintptr_t)&observed_projection}};
    const int count = debug.trace ? 3 : 2;
    // The native guest frustum's two vertical planes and its four transformed corners.
    const Call ratios[] = {{0x26C109, 0x475C68, (uintptr_t)&guest_height_ratio},
                           {0x2619EF, 0x475C68, (uintptr_t)&guest_height_ratio},
                           {0x261A5C, 0x453B68, (uintptr_t)&negative_height_ratio}};
    for (auto &r : ratios)
        if (*reinterpret_cast<uint32_t *>(r.address) != r.native) {
            logf("sm2: camera frustum signature mismatch at %08x",r.address);
            return;
        }
    for (int i = 0; i < count; ++i)
    {
        const Call &s = sites[i];
        if (!matched(s))
        {
            logf("sm2: composition World signature mismatch at %08x", s.address);
            return;
        }
    }
    for (int i = 0; i < count; ++i) patch_call(sites[i]);
    for (auto &r : ratios) {
        memcpy(reinterpret_cast<void *>(r.address), &r.hook, 4);
        FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void *>(r.address),4);
    }
}
}
void install()
{
    const Call site{0x2BCDC1,0x26E050,(uintptr_t)&draw};
    if (!matched(site)) {
        logf("sm2: composition World signature mismatch at %08x",site.address);
        return;
    }
    patch_call(site);
    if (g_cfg.mouse_look || modern_lens() || debug.fov || debug.trace) install_optics();
    logf("sm2: camera framing=%s distance=%.2f trace=%d", kFramings[g_cfg.cam_framing], g_cfg.cam_distance,
         debug.trace);
}
} // namespace sm2camera
