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

// The port's name page over the game's name entry (menu/ draws it; the game's page stays under it and does the work).
// Every key still goes through the page's own handlers: its 10-letter limit, the untouched default, the cheat name.
constexpr UINT WM_APP_NAME_IME = WM_APP + 0x57; // wParam 1: the window has no IME while a name can be typed
std::atomic<int> name_notice;                  // 1 not a letter or digit, 2 full (shown for a while)
std::atomic<ULONGLONG> name_notice_at, name_typed_at;
menuui::NameState name_state;
menuui::NameHit name_hit;
int name_hover=-1;
bool name_back; // the game's legend on the page has B (back), collected while the page is up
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
    name_back=false;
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
// The port's name page: at boot and from the pause screen with the port's menus; without them only the boot page for
// the keyboard and mouse (the game's own page has no text box).
bool box_on() { return installed && page.naming() && (g_cfg.port_menu || (!using_pad && page.name_box())); }
// the page's item under the pointer (fractions of the frame), -1 none
int box_target(float fx,float fy)
{
    for (int i=0;i<menuui::kNameItems;i++) {
        const menuui::Box &b=name_hit.cells[i];
        if (b.w>0 && fx>=b.x && fx<b.x+b.w && fy>=b.y && fy<b.y+b.h) return i;
    }
    return -1;
}
// the pointer over an item moves the game's selection there (its own sound), as a controller would
void hover_box(float fx,float fy)
{
    int h=box_target(fx,fy);
    if (h>=0 && h!=name_hover) native::select(page,{native::Kind::Row,h,0,0,0,0});
    name_hover=h;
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
void apply_box(const Input &e,bool moved)
{
    switch (e.action) {
    case Action::Type:
        using_pad=false;
        for (char c:e.text) type_name(c);
        break;
    case Action::Move:
        if (moved) using_pad=false;
        if (!using_pad) hover_box(pointer_x,pointer_y);
        break;
    case Action::Click: {
        using_pad=false;
        int h=box_target(pointer_x,pointer_y);
        if (e.script) logf("[ui-name] click %.3f,%.3f target=%d",pointer_x,pointer_y,h);
        if (h<0 || (h==menuui::kNameStart && name_state.length==0)) break; // the game refuses an empty name
        native::Name n{};
        if (h<=36 && native::name(page,n) && !n.untouched && n.length>=10) notice(2);
        else name_notice=0;
        name_hover=h;
        native::confirm(page,{native::Kind::Row,h,0,0,0,0}); // the game's own A on that item
        name_typed_at=GetTickCount64();
        break;
    }
    case Action::Back:
        using_pad=false;
        if (name_state.back) native::button(page,native::B);
        break;
    case Action::Inspect:
        for (int i=0;i<menuui::kNameItems;i++) {
            const menuui::Box &b=name_hit.cells[i];
            if (b.w>0) logf("[ui-name] cell %d rect=%.4f,%.4f,%.4f,%.4f",i,b.x,b.y,b.x+b.w,b.y+b.h);
        }
        logf("[ui-name] state selection=%d mask=%llx back=%d pad=%d",name_state.grid_selection,
             (unsigned long long)name_state.grid_mask,(int)name_state.back,(int)name_state.pad);
        break;
    default: // the wheel would only move the selection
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
    s.grid_selection = native::selection(page);
    const auto hint = sm2prompt::display_mode();
    s.ps = hint == sm2prompt::Mode::PlayStation ||
        ((hint == sm2prompt::Mode::Keyboard || hint == sm2prompt::Mode::Original) && sm2prompt::last_device() == sm2prompt::Mode::PlayStation);
    const auto pad = pad_map();
    for (int action : {sm2pad::Jump, sm2pad::Attack, sm2pad::Web, sm2pad::Counter}) // A X Y B
        s.pad_keys.emplace_back(sm2pad::phys_xbox(pad.src[action]));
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
        if (h.kind==native::Kind::Row && h.index>=0 && h.index<menuui::kNameItems) s.grid_mask |= 1ull<<h.index;
        if (h.kind==native::Kind::Hint && h.index==native::B) name_back=true;
    }
    s.back=name_back;
    if (g_cfg.background && (s.pad!=name_state.pad || s.grid_selection!=name_state.grid_selection || s.back!=name_state.back
        || s.grid_mask!=name_state.grid_mask))
        logf("[ui-name] grid=%d cell=%d mask=%llx back=%d text=%s", int(s.pad), s.grid_selection,
             (unsigned long long)s.grid_mask, int(s.back), narrow(s.text).c_str());
    if (s.text!=name_state.text || s.selected!=name_state.selected || s.notice!=name_state.notice || s.hover!=name_state.hover)
        logf("[ui-name] text=\"%s\" length=%d default=%d notice=%d hover=%d",narrow(s.text).c_str(),s.length,
             (int)s.selected,s.notice,s.hover);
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
    if (box_on()) { // the whole frame is the port's page
        apply_box(e,moved);
        if (e.script) native::trace(native::current(),frame);
        return;
    }
    if (e.position && !in_picture) { last_target=-1; return; }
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
            sm2menu::draw_name_box(name_state,name_hit,caret,w,h);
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
        if (name_open && key==VK_ESCAPE && owner && !(data & (1u<<30))) { // the name page's back (the game reads Esc as START)
            held[key]=true;
            Input e;
            e.generation=owner;
            e.action=Action::Back;
            queue(std::move(e));
        }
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
        box_shown=g_cfg.port_menu && page.naming();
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
        }
        // with the window in the background the port's name page stays up; its input waits for the foreground
        box_shown=box_on() && page.object;
        if (box_shown) { name_hover=-1; update_box(); }
        if (map_shown || box_shown) draw(box_shown,false);
        pointer_shown=false;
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
    const bool box_before=box_on() && available; // the game's frame under this swap still holds its name page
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
    bool visible=page.object && have_position && (in_picture || box_on()) && !using_pad && (front || !script.empty());
    if (front && page.object) {
        POINT pt;
        if (!host3d::mouse_screen_point(&pt) || !host3d::mouse_over_window(pt)) visible=false;
    }
    cursor_hidden(front && page.object && (using_pad || visible));
    bool box=box_on() && available;
    if (box) {
        if (have_position && !using_pad) hover_box(pointer_x,pointer_y);
        else name_hover=-1;
        update_box();
    }
    // a click or key left the name page during this swap: this frame was drawn with the game's page, so the port's
    // page stays over it once more (the next frame has the page the game went to, or the port's page for it)
    const bool box_last=!box && box_before;
    box_shown=box; pointer_shown=visible; map_shown=page.map() && g_cfg.port_menu;
    if (box || box_last || visible || map_shown) draw(box || box_last,visible);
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
