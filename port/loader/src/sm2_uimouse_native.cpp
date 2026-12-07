// World XBE. Page ownership, coordinates and selection come from FE objects. Only the
// bottom legend needs the NGL draw list: its localized buttons and labels form one text object.
#include "sm2_uimouse_native.h"
#include "sm2_map_bar.h"
#include "sm2_control_text.h"
#include "sm2_prompts.h"
#include "settings.h"
#include "common.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>

namespace sm2ui {
namespace { std::atomic<uint32_t> map_output, skip_until; }
uint32_t map_buttons() {
    uint32_t result=map_output.load(std::memory_order_relaxed);
    if (uint32_t end=skip_until.load()) {
        if (g_frame_count.load()<end && native::current().skip()) result |= 1u<<16; // native Xbox A
        else skip_until=0;
    }
    return result;
}
}

namespace sm2ui::native {
namespace {
using Obj = uintptr_t;
template<class T> T at(Obj base, size_t offset = 0) { return *reinterpret_cast<const T *>(base + offset); }
Obj obj(Obj base, size_t offset) { return at<Obj>(base, offset); }
template<class R, class... Args> R method(Obj base, unsigned slot, Args... args)
{
    return reinterpret_cast<R(__thiscall *)(Obj, Args...)>(obj(at<Obj>(base),slot))(base, args...);
}
constexpr Obj pause_vt = 0x46F3D8, front_vt = 0x46F430, name_vt = 0x46EC68;
constexpr Obj shop_vt = 0x46E280, dialog_vt = 0x46E7D8, options_vt = 0x46DFA0;
constexpr Obj results_vt = 0x46EBB0;
constexpr Obj swing_vt = 0x46E8D8, slot_vt = 0x46E4A8, wrapped_text_vt = 0x46E990;
constexpr Obj front_save_vt = 0x46EFF0, key_entry_vt = 0x46EAF0;
constexpr int title_id = -2;
std::deque<unsigned> map_taps;
unsigned tap_mask, pan_mask, release_tap, next_tap, release_pan;

Page find_page()
{
    Obj ui = at<Obj>(0x4F6AE0), hud = at<Obj>(0x4F6ADC);
    if (ui && at<Obj>(ui) == pause_vt && !at<bool>(ui,96)) {
        int id = at<int>(ui,24);
        if (id >= 0 && id < 14) {
            if (at<bool>(ui,99) || (hud && at<bool>(hud,381))) id = 12;
            Obj page = obj(obj(ui,16), 4 * id);
            if (page) {
                int mode = 0;
                if (id == 9) mode = at<bool>(page,27329);
                if (id == 11) mode = at<bool>(page,112);
                if (id == 12) mode = at<int>(page,196);
                if (id == 7) mode = at<int>(page,188);
                return {ui, page, id, mode, false};
            }
        }
    }
    Obj fe = at<Obj>(0x4F6AE4), scene = at<Obj>(0x4F6AE8);
    // MAIN_MAP lives in the HUD. Its own input loop never enters the FE system.
    if (hud && scene && !at<bool>(scene,30)) {
        Obj map=obj(hud,84);
        if (map && at<bool>(map,20473) && at<bool>(map,20474) && at<Obj>(map))
            return {hud,map,-3,0,false};
        // sub_209F50 renders HUD+148 at the bottom right. Keep the movie's own skip
        // eligibility: only accept its visible, localized "~cross SKIP" label (World ID 44).
        Obj game=at<Obj>(0x500E90), label=obj(hud,148);
        if (game && at<bool>(game,487) && label && at<Obj>(label)==wrapped_text_vt && at<bool>(label,181)) {
            Obj table=obj(game,232);
            const char *caption=at<const char *>(label,104);
            const char *skip=table && obj(table,0) ? at<const char *>(obj(table,0),44*4) : nullptr;
            // FE has expanded the resource's controller tag to the button-font character.
            if (caption && skip && caption[0]=='"' && !std::strncmp(skip,"~cross",6)
                    && !std::strcmp(caption+1,skip+6))
                return {hud,label,-4,0,false};
        }
    }
    if (!fe || at<Obj>(fe) != front_vt || !scene) return {};
    int state = at<int>(fe,76);
    if (state == 3 && at<bool>(scene,29) && !at<bool>(scene,28))
        return {fe, scene, title_id, state, true};
    if (state != 4 && state != 5 && state != 6 && state != 8) return {};
    int id = at<int>(fe,24);
    if (id < 0 || id >= 4 || !obj(fe,16)) return {};
    Obj page = obj(obj(fe,16),4*id);
    // Page zero performs the memory-unit check and has no controls of its own.
    if (id == 0 || !page) return {};
    return {fe,page,id,at<Obj>(page)==front_save_vt ? at<int>(page,136) : state,true};
}

// Only the game render thread records a bounded set of button glyphs and the following
// label in the footer. Fonts, pointers and borrowed game strings never survive this call.
struct Span { float x, y, w; char icon; };
std::array<Span,64> spans;
size_t span_count;
std::atomic<DWORD> render_thread;
std::atomic<uint8_t> collecting;
struct DrawArgs { Obj font; const char *text; float x,y,z; uint32_t color; float sx,sy; };
void __cdecl record(const DrawArgs *a)
{
    if (GetCurrentThreadId() != render_thread || !(a->color >> 24) || a->y < 370 || a->y > 457
        || !a->font || !a->text || !*a->text || span_count == spans.size()) return;
    bool glyph = a->font == at<Obj>(0x4F6AD4);
    int w=0, h=0;
    reinterpret_cast<void(__cdecl *)(Obj,const char *,int *,int *,float,float,int)>(0x350CA0)(
        a->font,a->text,&w,&h,a->sx,a->sy,1);
    char icon=glyph && !a->text[1] ? a->text[0] : char(0);
    spans[span_count++] = {a->x,a->y,icon ? sm2prompt::footer_width(icon,a->sx,(float)w) : (float)w,icon};
}
// The original entry starts with one 5-byte absolute MOV. Preserve all registers,
// including live x87 and SSE state in the optimized Xbox and Chinese callers.
__declspec(naked) void add_string()
{
    __asm {
        pushfd
        cmp byte ptr [collecting], 0
        je original
        pushad
        mov eax, esp
        and esp, -16
        sub esp, 528
        fxsave [esp]
        mov [esp+512], eax
        add eax, 40
        push eax
        call record
        add esp, 4
        fxrstor [esp]
        mov esp, [esp+512]
        popad
    original:
        popfd
        mov eax, dword ptr ds:[0050BDF0h]
        push 00351015h
        ret
    }
}

Hit text_box(Obj text, Kind kind, int index, float pad=4)
{
    float x=at<float>(text,128), y=at<float>(text,132);
    float w=method<float>(text,200), h=method<float>(text,204);
    int flags=at<int>(text,160);
    if ((flags&0xF0)==32) x-=w*.5f;
    if ((flags&0xF0)==64) x-=w;
    if ((flags&0xF00)==512) y-=h*.5f;
    if ((flags&0xF00)==1024) y-=h;
    return {kind,index,x-pad,y-2,x+w+pad,y+h+2};
}
void include_box(Hit &a, const Hit &b) {
    a.l=std::min(a.l,b.l); a.r=std::max(a.r,b.r);
    a.t=std::min(a.t,b.t); a.b=std::max(a.b,b.b);
}
void swing_row(Obj page, Hit &hit) {
    // 1FE7F0 owns the two wrapped descriptions (IDs 118/119). 20BA70 resolves
    // SO_icon_normal / SO_icon_easy. Read the same PANEL vertices that 1E7F20 moves.
    if (hit.index<0 || hit.index>1) return;
    Obj desc=obj(page,96+4*hit.index), icon=obj(page,108+4*hit.index);
    if (desc) include_box(hit,text_box(desc,Kind::Row,hit.index));
    if (!icon || !obj(icon,108)) return;
    auto count=at<uint16_t>(icon,112);
    if (count>16) return;
    for (unsigned q=0;q<count;++q) {
        Obj v=obj(icon,108)+q*168+64;
        for (int n=0;n<4;++n,v+=20) {
            float x=at<float>(v), y=at<float>(v,4);
            include_box(hit,{Kind::Row,hit.index,x-2,y-2,x+2,y+2});
        }
    }
}
void rows(const Page &p, std::vector<Hit> &out)
{
    Obj first=obj(p.object,4), item=first;
    int flags=at<int>(p.object,76), count=at<int>(p.object,60);
    if (count<=0 || count>256) return;
    int remaining=count;
    if (flags&1) {
        item=obj(p.object,8);
        remaining=std::min(count,at<int>(p.object,72));
    }
    for (int i=0; item && i<count && remaining>0; ++i) {
        bool disabled=at<bool>(item,41);
        if (!disabled || !(flags&128)) --remaining;
        if (!disabled && at<Obj>(item)==key_entry_vt && obj(item,12)==p.object && obj(item,36)) {
            int index=at<int>(item,32);
            if (!p.front && p.id==7 && p.mode==1 && index!=0) { item=obj(item,4); continue; }
            Obj text=obj(item,36);
            Hit hit=text_box(text,Kind::Row,index);
            if (p.naming() && index<36) {
                float x=at<float>(text,128), y=at<float>(text,132);
                hit={Kind::Row,index,x-14,y-14,x+14,y+14};
            } else if (at<Obj>(p.object)==swing_vt) {
                swing_row(p.object,hit);
            } else if (at<Obj>(p.object)==slot_vt && index>=0 && index<3) {
                // 1F8BC0 creates one right-aligned date per slot. An occupied slot may
                // render only its number in the left label. Preserve the date's full
                // hit area and fill the space between columns for this row only.
                Obj date=obj(p.object,124+4*index);
                int spacing=at<int>(p.object,64);
                if (date && at<bool>(date,181) && spacing>0) {
                    Hit stamp=text_box(date,Kind::Row,index);
                    out.push_back(stamp);
                    hit.l=std::min(hit.l,stamp.l); hit.r=std::max(hit.r,stamp.r);
                    hit.b=std::max(hit.b,hit.t+spacing-.01f);
                }
            } else if (at<Obj>(p.object)==options_vt) {
                hit.l=std::min(hit.l,84.0f);
                hit.r=std::max(hit.r,558.0f); // value and volume bars are part of this row
            }
            if (hit.r>hit.l && hit.b>hit.t && hit.r>0 && hit.l<640 && hit.b>0 && hit.t<480)
                out.push_back(hit);
        }
        item=obj(item,4);
        if (!item && (flags&3)==3) item=first;
    }
}
int glyph_button(char c)
{
    switch(c) {
    case '"': return A; case '%': return B; case '#': return X; case '$': return Y;
    case '-': return Start; case '&': return LT; case '!': return RT;
    case '+': return Left; case '*': return Right; case ')': return Up; case ',': return Down;
    case '/': return Down; case '.': return Right; case '0': return Down;
    default: return 0;
    }
}
void legend(std::vector<Hit> &out)
{
    std::sort(spans.begin(),spans.begin()+span_count,[](const Span &a,const Span &b){return a.x < b.x;});
    for (size_t i=0;i<span_count;i++) {
        const Span &s=spans[i];
        int code=glyph_button(s.icon);
        if (!code) continue;
        float right=s.x+s.w;
        for (size_t j=i+1;j<span_count;j++) {
            const Span &next=spans[j];
            if (std::fabs(next.y-s.y)>24 || next.x<right-3) continue;
            if (next.icon || next.x>right+12) break;
            right=std::max(right,next.x+next.w);
        }
        out.push_back({Kind::Hint,code,s.x-2,s.y-2,right+2,s.y+32});
    }
}
Obj selected(const Page &p) { return obj(p.object,16); }
void shop_layout(const Page &p, std::vector<Hit> &out)
{
    Obj page=p.object;
    if (p.mode) {
        for (int n=0;n<2;n++) out.push_back(text_box(obj(page,27256+4*n),Kind::ShopAnswer,n));
        return;
    }
    int count=std::min(10,at<int>(page,27316));
    // US_ALL's strip has ten visible small icons. The panel getter at +164 reports
    // the live quad center, including the strip's scrolling displacement.
    int bias=at<bool>(page,27332)?1:0;
    for (int n=0;n<count;n++) {
        Obj quad=obj(page,27208+4*(n+bias));
        if (!quad) continue;
        float x=0,y=0;
        method<void>(quad,164,&x,&y);
        out.push_back({Kind::ShopItem,n,x-21,y-23,x+21,y+23});
    }
    Obj purchase=obj(page,27280);
    if (purchase && at<bool>(purchase,181)) out.push_back(text_box(purchase,Kind::Hint,A));
}
bool bar_ready=false, legend_open=false;
void map_layout(const Page &p,std::vector<Hit> &out)
{
    if (bar_ready) {
        for (int i=0;i<sm2map::cells;++i) {
            out.push_back(sm2map::cell(true,i));
            out.push_back(sm2map::cell(false,i));
        }
        return;
    }
    Obj panel=at<Obj>(p.object);
    int first=at<bool>(panel,252)?-1:-2, tab=at<int>(p.object,20200);
    for(int i=0;i<4;i++) {
        Obj label=obj(panel,224+4*i);
        if (!label) continue;
        Hit h=text_box(label,Kind::Tab,(tab+first+i+4)%4,6);
        float cx=(h.l+h.r)*.5f;
        if(cx<50 || cx>590) continue;
        h.l=std::min(h.l,cx-72); h.r=std::max(h.r,cx+72); h.t-=5; h.b+=5;
        out.push_back(h);
    }
    legend(out);
}
}

bool Page::naming() const { return object && id>=0 && at<Obj>(object)==name_vt; }
// 0x20CF80: byte 596 set = the page entered from the pause system, with other buttons (2*596+38).
bool Page::name_box() const { return naming() && front && !at<bool>(object,596); }
bool install()
{
    auto *entry=reinterpret_cast<uint8_t *>(0x351010);
    const uint8_t original[]={0xa1,0xf0,0xbd,0x50,0};
    if (memcmp(entry,original,5) || obj(pause_vt,64)!=0x20F1E0 || obj(front_vt,64)!=0x1EA7C0)
        return false;
    DWORD old;
    if (!VirtualProtect(entry,5,PAGE_EXECUTE_READWRITE,&old)) return false;
    int32_t rel=static_cast<int32_t>((uintptr_t)&add_string-(uintptr_t)(entry+5));
    memcpy(entry+1,&rel,4);
    *entry=0xe9;
    FlushInstructionCache(GetCurrentProcess(),entry,5);
    VirtualProtect(entry,5,old,&old);
    return true;
}
Page current()
{
    // Globals are built in stages during startup and torn down on a level change.
    __try { return find_page(); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return {}; }
}
bool gameplay_mouse_allowed()
{
    if (!g_cfg.known_build) return true;
    // The input poll also runs in the boot FE, across loading, and inside movie scripts.
    // Gate on a live player and the native owners, independently of pointer visibility.
    __try {
        if (!at<bool>(0x4B1B70) || at<Obj>(0x4F6AE4)) return false;
        Obj game=at<Obj>(0x500E90), world=at<Obj>(0x4F6EA8), ui=at<Obj>(0x4F6AE0);
        Obj hud=at<Obj>(0x4F6ADC), scene=at<Obj>(0x4F6AE8);
        if (!game || !world || !ui || !hud || !scene || !obj(world,428) || !obj(game,224)) return false;
        // The native state stack changes from 4 (loading) to 5 (playing). The FE can
        // already have a world and hero while the title/drive check owns the controls.
        if (reinterpret_cast<int(__thiscall *)(Obj)>(0x22E1C0)(game)!=5) return false;
        Obj map=obj(hud,84);
        return !at<bool>(game,487) && !at<bool>(game,498) && !at<bool>(scene,30)
            && !at<bool>(hud,384) && at<int>(ui,24)<0 && !at<bool>(ui,99) && !at<bool>(hud,381)
            && !(map && (at<bool>(map,20472) || at<bool>(map,20473)));
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void next_frame(bool collect)
{
    render_thread=GetCurrentThreadId();
    span_count=0;
    collecting=collect;
}
void layout(const Page &p, std::vector<Hit> &out)
{
    out.clear();
    if (!p.object) return;
    if (!p.front && p.id==7 && (p.mode==2 || p.mode==3)) return; // progress-only disk read/write
    if (p.skip()) {
        out.push_back(text_box(p.object,Kind::Hint,A,5));
        return;
    }
    if (p.id==title_id) {
        out.push_back({Kind::Title,Start,20,32,620,460});
        return;
    }
    if (p.map()) { map_layout(p,out); return; }
    Obj vt=at<Obj>(p.object);
    if (vt==shop_vt) shop_layout(p,out);
    else {
        if (vt!=dialog_vt || p.mode!=1) rows(p,out);
        if (vt==results_vt || (vt==dialog_vt && p.mode==1)) {
            out.push_back({Kind::Continue,A,46,76,594,412});
        }
    }
    if (!p.front && p.id<4 && at<bool>(p.system,94) && !at<bool>(p.system,98) && !at<bool>(p.system,100)) {
        Obj header=obj(p.system,80);
        int first=at<bool>(header,181)?-2:-1; // 0x20BEB0 assigns the four FE labels in this order
        int tab=at<int>(p.system,88);
        for (int i=0;i<4;i++) {
            Obj label=obj(header,96+4*i);
            if (!label) continue;
            Hit h=text_box(label,Kind::Tab,(tab+first+i+4)%4,6);
            float center=(h.l+h.r)*.5f;
            if (center<18 || center>622 || h.b<18 || h.t>74) continue;
            h.l=std::min(h.l,center-70); h.r=std::max(h.r,center+70);
            h.t-=5; h.b+=5;
            out.push_back(h);
        }
    }
    legend(out);
}
int selection(const Page &p)
{
    if (p.map()) return at<int>(p.object,20200);
    if (!p.object || p.id<0) return -1;
    if (at<Obj>(p.object)==shop_vt) return p.mode ? !at<bool>(p.object,27330) : at<int>(p.object,27304);
    Obj item=selected(p);
    return item ? at<int>(item,32) : -1;
}
void button(const Page &p,Button code)
{
    if (!p.system || current()!=p) return;
    if (p.skip()) {
        if (code==A) skip_until=g_frame_count.load()+4;
        return;
    }
    if (p.map()) {
        if (code==B || code==Start) {
            reinterpret_cast<char(__thiscall *)(Obj)>(0x1FD950)(p.object);
        } else if (map_taps.size()<32) {
            unsigned mask=0;
            if (code>=Up && code<=Right) mask=1u<<(code-Up);
            else if (code>=A && code<=Y) mask=1u<<(16+code-A);
            else if (code==LT || code==RT) mask=1u<<(22+code-LT);
            if (mask) map_taps.push_back(mask);
        }
        return;
    }
    method<void>(p.system,64,int(code),0);
    // sub_1FFA00 releases navigation on the next pad poll. The mouse sends a tap
    // and must also clear repeat/scroll on pages which implement OnButtonRelease.
    if (p.id>=0 && current()==p) method<void>(p.object,112,0,int(code));
}
bool select(const Page &p,const Hit &hit)
{
    if (hit.kind!=Kind::Row && hit.kind!=Kind::ShopItem && hit.kind!=Kind::ShopAnswer) return true;
    if (current()!=p) return false;
    int n=selection(p);
    if (n==hit.index) return true;
    if (p.naming()) {
        if (hit.index<0 || hit.index>=41) return false;
        Obj item=obj(p.object,104+4*hit.index);
        if (!item || at<bool>(item,41)) return false;
        method<void>(p.object,116,item,1);
        // All four pad directions finish here: recolor the 38 key quads and play FX_Letter_Over.
        reinterpret_cast<void(__thiscall *)(Obj,int)>(0x1E17A0)(p.object,1);
        return selection(p)==hit.index;
    }
    bool horizontal=hit.kind==Kind::ShopItem || at<Obj>(p.object)==dialog_vt;
    for (int step=0;step<48 && n>=0 && current()==p;step++) {
        bool forward=hit.index>n;
        button(p,forward ? (horizontal?Right:Down) : (horizontal?Left:Up));
        if (current()!=p) return false;
        int now=selection(p);
        if (now==hit.index) return true;
        if (now==n || (forward && now<n) || (!forward && now>n)) break;
        n=now;
    }
    return false;
}
void confirm(const Page &p,const Hit &hit)
{
    if (p.map() && hit.kind==Kind::MapLegend) { toggle_map_legend(); return; }
    if (!select(p,hit)) return;
    if (hit.kind==Kind::Tab) {
        int distance=(hit.index-(p.map()?selection(p):at<int>(p.system,88))+4)%4;
        for (int i=0;i<(distance==3?1:distance);i++) {
            Page now=current();
            if (now.system!=p.system || (!now.map() && (now.id<0 || now.id>=4))) break;
            button(now,distance==3?LT:RT);
        }
    } else if (hit.kind==Kind::Hint || hit.kind==Kind::Title) button(p,static_cast<Button>(hit.index));
    else button(p,A);
}
void wheel(const Page &p,const Hit *hit,int delta)
{
    if (p.map()) {
        for(int i=0;i<std::abs(delta);i++) button(p,delta>0?A:Y);
        return;
    }
    bool along=false;
    if (p.id>=0) {
        Obj vt=at<Obj>(p.object);
        if (vt==options_vt && hit && hit->kind==Kind::Row
            && (hit->index==3 || hit->index==4) && !select(p,*hit)) return;
        int row=selection(p);
        along=(vt==shop_vt && !p.mode) || (vt==dialog_vt && p.mode==0) || (vt==options_vt && (row==3 || row==4));
    }
    // A stationary pointer must not reset a list to its hovered row on every notch.
    for (int i=0;i<std::abs(delta) && current()==p;i++)
        button(p,along ? (delta>0?Right:Left) : (delta>0?Up:Down));
}
void map_bar_ready(bool ready) { bar_ready=ready; }
bool custom_map_visible() { return bar_ready; }
bool map_legend_open() { return legend_open; }
void toggle_map_legend() { legend_open=!legend_open; }
void cancel_map_input()
{
    map_taps.clear();
    tap_mask=pan_mask=release_tap=next_tap=release_pan=0;
    map_output.store(0,std::memory_order_relaxed);
}
void map_frame(const Page &p,unsigned frame)
{
    if (!p.map()) {
        bar_ready=legend_open=false;
        cancel_map_input();
    } else {
        if (frame>=release_tap) tap_mask=0;
        if (frame>=release_pan) pan_mask=0;
        // Leave a release between impulses so the Xbox map sees every button edge.
        if (!map_taps.empty() && frame>=next_tap) {
            tap_mask=map_taps.front(); map_taps.pop_front();
            release_tap=frame+3; next_tap=frame+7;
        }
    }
    map_output.store(tap_mask|pan_mask,std::memory_order_relaxed);
}
void map_pan(float dx,float dy,unsigned frame)
{
    pan_mask=0;
    if (std::fabs(dx)>.25f) pan_mask|=dx>0?4:8;
    if (std::fabs(dy)>.25f) pan_mask|=dy>0?1:2;
    release_pan=frame+3;
}
void character(const Page &p,char key)
{
    if (current()!=p || !p.naming()) return;
    if (key=='\b') { button(p,X); return; }
    if (key=='\r') { button(p,Y); return; }
    int index=key==' ' ? 36 : key=='0' ? 35 : key>='1' && key<='9' ? key-'1'+26 : key-'A';
    if (index<0 || index>36) return;
    Obj item=obj(p.object,104+index*4);
    if (item && !at<bool>(item,41)) method<void>(p.object,40,index); // original letter, 10-char limit, sound and refresh
}
bool name(const Page &p,Name &out)
{
    // 0x20E290 and 0x1ED110: length at +576, text at +580 (10 letters and a 0), byte 597 = the default is untouched.
    __try {
        if (current()!=p || !p.naming()) return false;
        int n=std::clamp(at<int>(p.object,576),0,15);
        memcpy(out.bytes,(const char *)(p.object+580),n);
        out.bytes[n]=0;
        out.length=n;
        out.untouched=at<bool>(p.object,597);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static Front read_front()
{
    Front f;
    Obj fe=at<Obj>(0x4F6AE4);
    if (!fe || at<Obj>(fe)!=front_vt) return f;
    f.state=at<int>(fe,76);
    f.id=at<int>(fe,24);
    Obj pages=obj(fe,16);
    if (pages && f.id>=0 && f.id<4 && obj(pages,4*f.id)) f.vt=at<Obj>(obj(pages,4*f.id));
    return f;
}
Front front()
{
    __try { return read_front(); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return {}; }
}
void trace(const Page &p,unsigned frame)
{
    int tab=p.map()?selection(p):!p.front && p.object && p.id>=0 ? at<int>(p.system,88) : -1;
    logf("[ui-mouse] frame=%u %s page=%d vt=%08x mode=%d tab=%d selected=%d",frame,
         p.front?"front":"game",p.id,p.object && p.id>=0?(unsigned)at<Obj>(p.object):0,p.mode,tab,selection(p));
    if (p.naming()) logf("[ui-mouse] name length=%d text=\"%.10s\"",at<int>(p.object,576),(const char *)(p.object+580));
    if (p.map()) logf("[ui-mouse] map category=%d height=%dm center=%.2f,%.2f",selection(p),at<int>(p.object,20188)*500,
                      at<float>(p.object,20120),at<float>(p.object,20128));
    if (p.object && p.id>=0 && at<Obj>(p.object)==options_vt)
        logf("[ui-mouse] game volume=%d music volume=%d",at<int>(p.object,460),at<int>(p.object,464));
    if (p.object && !p.front && p.id==9)
        logf("[ui-mouse] store category=%d item=%d count=%d purchase=%d yes=%d",at<int>(p.object,27324),
             at<int>(p.object,27308),at<int>(p.object,27316),p.mode,at<bool>(p.object,27330));
}
// Rare result screens take their normal input from a mission script. These four
// named, background-only test events use the same presenters with sample results.
// The subsequent hover, button and close steps always go through the live menu.
bool fixture(const char *name)
{
    Obj game=at<Obj>(0x500E90), ui=at<Obj>(0x4F6AE0), scene=at<Obj>(0x4F6AE8), world=at<Obj>(0x4F6EA8);
    if (!g_cfg.background || !game || !ui || !scene || !world || !obj(world,428)
        || !at<bool>(0x4B1B70) || at<Obj>(ui)!=pause_vt || at<int>(ui,24)>=0
        || at<bool>(ui,99) || at<bool>(game,487) || at<bool>(scene,30) || current().object) return false;
    Obj pages=obj(ui,16);
    if (!pages) return false;
    if (!strncmp(name,"tutorial_",9)) {
        const int id=atoi(name+9);
        if (id!=1111 && std::none_of(std::begin(sm2control::literals),std::end(sm2control::literals),[id](const auto &l){return l.id==id;})) return false;
        const char *raw=sm2text::raw(id); Obj hud=at<Obj>(0x4f6adc);
        if (!hud || !raw || !*raw) return false;
        struct GameString { const char *bytes; int length,capacity; } value{};
        using Make=void *(__thiscall *)(GameString *,const char *,int);
        using Show=int(__thiscall *)(Obj,GameString);
        reinterpret_cast<Make>(0x2b2a10)(&value,raw,-1);
        reinterpret_cast<Show>(0x1ee430)(hud,value); // the HUD consumes the by-value string
        return true;
    }
    if (!strcmp(name,"device_ps") || !strcmp(name,"device_xbox")) {
        sm2prompt::menu_pad(!strcmp(name,"device_ps")); return true;
    }
    if (!strcmp(name,"device_kbm")) { sm2prompt::keyboard(); return true; }
    if (!strcmp(name,"map_secondary") || !strcmp(name,"map_empty")) {
        auto keys=key_bindings(); keys.k[sm2keys::Back][0]=0;
        keys.k[sm2keys::Back][1]=!strcmp(name,"map_secondary")?'M':0;
        return set_key_bindings(keys);
    }
    if (!strcmp(name,"failed")) {
        // The World VM wrapper checks the water/cutscene conditions and accepts no VM arguments.
        reinterpret_cast<char(__stdcall *)(void *,int)>(0x2F2FE0)(nullptr,0);
    } else if (!strcmp(name,"result")) {
        reinterpret_cast<void(__thiscall *)(Obj,int,int,int,const char *)>(0x1EBFB0)(
            obj(pages,40),42,250,1,"MISSION COMPLETE");
    } else if (!strcmp(name,"race")) {
        reinterpret_cast<void(__thiscall *)(Obj,float,float)>(0x1F16F0)(obj(pages,48),30.0f,22.0f);
    } else if (!strcmp(name,"prompt") || !strcmp(name,"choice")) {
        bool choice=!strcmp(name,"choice");
        reinterpret_cast<void(__thiscall *)(Obj,int,int,int,int,int,int)>(0x1FC5C0)(
            obj(pages,48),choice?46:139,choice?0:1,0,0,0,0);
    } else if (!strcmp(name,"theater")) {
        method<void>(ui,72,0,13,0,0,0);
    } else if (!strcmp(name,"game_control_diagram") || !strcmp(name,"game_stats") || !strcmp(name,"game_missions")) {
        int id = !strcmp(name,"game_control_diagram") ? 4 : !strcmp(name,"game_stats") ? 1 : 0;
        method<void>(ui,72,0,id,0,0,0);
    } else return false;
    return current().object!=0;
}
}
