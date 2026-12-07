#include "sm2_uimouse_test.h"
#include "sm2_uimouse_native.h"
#include "common.h"
#include "d3d/host.h"
#include "d3d/draw.h"
#include "sm2_ini.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

namespace sm2ui::window_test {
namespace {
enum class Op { Resize, Move, Click, Right, Down, Up, Wheel, KeyDown, KeyUp, Text, Focus, Raw, Shot, Inspect, Fixture, End };
struct Event {
    unsigned tick;
    Op op;
    int x=0, y=0, value=0;
    std::string text;
};
std::vector<Event> game_events, menu_events;
size_t next_game, next_menu;
bool configured;
std::atomic<bool> foreground{true};
std::array<std::atomic<bool>,256> keys{};
std::mutex point_mutex;
POINT cursor{};
RECT bounds{};
bool clipped;
std::string shot;

bool parse(std::istringstream &s, Event &e) {
    std::string op;
    if (!(s >> op)) return false;
    if (op=="resize") e.op=Op::Resize;
    else if (op=="move") e.op=Op::Move;
    else if (op=="click") e.op=Op::Click;
    else if (op=="right") e.op=Op::Right;
    else if (op=="down") e.op=Op::Down;
    else if (op=="wheel") e.op=Op::Wheel;
    else if (op=="raw") e.op=Op::Raw;
    else if (op=="up") e.op=Op::Up;
    else if (op=="kd") e.op=Op::KeyDown;
    else if (op=="ku") e.op=Op::KeyUp;
    else if (op=="text") e.op=Op::Text;
    else if (op=="focus") e.op=Op::Focus;
    else if (op=="shot") e.op=Op::Shot;
    else if (op=="inspect") e.op=Op::Inspect;
    else if (op=="fixture") e.op=Op::Fixture;
    else if (op=="end") e.op=Op::End;
    else return false;
    switch(e.op) {
    case Op::Resize:
        if (!(s>>e.x>>e.y) || e.x<480 || e.y<360 || e.x>4096 || e.y>2160) return false;
        break;
    case Op::Move: case Op::Click: case Op::Right: case Op::Down: case Op::Raw: case Op::Wheel:
        if (!(s >> e.x >> e.y) || std::abs((long long)e.x)>16384 || std::abs((long long)e.y)>16384) return false;
        if (e.op==Op::Wheel && (!(s>>e.value) || !e.value || e.value < -32 || e.value>32)) return false;
        break;
    case Op::KeyDown: case Op::KeyUp: case Op::Focus:
        if (!(s>>e.value) || e.value<0 || e.value>(e.op==Op::Focus?1:255)) return false;
        break;
    case Op::Text:
        if (s.get()!=' ' || !std::getline(s,e.text) || e.text.empty()) return false;
        return true;
    case Op::Shot: case Op::Fixture:
        if (!(s>>e.text) || e.text.size()>64 || e.text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=e.text.npos) return false;
        break;
    default: break;
    }
    std::string extra;
    return !(s>>extra);
}
void clamp_cursor() {
    if (!clipped) return;
    cursor.x=std::clamp(cursor.x,bounds.left,bounds.right-1);
    cursor.y=std::clamp(cursor.y,bounds.top,bounds.bottom-1);
}
void dispatch(const Event &e,unsigned frame,bool menu) {
    HWND h=host3d::window();
    POINT p{e.x,e.y};
    if (e.op==Op::Move || e.op==Op::Click || e.op==Op::Down || e.op==Op::Right || e.op==Op::Wheel) {
        ClientToScreen(h,&p);
        { std::lock_guard lock(point_mutex); cursor=p; clamp_cursor(); p=cursor; }
        ScreenToClient(h,&p);
    } else {
        screen_point(&p); ScreenToClient(h,&p);
    }
    LPARAM loc=MAKELPARAM(p.x,p.y);
    auto send=[&](UINT msg, WPARAM wp=0) { SendMessageW(h,msg,wp,loc); };
    logf("[ui-window] %s=%u op=%d client=%ld,%ld focus=%d captured=%d",menu?"menu":"frame",
         frame,(int)e.op,p.x,p.y,(int)focused(),(int)host3d::mouse_captured());
    switch(e.op) {
    case Op::Resize: {
        RECT rc{0,0,e.x,e.y};
        AdjustWindowRectEx(&rc,GetWindowLongW(h,GWL_STYLE),false,GetWindowLongW(h,GWL_EXSTYLE));
        SetWindowPos(h,nullptr,0,0,rc.right-rc.left,rc.bottom-rc.top,SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
        break;
    }
    case Op::Move: send(WM_MOUSEMOVE,keys[VK_LBUTTON]?MK_LBUTTON:0); break;
    case Op::Click: case Op::Down:
        host3d::test_mouse_packet(0,0,RI_MOUSE_LEFT_BUTTON_DOWN);
        keys[VK_LBUTTON]=true; send(WM_LBUTTONDOWN,MK_LBUTTON);
        if (e.op==Op::Click) { host3d::test_mouse_packet(0,0,RI_MOUSE_LEFT_BUTTON_UP); keys[VK_LBUTTON]=false; send(WM_LBUTTONUP); }
        break;
    case Op::Up: host3d::test_mouse_packet(0,0,RI_MOUSE_LEFT_BUTTON_UP); keys[VK_LBUTTON]=false; send(WM_LBUTTONUP); break;
    case Op::Right:
        host3d::test_mouse_packet(0,0,RI_MOUSE_RIGHT_BUTTON_DOWN); keys[VK_RBUTTON]=true; send(WM_RBUTTONDOWN,MK_RBUTTON);
        host3d::test_mouse_packet(0,0,RI_MOUSE_RIGHT_BUTTON_UP); keys[VK_RBUTTON]=false; send(WM_RBUTTONUP); break;
    case Op::Wheel:
        host3d::test_mouse_packet(0,0,RI_MOUSE_WHEEL,(SHORT)(e.value*WHEEL_DELTA));
        ClientToScreen(h,&p);
        SendMessageW(h,WM_MOUSEWHEEL,MAKEWPARAM(0,e.value*WHEEL_DELTA),MAKELPARAM(p.x,p.y)); break;
    case Op::KeyDown: case Op::KeyUp:
        keys[e.value]=e.op==Op::KeyDown;
        SendMessageW(h,keys[e.value]?WM_KEYDOWN:WM_KEYUP,e.value,1);
        if (keys[e.value] && (e.value==VK_RETURN || e.value==VK_BACK)) SendMessageW(h,WM_CHAR,e.value,1);
        break;
    case Op::Text:
        for (unsigned char c:e.text) SendMessageW(h,WM_CHAR,c,1);
        break;
    case Op::Focus:
        foreground=e.value!=0;
        if (!foreground) { for (auto &k:keys) k=false; SendMessageW(h,WM_KILLFOCUS,0,0); }
        SendMessageW(h,WM_ACTIVATE,foreground?WA_ACTIVE:WA_INACTIVE,0);
        break;
    case Op::Raw: host3d::test_mouse_packet(e.x,e.y); break;
    case Op::Shot: shot=e.text; if (menu) save_frame(); break;
    case Op::Inspect: inspect(frame); break;
    case Op::Fixture: logf("[ui-window] fixture %s opened=%d",e.text.c_str(),(int)native::fixture(e.text.c_str())); break;
    case Op::End: request_exit(0,"ui-window test complete"); break;
    }
}
}
bool load(const std::wstring &file) {
    std::ifstream f{std::filesystem::path(file)};
    if (!f || configured) return false;
    std::string line;
    while (std::getline(f,line)) {
        std::istringstream s(line);
        char clock;
        if (!(s>>clock) || clock=='#') continue;
        if (clock=='S') {
            std::string setting,value,extra;
            if (!(s>>setting>>value) || (s>>extra) || setting!="startup_menu" || (value!="0" && value!="1")) return false;
            sm2ini::parse(g_cfg,setting,value.c_str());
            continue;
        }
        Event e{};
        if ((clock!='F' && clock!='M') || !(s>>e.tick) || !e.tick || !parse(s,e)) return false;
        auto &events=clock=='F'?game_events:menu_events;
        if (!events.empty() && e.tick<events.back().tick) return false;
        events.push_back(std::move(e));
    }
    configured=f.eof() && !game_events.empty();
    return configured;
}
bool enabled() { return configured; }
bool focused() { return foreground; }
bool key_down(int vk) { return (unsigned)vk<keys.size() && keys[vk]; }
bool screen_point(POINT *p) { std::lock_guard lock(point_mutex); *p=cursor; return true; }
void clip(const RECT *r) {
    std::lock_guard lock(point_mutex);
    clipped=r && r->right>r->left && r->bottom>r->top;
    if (clipped) { bounds=*r; clamp_cursor(); }
    logf("[ui-window] clip=%d screen=%ld,%ld,%ld,%ld",(int)clipped,bounds.left,bounds.top,bounds.right,bounds.bottom);
}
void frame(unsigned f) {
    if (f==1) {
        RECT frame,pic; host3d::frame_layout(&frame,&pic);
        POINT origin{}; ClientToScreen(host3d::window(),&origin);
        logf("[ui-window] visible=%d real_foreground=%d origin=%ld,%ld frame=%ldx%ld picture=%ld,%ld..%ld,%ld startup_menu=%d",
             (int)IsWindowVisible(host3d::window()),(int)(GetForegroundWindow()==host3d::window()),origin.x,origin.y,
             frame.right,frame.bottom,pic.left,pic.top,pic.right,pic.bottom,(int)g_cfg.startup_menu);
    }
    while(next_game<game_events.size() && game_events[next_game].tick<=f) dispatch(game_events[next_game++],f,false);
}
void menu_tick(unsigned t) {
    while(next_menu<menu_events.size() && menu_events[next_menu].tick<=t) dispatch(menu_events[next_menu++],t,true);
}
void save_frame() {
    if (shot.empty()) return;
    RECT frame,picture;
    host3d::frame_layout(&frame,&picture);
    IDirect3DSurface9 *surface=nullptr;
    bool ok=false;
    if (!g_cfg.screenshot_dir.empty() && SUCCEEDED(host3d::dev()->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&surface))) {
        auto path=std::filesystem::path(g_cfg.screenshot_dir)/(shot+".png");
        ok=xd3d::save_surface_png(surface,path.c_str(),false,&frame);
        surface->Release();
    }
    logf("[ui-window] screenshot %s saved=%d",shot.c_str(),(int)ok);
    shot.clear();
}
}
