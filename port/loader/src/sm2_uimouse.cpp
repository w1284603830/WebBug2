#include "sm2_uimouse.h"
#include "sm2_city_map.h"
#include "sm2_uimouse_native.h"
#include "sm2_uimouse_test.h"
#include "common.h"
#include "d3d/device.h"
#include "d3d/host.h"
#include "sm2_menu.h"
#include "sm2_prompts.h"
#include "settings.h"
#include "menu/menu_pages.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <mutex>
#include <string_view>
#include <vector>
#include <xmmintrin.h>

namespace sm2ui {
namespace {
enum class Action { Move, Click, Back, Wheel, Type, Inspect, Fixture, Release };
struct Input {
    Action action=Action::Move;
    unsigned frame=0, generation=0;
    bool position=false, script=false, hold=false;
    float x=0,y=0; // client fractions, or scripted coordinates on the 1080-line canvas
    int delta=0;
    std::string text;
};
std::vector<Input> script, pending;
size_t next_input;
std::mutex input_mutex;
std::array<std::atomic<bool>,256> held{};
std::atomic<unsigned> generation;
std::atomic<bool> name_open, using_pad, world_map_open, legend_toggle;
std::atomic<bool> resample_cursor;
std::atomic<bool> installed;
bool hidden, have_position, in_picture, dragging_map;
bool cursor_stale; // the port's menu set the cursor itself: set it again on the next frame
float pointer_x,pointer_y; // fractions of the host frame, including any black bars
native::Page page;
unsigned serial;
int last_target=-1;

// The PC text box on the boot name entry (keyboard and mouse; a controller keeps the game's own keyboard).
// Every key still goes through the page's own handlers: its 10-letter limit, the untouched default, the cheat name.
constexpr UINT WM_APP_NAME_IME = WM_APP + 0x57; // wParam 1: the window has no IME while a name can be typed
std::atomic<int> name_notice;                  // 1 not a letter or digit, 2 full (shown for a while)
std::atomic<ULONGLONG> name_notice_at, name_typed_at;
menuui::NameState name_state;
menuui::NameHit name_hit;
int name_hover=-1;
float bar_l, bar_r; // the game's legend on its prompt bar, collected while the page is up
bool box_shown, pointer_shown, map_shown, ime_off; // the last frame's overlays, redrawn on in-between frames

bool typing_vk(unsigned vk)
{
    return (vk>='A' && vk<='Z') || (vk>='0' && vk<='9') || (vk>=VK_NUMPAD0 && vk<=VK_NUMPAD9)
        || vk==VK_SPACE || vk==VK_BACK || vk==VK_RETURN;
}
bool letter(char c) { return (c>='A' && c<='Z') || (c>='0' && c<='9') || c==' '; }
void notice(int kind)
{
    name_notice_at=GetTickCount64();
    name_notice=kind;
}
bool integer(std::string_view s,int &value)
{
    auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),value);
    return ec==std::errc{} && end==s.data()+s.size();
}
bool coords(std::string_view s,Input &e)
{
    auto sep=s.find(':');
    int x=0,y=0;
    if (sep==s.npos || !integer(s.substr(0,sep),x) || !integer(s.substr(sep+1),y)
        || x<0 || x>1920 || y<0 || y>1080) return false;
    e.position=true; e.x=(float)x; e.y=(float)y;
    return true;
}
bool parse_one(std::string_view s,Input &e)
{
    auto sep=s.find(':');
    int frame=0;
    if (sep==s.npos || !integer(s.substr(0,sep),frame) || frame<1) return false;
    e.frame=(unsigned)frame; e.script=true;
    s.remove_prefix(sep+1);
    if (s.starts_with("move:") || s.starts_with("click:") || s.starts_with("rclick:") || s.starts_with("down:")) {
        e.hold=s.starts_with("down:");
        e.action=s[0]=='m'?Action::Move:s[0]=='r'?Action::Back:Action::Click;
        return coords(s.substr(s.find(':')+1),e);
    }
    if (s=="rclick") { e.action=Action::Back; return true; }
    if (s=="up") { e.action=Action::Release; return true; }
    if (s=="inspect") { e.action=Action::Inspect; return true; }
    if (s.starts_with("fixture:")) {
        e.action=Action::Fixture;
        e.text=s.substr(8);
        return e.text.starts_with("tutorial_") || e.text=="device_ps" || e.text=="device_xbox" ||
            e.text=="device_kbm" || e.text=="map_secondary" || e.text=="map_empty" || e.text=="result" || e.text=="race" || e.text=="prompt" || e.text=="failed"
            || e.text=="choice" || e.text=="theater";
    }
    if (s.starts_with("wheel:")) {
        e.action=Action::Wheel;
        return integer(s.substr(6),e.delta) && e.delta>=-32 && e.delta<=32 && e.delta;
    }
    e.action=Action::Type;
    if (s=="backspace") e.text="\b";
    else if (s=="enter") e.text="\r";
    else if (s.starts_with("type:")) {
        for (char c:s.substr(5)) {
            if (c>='a' && c<='z') c-=32;
            if (!letter(c)) return false;
            e.text+=c;
        }
    } else return false;
    return !e.text.empty();
}
void queue(Input e)
{
    std::lock_guard lock(input_mutex);
    if (pending.size()>=512 || generation.load()!=e.generation) return;
    if (e.action==Action::Move && !pending.empty() && pending.back().action==Action::Move)
        pending.back()=std::move(e);
    else pending.push_back(std::move(e));
}
void set_page(const native::Page &next,unsigned frame)
{
    if (page==next) return;
    if(page.map() && !next.map()) { dragging_map=false; sm2map::cancel_drag(); native::map_frame({},frame); }
    if (!page.object && next.object && (!g_cfg.background || window_test::enabled())) have_position=false;
    map_shown=false;
    page=next; last_target=-1;
    native::next_frame(false); // legend spans belong to the page that rendered them
    generation=page.object ? ++serial : 0;
    name_open=page.naming();
    name_hover=-1; name_hit={}; name_notice=0;
    bar_l=1e9f; bar_r=-1e9f;
    if (!script.empty() || window_test::enabled()) native::trace(page,frame);
    if (page.object && (!g_cfg.background || window_test::enabled())) host3d::follow_capture(false);
}
void cursor_hidden(bool value)
{
    if (value!=hidden || cursor_stale) {
        host3d::set_cursor_hidden(value);
        hidden=value;
        cursor_stale=false;
    }
}
struct Geometry {
    RECT frame{},pic{};
    float x=0,y=0;
    Geometry() { host3d::frame_layout(&frame,&pic); }
    bool locate(float fx,float fy) {
        float px=fx*frame.right, py=fy*frame.bottom;
        float w=(float)(pic.right-pic.left), h=(float)(pic.bottom-pic.top);
        if (w<=0 || h<=0) return false;
        float nx=(px-pic.left)/w;
        x=320+(nx-.5f)*(g_cfg.widescreen ? 640.0f*4/3 : 640.0f);
        y=(py-pic.top)*480/h;
        return nx>=0 && nx<1 && y>=0 && y<480;
    }
};
bool place(const Input &e,Geometry &g)
{
    if (!e.position || !g.frame.right || !g.frame.bottom) return false;
    float x=e.x, y=e.y;
    if (e.script) { x*=g.frame.bottom/(1080.0f*g.frame.right); y/=1080.0f; }
    bool moved=!have_position || x!=pointer_x || y!=pointer_y;
    have_position=true; pointer_x=x; pointer_y=y;
    in_picture=g.locate(x,y);
    return moved;
}
int key_of(const native::Hit &h) { return (int)h.kind*512+h.index; }
const native::Hit *target(const std::vector<native::Hit> &hits,float x,float y)
{
    // Footer glyphs and the exact buttons take precedence over the body of a continue box.
    const native::Hit *best=nullptr;
    float area=1e20f;
    for (const auto &h:hits) {
        if (x<h.l || x>h.r || y<h.t || y>h.b) continue;
        float a=(h.r-h.l)*(h.b-h.t);
        if (a<area) { area=a; best=&h; }
    }
    return best;
}
bool box_on() { return installed && page.name_box() && (g_cfg.port_menu || !using_pad); }
int box_target(float x,float y)
{
    auto in=[&](const menuui::Box &b) { return b.w>0 && x>=b.x && x<b.x+b.w && y>=b.y && y<b.y+b.h; };
    if (in(name_hit.ok)) return 0;
    if (in(name_hit.nosave)) return 1;
    return -1;
}
void type_name(char c)
{
    native::Name n{};
    bool full=letter(c) && native::name(page,n) && !n.untouched && n.length>=10;
    if (full) notice(2);
    else name_notice=0; // a key the page accepts ends the last warning
    native::character(page,c);
    name_typed_at=GetTickCount64();
}
void apply_box(const Input &e,Geometry &g,bool moved)
{
    switch (e.action) {
    case Action::Type:
        using_pad=false;
        for (char c:e.text) type_name(c);
        break;
    case Action::Move:
        if (moved) using_pad=false;
        name_hover=box_target(g.x,g.y);
        break;
    case Action::Click: {
        using_pad=false;
        int h=box_target(g.x,g.y);
        if (e.script) logf("[ui-name] click %.1f,%.1f target=%d",g.x,g.y,h);
        if (h==0 && name_hit.ok_enabled) native::character(page,'\r'); // the page's Y: starts only with a name
        else if (h==1) native::name_continue(page);
        break;
    }
    case Action::Inspect: {
        const auto &a=name_hit.ok, &b=name_hit.nosave;
        logf("[ui-name] box ok=%.1f,%.1f,%.1f,%.1f enabled=%d continue=%.1f,%.1f,%.1f,%.1f bar=%.1f..%.1f",
             a.x,a.y,a.x+a.w,a.y+a.h,(int)name_hit.ok_enabled,b.x,b.y,b.x+b.w,b.y+b.h,name_state.bar_l,name_state.bar_r);
        break;
    }
    default: // the wheel and the right button would only move the hidden keyboard's selection
        break;
    }
}
// What the box shows: the game's buffer. The untouched Chinese default is "<word> <number>" with the word in the
// translation's font bytes (some of them in the ASCII range), so everything before its last space is that word.
std::wstring display_name(const native::Name &n)
{
    std::string bytes(n.bytes,n.length);
    std::wstring out;
    if (n.untouched && std::any_of(bytes.begin(),bytes.end(),[](char b) { return (unsigned char)b>=128; })) {
        size_t space=bytes.rfind(' ');
        out=g_cfg.game_language.rfind("zh",0)==0 ? L"\x73A9\x5BB6" : L"?"; // 玩家
        bytes=space==bytes.npos ? std::string() : bytes.substr(space);
    }
    for (char b:bytes)
        if (b>=' ' && b<127) out+=(wchar_t)b;
    return out;
}
void update_box()
{
    native::Name n{};
    if (!native::name(page,n)) return;
    menuui::NameState s;
    s.pad = using_pad || !g_cfg.ui_mouse;
    if (s.pad) {
        s.grid_selection = native::selection(page);
        const auto hint = sm2prompt::display_mode();
        const bool ps = hint == sm2prompt::Mode::PlayStation ||
            ((hint == sm2prompt::Mode::Keyboard || hint == sm2prompt::Mode::Original) && sm2prompt::last_device() == sm2prompt::Mode::PlayStation);
        const auto pad = pad_map();
        for (int action : {sm2pad::Jump, sm2pad::Attack, sm2pad::Web})
            s.pad_keys.emplace_back(ps ? sm2pad::phys_ps(pad.src[action]) : sm2pad::phys_xbox(pad.src[action]));
    }
    s.selected=n.untouched;
    s.length=n.length;
    s.text=display_name(n);
    int kind=name_notice.load();
    if (kind && GetTickCount64()-name_notice_at.load()>2500) { name_notice.compare_exchange_strong(kind,0); kind=0; }
    s.notice=kind;
    s.hover=name_hover;
    std::vector<native::Hit> hits;
    native::layout(page,hits);
    for (const auto &h:hits) {
        if (s.pad && h.kind==native::Kind::Row && h.index>=0 && h.index<=40) s.grid_mask |= 1ull<<h.index;
        if (h.kind!=native::Kind::Hint) continue;
        bar_l=std::min(bar_l,h.l); bar_r=std::max(bar_r,h.r);
    }
    if (bar_l<bar_r) { s.bar_l=bar_l; s.bar_r=bar_r; }
    if (g_cfg.background && (s.pad!=name_state.pad || s.grid_selection!=name_state.grid_selection))
        logf("[ui-name] grid=%d cell=%d text=%s", int(s.pad), s.grid_selection, narrow(s.text).c_str());
    if (s.text!=name_state.text || s.selected!=name_state.selected || s.notice!=name_state.notice || s.hover!=name_state.hover
        || s.bar_l!=name_state.bar_l || s.bar_r!=name_state.bar_r)
        logf("[ui-name] text=\"%s\" length=%d default=%d notice=%d hover=%d bar=%.1f..%.1f",narrow(s.text).c_str(),s.length,
             (int)s.selected,s.notice,s.hover,s.bar_l,s.bar_r);
    name_state=s;
}
void set_ime(HWND window,bool off)
{
    using Associate=BOOL(WINAPI *)(HWND,void *,DWORD);
    static Associate associate=[] {
        HMODULE imm=LoadLibraryW(L"imm32.dll");
        return imm ? reinterpret_cast<Associate>(GetProcAddress(imm,"ImmAssociateContextEx")) : nullptr;
    }();
    BOOL ok=associate && associate(window,nullptr,off ? 0 : 0x10 /* IACE_DEFAULT */);
    logf("[ui-name] window IME %s: %s",off?"off":"restored",ok?"ok":"unavailable");
}
void apply(const Input &e,Geometry &g,unsigned frame)
{
    if (!e.script && (!page.object || e.generation!=generation.load())) return;
    float px=g.x, py=g.y;
    bool moved=place(e,g);
    if (e.script) logf("[ui-mouse] script frame=%u action=%d x=%.1f y=%.1f",frame,(int)e.action,g.x,g.y);
    if (e.action==Action::Fixture) {
        if (e.script && g_cfg.background && g_cfg.ui_mouse)
            logf("[ui-mouse] fixture %s: %s",e.text.c_str(),native::fixture(e.text.c_str())?"opened":"unavailable");
        return;
    }
    if (!page.object) return;
    if (e.action==Action::Release) { dragging_map=false; return; }
    if (!e.script && e.action==Action::Move && !e.hold) dragging_map=false;
    if (e.position && !in_picture) { last_target=-1; return; }
    if (box_on()) {
        apply_box(e,g,moved);
        if (e.script) native::trace(native::current(),frame);
        return;
    }
    if (page.map() && dragging_map && e.action==Action::Move && moved) {
        if (!sm2map::drag(px,py,g.x,g.y)) native::map_pan(g.x-px,g.y-py,frame);
        return;
    }
    if (e.action==Action::Type) {
        using_pad=false;
        for(char c:e.text) native::character(page,c);
    } else {
        if (e.action==Action::Move && !moved) return;
        if (e.action!=Action::Inspect) using_pad=false;
        if (e.action==Action::Back) native::button(page,native::B);
        else {
            std::vector<native::Hit> hits;
            native::layout(page,hits);
            if (e.action==Action::Inspect) {
                for (const auto &h:hits)
                    logf("[ui-mouse] hit kind=%d id=%d bounds=%.1f,%.1f,%.1f,%.1f",(int)h.kind,h.index,h.l,h.t,h.r,h.b);
                if (page.naming()) logf("[ui-mouse] name game-bind mask A=%d 0=%d space=%d backspace=%d enter=%d up=%d",
                    consumes_key('A'),consumes_key('0'),consumes_key(VK_SPACE),consumes_key(VK_BACK),
                    consumes_key(VK_RETURN),consumes_key(VK_UP));
            } else {
                const auto *hit=in_picture?target(hits,g.x,g.y):nullptr;
                if (window_test::enabled()) logf("[ui-window] native frame=%u op=%d xy=%.1f,%.1f hit=%d",frame,(int)e.action,g.x,g.y,hit?key_of(*hit):-1);
                if (e.script) logf("[ui-mouse] hit=%d",hit?key_of(*hit):-1);
                if (e.action==Action::Wheel && in_picture) native::wheel(page,hit,e.delta);
                else if (e.action==Action::Click) {
                    if (hit) native::confirm(page,*hit);
                    else if (page.map() && e.hold) dragging_map=true;
                }
                else if (hit && moved && last_target!=key_of(*hit)) native::select(page,*hit);
                last_target=hit?key_of(*hit):-1;
            }
        }
    }
    if (e.script) native::trace(native::current(),frame);
}
void draw(bool box,bool pointer)
{
    // Direct2D and pointer texture sizing need host rounding. Game callbacks run outside this scope.
    unsigned short old_cw, host_cw=0x027f;
    unsigned old_mxcsr=_mm_getcsr();
    __asm fnstcw old_cw
    __asm fldcw host_cw
    _mm_setcsr(0x1f80);
    int w=0,h=0;
    if (xd3d::ov::begin(&w,&h)) {
        if (map_shown) native::map_bar_ready(sm2menu::draw_map_bars(native::selection(page),native::map_legend_open()));
        if (box) {
            // a steady caret while typing, then the usual blink
            bool caret=(GetTickCount64()-name_typed_at.load())/530%2==0;
            sm2menu::draw_name_box(name_state,name_hit,caret);
        }
        if (pointer) sm2menu::draw_pointer(pointer_x*w,pointer_y*h,h,1.0f);
        xd3d::ov::end();
    }
    _mm_setcsr(old_mxcsr);
    __asm fldcw old_cw
}
}

bool parse_script(const std::wstring &spec)
{
    std::string str=narrow(spec);
    std::string_view rest=str;
    std::vector<Input> entries;
    for (;;) {
        size_t cut=rest.find(';');
        Input e;
        if (!parse_one(rest.substr(0,cut),e)) return false;
        entries.push_back(std::move(e));
        if (cut==rest.npos) break;
        rest.remove_prefix(cut+1);
    }
    std::stable_sort(entries.begin(),entries.end(),[](const Input &a,const Input &b){return a.frame<b.frame;});
    script=std::move(entries);
    return true;
}
void install()
{
    if (!g_cfg.known_build || (g_cfg.background && script.empty() && !window_test::enabled())) return;
    installed=native::install();
    if (!installed) logf("[ui-mouse] unsupported text entry or menu vtable; native input retained");
}
bool active() { return generation.load()!=0; }
bool consumes_key(uint16_t key)
{
    return (key<held.size() && held[key]) || (name_open && typing_vk(key));
}
void controller(bool used,bool connected)
{
    if (!installed || (g_cfg.background && !window_test::enabled())) return;
    static bool seen;
    if (used || (!seen && connected)) using_pad=true;
    seen=connected;
}
void map_pad_legend(bool down)
{
    static std::atomic_bool held_pad{false};
    const bool rising=down && !held_pad.exchange(true);
    if (!down) held_pad=false;
    if (rising && world_map_open) legend_toggle=true;
}
void host_mouse_used() { using_pad=false; }
void window_message(HWND window,UINT message,WPARAM key,LPARAM data)
{
    if (message==WM_APP_NAME_IME) { set_ime(window,key!=0); return; } // window thread
    if (message==WM_KILLFOCUS) {
        resample_cursor=true;
        for (auto &k:held) k=false;
        std::lock_guard lock(input_mutex);
        pending.clear();
        return;
    }
    if ((message==WM_KEYUP || message==WM_SYSKEYUP) && key<held.size()) held[key]=false;
    if (message==WM_LBUTTONUP) held[VK_LBUTTON]=false;
    if (message==WM_RBUTTONUP) held[VK_RBUTTON]=false;
    unsigned owner=generation.load();
    if (!installed || (g_cfg.background && !window_test::enabled())) return;
    if (message==WM_KEYDOWN || message==WM_SYSKEYDOWN) {
        if (!host3d::mouse_foreground()) return;
        using_pad=false;
        if (world_map_open && key==VK_F1 && !(data & (1u<<30))) { legend_toggle=true; held[key]=true; }
        if (name_open && typing_vk((unsigned)key)) held[key]=true;
        return;
    }
    if (!owner || !host3d::mouse_foreground()) return;
    Input e;
    e.generation=owner;
    if (message==WM_CHAR) {
        if (!name_open) return;
        if (key>127) { notice(1); return; } // an IME or another layout: the game's buffer holds A-Z, 0-9 and spaces
        char c=(char)key;
        if (c>='a' && c<='z') c-=32;
        if (!letter(c) && c!='\b' && c!='\r') {
            if (c>=' ' && c!=0x7f) notice(1);
            return;
        }
        if (c=='\r' && (data & (1u<<30))) return; // a held Enter cannot submit the next page
        e.action=Action::Type;
        e.text+=c;
    } else {
        if (message!=WM_MOUSEMOVE && message!=WM_MOUSEWHEEL && message!=WM_LBUTTONDOWN && message!=WM_LBUTTONUP && message!=WM_RBUTTONDOWN) return;
        POINT pt={(short)LOWORD(data),(short)HIWORD(data)};
        if (message==WM_MOUSEWHEEL) {
            ScreenToClient(window,&pt);
            e.action=Action::Wheel;
            static int remainder;
            remainder+=GET_WHEEL_DELTA_WPARAM(key);
            e.delta=std::clamp(remainder/WHEEL_DELTA,-32,32);
            remainder%=WHEEL_DELTA;
            if (!e.delta) return;
        }
        if (message==WM_LBUTTONDOWN) { e.action=Action::Click; held[VK_LBUTTON]=true; }
        if (message==WM_LBUTTONUP) e.action=Action::Release;
        e.hold=(key & MK_LBUTTON)!=0;
        if (message==WM_RBUTTONDOWN) { e.action=Action::Back; held[VK_RBUTTON]=true; }
        RECT r;
        if (!GetClientRect(window,&r) || !r.right || !r.bottom) return;
        e.position=true; e.x=(float)pt.x/r.right; e.y=(float)pt.y/r.bottom;
    }
    queue(std::move(e));
}
void on_swap(uint32_t frame)
{
    if (!installed) return;
    const auto active_page=native::current();
    world_map_open=active_page.map() && g_cfg.port_menu;
    if (legend_toggle.exchange(false) && world_map_open) native::toggle_map_legend();
    if (!g_cfg.ui_mouse) {
        if (page.map() && !world_map_open) native::map_frame({},frame);
        page=active_page;
        map_shown=world_map_open;
        box_shown=g_cfg.port_menu && page.name_box();
        pointer_shown=false;
        if (box_shown) update_box();
        if (map_shown || box_shown) draw(box_shown,false);
        return;
    }
    set_page(active_page,frame);
    if (window_test::enabled()) window_test::frame(frame);
    if (name_open!=ime_off && host3d::window()) {
        ime_off=name_open;
        PostMessageW(host3d::window(),WM_APP_NAME_IME,ime_off,0);
    }
    if (resample_cursor.exchange(false)) {
        have_position=false; in_picture=false; dragging_map=false; last_target=-1;
        if (page.map()) { sm2map::cancel_drag(); native::cancel_map_input(); }
    }
    bool front=host3d::mouse_foreground();
    map_shown=false;
    bool available=page.object && (front || !script.empty() || window_test::enabled());
    if (!available && script.empty()) {
        if(page.map()) {
            dragging_map=false; sm2map::cancel_drag();
            native::cancel_map_input();
            map_shown=world_map_open;
            if (map_shown) draw(false,false);
        }
        box_shown=pointer_shown=false;
        cursor_hidden(false);
        native::next_frame(false);
        if (window_test::enabled()) window_test::save_frame();
        return;
    }
    Geometry geometry;
    if (front && page.object && !have_position) {
        POINT p; RECT r;
        HWND w=host3d::window();
        if (host3d::mouse_screen_point(&p) && ScreenToClient(w,&p) && GetClientRect(w,&r) && r.right && r.bottom) {
            pointer_x=(float)p.x/r.right; pointer_y=(float)p.y/r.bottom; have_position=true;
        }
    }
    if (have_position) in_picture=geometry.locate(pointer_x,pointer_y);
    std::vector<Input> events;
    {
        std::lock_guard lock(input_mutex);
        events.swap(pending);
    }
    while (next_input<script.size() && script[next_input].frame<=frame) events.push_back(script[next_input++]);
    for (const auto &e:events) {
        if ((!front || sm2menu::blocking()) && !e.script) continue;
        apply(e,geometry,frame);
        set_page(g_cfg.ui_mouse?native::current():native::Page{},frame);
    }
    if (sm2menu::blocking()) { // the port's menu over the game's title: it draws its own pointer and sets the cursor
        box_shown=pointer_shown=false;
        cursor_stale=true;
        if (window_test::enabled()) window_test::save_frame();
        native::next_frame(false);
        return;
    }
    if(page.map()) native::map_frame(page,frame);
    bool visible=page.object && have_position && in_picture && !using_pad && (front || !script.empty());
    if (front && page.object) {
        POINT pt;
        if (!host3d::mouse_screen_point(&pt) || !host3d::mouse_over_window(pt)) visible=false;
    }
    cursor_hidden(front && page.object && (using_pad || visible));
    bool box=box_on() && available;
    if (box) {
        if (have_position && in_picture && !using_pad) name_hover=box_target(geometry.x,geometry.y);
        else name_hover=-1;
        update_box();
    }
    box_shown=box; pointer_shown=visible; map_shown=page.map() && g_cfg.port_menu;
    if (box || visible || map_shown) draw(box,visible);
    if (window_test::enabled()) window_test::save_frame();
    native::next_frame(page.object && (front || !script.empty()));
}

void draw_between()
{
    if (installed && (box_shown || pointer_shown || map_shown)) draw(box_shown,pointer_shown);
    sm2menu::draw_between(); // the port's menu over the game's title
}

void window_test::inspect(unsigned frame)
{
    Geometry g; g.locate(pointer_x,pointer_y);
    const auto now=native::current();
    native::trace(now,frame);
    logf("[ui-window] inspect page=%d owner=%u pos=%d inside=%d xy=%.1f,%.1f pad=%d capture=%d block=%d",
         now.id,generation.load(),(int)have_position,(int)in_picture,g.x,g.y,(int)using_pad.load(),
         (int)host3d::mouse_captured(),(int)sm2menu::blocking());
    std::vector<native::Hit> hits;
    native::layout(now,hits);
    for (const auto &h:hits) logf("[ui-window] box kind=%d id=%d rect=%.1f,%.1f,%.1f,%.1f",(int)h.kind,h.index,h.l,h.t,h.r,h.b);
}
}
