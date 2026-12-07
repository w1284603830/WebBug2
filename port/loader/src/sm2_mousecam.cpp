// World XBE. The native selector checks scripted cameras, recenter, control locks and special modes
// before the manual-stick branch. The mode switch then initializes the orbit from the live view.
#include "common.h"
#include "sm2_webaim.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sm2mouse {
namespace {
using Object = uint8_t *;
template <class T> T &field(Object obj, unsigned offset) { return *reinterpret_cast<T *>(obj + offset); }
Object global(uintptr_t address) { return *reinterpret_cast<Object *>(address); }
template <class F> F method(Object obj, unsigned slot) { return field<F>(field<Object>(obj, 0), slot); }

constexpr uintptr_t kWorld = 0x4F6EA8, kGame = 0x500E90, kManualTable = 0x462478;
constexpr unsigned kHero = 428, kPlayerCamera = 444, kViewCamera = 84;
constexpr unsigned kSubject = 364, kManual = 516, kActive = 572, kRequested = 576;
constexpr unsigned kYaw = 244, kPitch = 248;
constexpr float kPi = 3.14159265358979323846f;
using Select = void (__thiscall *)(Object, float);
using Commit = void (__thiscall *)(Object);
using AddAngle = void (__thiscall *)(Object, float);

struct Input {
    uint32_t frame = ~0u;
    int64_t dx = 0, dy = 0;
    bool captured = false, stick = false;
};
Input pending;
SRWLOCK input_lock = SRWLOCK_INIT;

Input take_input(uint32_t frame)
{
    AcquireSRWLockExclusive(&input_lock);
    Input in = pending.frame == frame ? pending : Input{};
    pending.dx = pending.dy = 0;
    ReleaseSRWLockExclusive(&input_lock);
    return in;
}

struct Vec { float x, y, z; };
using GetVector = Vec *(__thiscall *)(Object, Vec *);
using SetPose = int (__thiscall *)(Object, const float *);
struct Orbit {
    Object owner = nullptr;
    Object subject = nullptr;
    uint32_t last_frame = ~0u;
    Vec position{};
    float idle = 0, moving = 0;
    float yaw = 0, pitch = 0;
    bool suspended = false;
};
Orbit orbit;
Object gate_camera, gate_physics;
Object world_orbit;
int gate_mode;
bool installed;

// Replaces only "mov al,[esi+A5Ch]". EBX is the active mode ID and the native local at ESP+14h
// holds hero physics. The inserted CALL and saved EAX add 8 to the local's stack offset.
__declspec(naked) void mark_manual_gate()
{
    __asm {
        mov gate_camera, esi
        mov gate_mode, ebx
        push eax
        mov eax, [esp + 1Ch]
        mov gate_physics, eax
        pop eax
        mov al, [esi + 0A5Ch]
        ret
    }
}

// The Xbox manual mode uses the hero's up vector. On a wall corner its basis can turn 90 degrees
// between two updates without any input. Use world up for the mouse orbit and its look-at target.
Vec *__fastcall orbit_up(Object manual, void *, Vec *out)
{
    if (world_orbit == manual) {
        *out = {0, 1, 0};
        return out;
    }
    return reinterpret_cast<GetVector>(0x189F50)(manual, out);
}

// +84 gets the collision-cleared eye and the final camera-to-world matrix immediately before
// entity::set_relative_po. A near wall can shorten the eye-to-pivot vector almost to zero.
// Keep the cleared eye but build the displayed basis from the requested angles at any distance.
int __fastcall finish_pose(Object manual, void *, float *matrix)
{
    if (world_orbit == manual) {
        const float pitch = std::clamp(orbit.pitch, field<float>(manual, 252), field<float>(manual, 256));
        const float c = std::cos(orbit.yaw), s = std::sin(orbit.yaw);
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        matrix[0] = -s;     matrix[1] = 0;   matrix[2] = c;
        matrix[4] = -c*cp;  matrix[5] = sp;  matrix[6] = -s*cp;
        matrix[8] = -c*sp;  matrix[9] = -cp; matrix[10] = -s*sp;
        orbit.pitch = pitch;
        // Feedback for the next native pad tick uses its original, subject-relative coordinates.
        world_orbit = nullptr;
    }
    return reinterpret_cast<SetPose>(0x161680)(manual, matrix);
}

float toward(float error, float limit)
{
    return std::clamp(error, -limit, limit);
}

void recenter(Object manual, const float *matrix, float dt, float &yaw, float &pitch)
{
    // Row 2 is the subject's forward (manual vslot +68). The mouse orbit is in world space.
    Vec behind{-matrix[8], -matrix[9], -matrix[10]};
    if (behind.x * behind.x + behind.z * behind.z < 0.000001f) return;
    float target = std::atan2(behind.z, behind.x);
    float limit = g_cfg.mouse_camera.degrees_per_second * (kPi / 180.0f) * dt;
    yaw = toward(std::remainder(target - field<float>(manual, kYaw), 2 * kPi), limit);
    // A 15-degree elevated chase view. The native pitch slot enforces tighter limits near geometry.
    pitch = toward(75.0f * (kPi / 180.0f) - field<float>(manual, kPitch), limit * 0.5f);
}

float travel_time(Object subject, int state, float dt, uint32_t frame, bool motion)
{
    const float *m = field<float *>(subject, 48);
    Vec p{m[12], m[13], m[14]};
    float speed = 0;
    // Physics state 1 is ground travel, 3 is a live swing. Ground contact bobbing, wall crawls
    // (2), falling (4) and pushing into a wall do not start the delayed chase camera.
    if ((state == 1 || state == 3) && orbit.subject == subject && frame - orbit.last_frame <= 1 && dt > 0) {
        float x = p.x - orbit.position.x, y = state == 3 ? p.y - orbit.position.y : 0, z = p.z - orbit.position.z;
        speed = std::sqrt(x*x + y*y + z*z) / dt;
    }
    orbit.position = p;
    orbit.subject = subject;
    orbit.last_frame = frame;
    orbit.idle = motion ? 0 : orbit.idle + dt;
    orbit.moving = speed >= 1.0f ? orbit.moving + dt : 0;
    return speed;
}

void __fastcall select_and_commit(Object cam, void *, float dt)
{
    if (world_orbit && field<Object>(cam, kManual) == world_orbit) {
        // Some native transitions skip the pose feedback. Rebase before processing pad input.
        Object old = world_orbit;
        world_orbit = nullptr;
        if (field<Object>(cam, kActive) == old) method<Commit>(old, 8)(old);
    }
    gate_camera = nullptr;
    reinterpret_cast<Select>(0x16A9F0)(cam, dt);
    const auto commit = reinterpret_cast<Commit>(0x159D10);
    Object world = global(kWorld), game = global(kGame);
    if (!world || cam != field<Object>(world, kPlayerCamera)) { commit(cam); return; }

    const uint32_t frame = g_frame_count.load();
    Input in = take_input(frame);
    Object manual = field<Object>(cam, kManual), subject = field<Object>(cam, kSubject);
    bool visible = game && cam == field<Object>(game, kViewCamera);
    int state = gate_camera == cam ? field<int>(gate_physics, 6340) : -1;
    // -1 can be a hit or takedown during live combat. Ownership follows the native camera/input
    // gates; only the delayed travel timer uses the locomotion state.
    bool eligible = visible && gate_camera == cam && gate_mode != 2
                 && cam[2352] && manual && field<uintptr_t>(manual, 0) == kManualTable
                 && subject && subject == field<Object>(world, kHero) && field<float *>(subject, 48);
    const bool stick = in.stick || (gate_camera == cam && cam[2652]);
    const bool motion = in.captured && (in.dx || in.dy);
    const bool held = orbit.owner == cam && orbit.subject == subject && field<Object>(cam, kActive) == manual;
    const Tuning &t = g_cfg.mouse_camera;
    const bool direct = g_cfg.mouse_look && eligible && !stick && (motion || (held && t.recenter != Recenter::Original));

    if (!direct) {
        commit(cam);
        if (held && visible && !stick && gate_camera != cam && field<Object>(cam, kActive) == manual) {
            // The pause menu can still tick the selector, bypassing its input branch. Resume at
            // the native view, dropping the intervening counts and restarting the travel timer.
            orbit.suspended = true;
            orbit.idle = orbit.moving = 0;
            orbit.last_frame = ~0u;
        } else orbit = {};
        if (g_cfg.mouse_trace && (motion || held || stick))
            logf("[mouse-cam] frame=%u native eligible=%d stick=%d counts=%lld,%lld mode=%d",
                 frame, eligible, stick, (long long)in.dx, (long long)in.dy, gate_camera == cam ? gate_mode : -1);
        return;
    }

    // Changing to manual calls its +8 initializer, which overwrites both angles with the current camera orbit.
    // Commit BEFORE feeding the first count, in the same simulation tick and before collision and rendering.
    const bool carry = held && !orbit.suspended && frame - orbit.last_frame <= 1;
    world_orbit = manual;
    if (!carry && field<Object>(cam, kActive) == manual) method<Commit>(manual, 8)(manual);
    field<Object>(cam, kRequested) = manual;
    commit(cam);
    // Preserve the requested angles across native collision feedback. On acquisition, start
    // from the view the player actually sees, including a previous pad's wall-relative orbit.
    if (carry) {
        field<float>(manual, kYaw) = orbit.yaw;
        field<float>(manual, kPitch) = std::clamp(orbit.pitch, field<float>(manual, 252), field<float>(manual, 256));
    } else if (const float *view = field<float *>(cam, 48)) {
        const float flat = std::hypot(view[8], view[10]);
        if (flat > 0.00001f) field<float>(manual, kYaw) = std::atan2(-view[10], -view[8]);
        field<float>(manual, kPitch) = std::clamp(std::atan2(flat, -view[9]),
                                                 field<float>(manual, 252), field<float>(manual, 256));
    }
    orbit.suspended = false;
    orbit.owner = cam;
    float speed = travel_time(subject, state, dt, frame, motion);
    float yaw = 0, pitch = 0;
    const char *action = motion ? "mouse" : "hold";
    if (motion) {
        const double scale = kRadiansPerCount * t.scale;
        yaw = static_cast<float>(-static_cast<double>(in.dx) * scale);
        pitch = static_cast<float>(static_cast<double>(in.dy) * (g_cfg.mouse_invert ? scale : -scale));
    } else if (t.recenter == Recenter::Delayed && !(g_cfg.camera_options.face && state == 1) &&
               orbit.idle >= t.idle_seconds && speed >= 1.0f
               && orbit.moving >= t.move_seconds) {
        recenter(manual, field<float *>(subject, 48), dt, yaw, pitch);
        action = "recenter";
    }
    float before_x = field<float>(manual, kYaw), before_y = field<float>(manual, kPitch);
    if (yaw || pitch) {
        method<AddAngle>(manual, 148)(manual, yaw);
        method<AddAngle>(manual, 152)(manual, pitch); // also wraps yaw and enforces the current pitch bounds
    }
    orbit.yaw = field<float>(manual, kYaw);
    orbit.pitch = field<float>(manual, kPitch);
    if (g_cfg.mouse_trace)
        logf("[mouse-cam] frame=%u %s dt=%.6f counts=%lld,%lld delta=%.8f,%.8f before=%.8f,%.8f after=%.8f,%.8f idle=%.4f moving=%.4f speed=%.3f state=%d",
             frame, action, dt, (long long)in.dx, (long long)in.dy, yaw, pitch, before_x, before_y,
             orbit.yaw, orbit.pitch, orbit.idle, orbit.moving, speed, state);
}

void replace_with_call(Object site, size_t length, uintptr_t target)
{
    const uint32_t relative = uint32_t(target - reinterpret_cast<uintptr_t>(site + 5));
    site[0] = 0xE8;
    memcpy(site + 1, &relative, sizeof relative);
    memset(site + 5, 0x90, length - 5);
    FlushInstructionCache(GetCurrentProcess(), site, length);
}
}

void poll(uint32_t frame, int64_t dx, int64_t dy, bool capture, bool right_stick)
{
    AcquireSRWLockExclusive(&input_lock);
    if (pending.frame != frame || !capture) pending = {};
    pending.frame = frame;
    pending.captured = capture;
    pending.stick |= right_stick;
    if (capture) { pending.dx += dx; pending.dy += dy; }
    ReleaseSRWLockExclusive(&input_lock);
}

void install()
{
    const uint8_t gate_bytes[] = {0x8A,0x86,0x5C,0x0A,0,0};
    const uint8_t update_bytes[] = {0xE8,0x6D,0xF7,0xFF,0xFF,0x8B,0xCB,0xE8,0x86,0xEA,0xFE,0xFF};
    Object gate = reinterpret_cast<Object>(0x16ADF6), update = reinterpret_cast<Object>(0x16B27E);
    auto *table = reinterpret_cast<uintptr_t *>(kManualTable);
    if (memcmp(gate, gate_bytes, sizeof gate_bytes) || memcmp(update, update_bytes, sizeof update_bytes)
        || table[72/4] != 0x189F50 || table[84/4] != 0x161680
        || table[148/4] != 0x18A0F0 || table[152/4] != 0x158DF0) {
        logf("sm2: mouse camera: World camera signature mismatch");
        return;
    }
    replace_with_call(gate, sizeof gate_bytes, reinterpret_cast<uintptr_t>(&mark_manual_gate));
    replace_with_call(update, sizeof update_bytes, reinterpret_cast<uintptr_t>(&select_and_commit));
    table[72/4] = reinterpret_cast<uintptr_t>(&orbit_up);
    table[84/4] = reinterpret_cast<uintptr_t>(&finish_pose);
    installed = true;
    sm2web::install();
    logf("sm2: direct mouse camera scale=%.4g recenter=%s", g_cfg.mouse_camera.scale,
         kModes[static_cast<int>(g_cfg.mouse_camera.recenter)]);
}

const float *owned_view()
{
    if (!installed || !g_cfg.mouse_look || !orbit.owner || orbit.suspended || !orbit.subject
        || g_frame_count.load() - orbit.last_frame > 1) return nullptr;
    Object world = global(kWorld), game = global(kGame), cam = orbit.owner;
    if (!world || !game || field<Object>(world, kPlayerCamera) != cam || field<Object>(game, kViewCamera) != cam
        || field<Object>(world, kHero) != orbit.subject || field<Object>(cam, kActive) != field<Object>(cam, kManual)
        || !cam[2352] || cam[2652]) return nullptr;
    AcquireSRWLockShared(&input_lock);
    bool captured = pending.captured && !pending.stick;
    ReleaseSRWLockShared(&input_lock);
    return captured ? field<float *>(cam, 48) : nullptr;
}

// At Present, after native mode update and camera collision. Also runs in pause/cutscenes with no player-camera tick.
void trace_view(uint32_t frame)
{
    if (!installed) return;
    Object world = global(kWorld), game = global(kGame);
    if (!world || !game) return;
    Object cam = field<Object>(world, kPlayerCamera), view = field<Object>(game, kViewCamera);
    if (!cam || !view) return;
    Object manual = field<Object>(cam, kManual), active = field<Object>(cam, kActive);
    const float *m = field<float *>(view, 48);
    if (!manual || field<uintptr_t>(manual, 0) != kManualTable || !active || !m) return;
    logf("[mouse-view] frame=%u player=%d mode=%08x avatar=%d orbit=%.8f,%.8f eye=%.5f,%.5f,%.5f forward=%.7f,%.7f,%.7f",
         frame, view == cam, (unsigned)field<uintptr_t>(active, 0), field<int>(cam, 2804),
         field<float>(manual, kYaw), field<float>(manual, kPitch), m[12], m[13], m[14], m[8], m[9], m[10]);
}
}
