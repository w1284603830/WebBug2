// Spider-Man 2 World. The FE has already resolved each tag and its two layout switches.
// Inspect the button-font character, and leave ordinary punctuation and CJK entirely to NGL.
#include "sm2_prompts.h"
#include "common.h"
#include "settings.h"
#include "sm2_control_text.h"
#include "art_texture.h"
#include "sm2_uimouse_native.h"
#include "d3d/device.h"
#include "d3d/host.h"
#include "../art/art_ids.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>
#include <xmmintrin.h>

namespace sm2prompt {
namespace {
struct HostFpu {
    unsigned short cw;
    unsigned csr;
    HostFpu() {
        unsigned short saved, nearest=0x027f;
        __asm fnstcw saved
        __asm fldcw nearest
        cw=saved; csr=_mm_getcsr(); _mm_setcsr(0x1f80);
    }
    ~HostFpu() {
        unsigned short saved=cw;
        __asm fldcw saved
        _mm_setcsr(csr);
    }
};

struct Glyph { int x, y, w, h, gx, gy, advance; };
struct Font { void *texture; const Glyph *glyphs; int version, cellh, ascent, first, count; };
struct Text { void *vt, *reserved; const char *s; Font *font; float x,y,z,sx,sy; DWORD color; };
struct Split { short byte, offset; };
struct Line {
    int font; float x,y,width; const char *text; int length,capacity; const Split *splits; int count;
};
static_assert(sizeof(Line)==36 && offsetof(Text,color)==36);
struct Sprite { const char *id; int x,y,width; };
constexpr Sprite sprites[]={
#include "prompt_index.inc"
};
const Sprite *find_sprite(const std::string &id)
{
    const auto it=std::lower_bound(std::begin(sprites),std::end(sprites),id,
        [](const Sprite &a,const std::string &b){ return a.id < b; });
    return it!=std::end(sprites) && id==it->id ? it : nullptr;
}
struct Group {
    std::array<const Sprite *,4> parts{};
    unsigned count=0;
    int pixels=0;
    void add(const Sprite *s) {
        if (!s || count==parts.size()) return;
        if (std::find(parts.begin(),parts.begin()+count,s)!=parts.begin()+count) return;
        pixels+=s->width+(count ? 8 : 0);
        parts[count++]=s;
    }
};
constexpr int first='!', last='1';
constexpr const char *ps_ids[]={"cross","circle","square","triangle","l1","r1","l2","r2","create","options","l3","r3",
                                "dpad_up","dpad_down","dpad_left","dpad_right"};
constexpr const char *xbox_ids[]={"a","b","x","y","lb","rb","lt","rt","view","menu","ls","rs",
                                  "dpad_up","dpad_down","dpad_left","dpad_right"};
constexpr auto &keys=sm2control::inputs;
constexpr auto &action=sm2control::glyph_actions;
static_assert(std::size(action)==last-first+1);

const Sprite *key_sprite(sm2keys::Input input)
{
    const auto keys = key_bindings();
    const auto &slots = keys.k[input];
    uint16_t vk=slots[0] ? slots[0] : slots[1];
    if (!vk) return find_sprite(g_cfg.game_language.rfind("zh",0)==0 ? "kbm/key_UnboundZh" : "kbm/key_UnboundEn");
    return find_sprite((sm2keys::is_mouse(vk) ? "kbm/mouse_" : "kbm/key_")+sm2keys::ini_name(vk));
}

Group resolve(int ch, Mode mode, bool menu)
{
    Group group;
    int a=sm2control::glyph_action(static_cast<char>(ch),!menu);
    const bool kbm=mode==Mode::Keyboard;
    const char *family=mode==Mode::PlayStation ? "ps/" : "xbox/";
    auto physical=[&](int input) {
        unsigned p=pad_map().src[input];
        return find_sprite(std::string(family)+(mode==Mode::PlayStation ? ps_ids[p] : xbox_ids[p]));
    };
    // The arrow art is a direction. Menu navigation accepts the left stick and the D-pad.
    constexpr sm2keys::Input moves[]={sm2keys::MoveUp,sm2keys::MoveDown,sm2keys::MoveLeft,sm2keys::MoveRight};
    if (!kbm && !menu && (a>=sm2pad::PadUp || a<0)) {
        constexpr const char *stick_dirs[]={"lstick_up","lstick_down","lstick_left","lstick_right"};
        const char *id=a>=0 ? stick_dirs[a-sm2pad::PadUp] : ch=='.' ? "lstick_leftright" : ch=='/' ? "lstick_updown" : "lstick";
        group.add(find_sprite(std::string(family)+id));
        return group;
    }
    if (a>=0) {
        if (kbm && a>=sm2pad::PadUp) {
            group.add(key_sprite(moves[a-sm2pad::PadUp]));
            if (menu) group.add(key_sprite(keys[a]));
        } else group.add(kbm ? key_sprite(keys[a]) : physical(a));
    } else {
        int dirs[4], n=0;
        if (ch!='.') dirs[n++]=sm2pad::PadUp;
        if (ch!='/') dirs[n++]=sm2pad::PadLeft;
        if (ch!='.') dirs[n++]=sm2pad::PadDown;
        if (ch!='/') dirs[n++]=sm2pad::PadRight;
        bool standard=true;
        for (int i=0;i<n;i++) {
            const int dir=dirs[i];
            standard &= pad_map().src[dir]==sm2pad::info(dir).def;
            const Sprite *s=kbm ? key_sprite(moves[dir-sm2pad::PadUp]) : physical(dir);
            if (!s) return {}; // a partial compass would give incorrect directions
            group.add(s);
        }
        if (!kbm && standard) {
            group={};
            group.add(find_sprite(std::string(family)+(ch=='.'?"dpad_leftright":ch=='/'?"dpad_updown":"dpad")));
        }
    }
    return group;
}
Mode cached=Mode::Original;
bool installed=false, native_page=false;
std::atomic<DWORD> render_thread;
std::array<std::array<Group,last-first+1>,2> groups;
IDirect3DTexture9 *atlas;
int atlas_w, atlas_h;
ULONGLONG retry_after;
struct Placement { const Sprite *s; float x,y,w,h; unsigned alpha; };
std::vector<Placement> placements;

Font *button_font() { return *reinterpret_cast<Font **>(0x4f6ad4); }
const Group *lookup(int c)
{
    if (GetCurrentThreadId()!=render_thread.load(std::memory_order_relaxed) ||
        cached==Mode::Original || !atlas || c<first || c>last) return nullptr;
    const Group &g=groups[native_page][c-first];
    return g.count ? &g : nullptr;
}
const Glyph *glyph(Font *font,int c)
{
    if (!font || !font->glyphs || c<font->first || c-font->first>=font->count) return nullptr;
    return &font->glyphs[c-font->first];
}
float advance(const Group &g,float h)
{
    // 112 ink rows within the artist's 128px canvas. Reserve the full image, plus a gutter.
    return std::ceil(g.pixels*h/112.f)+2;
}
using DrawFn=void *(__thiscall *)(Text *);
const auto native_draw=reinterpret_cast<DrawFn>(0x350880);
using MeasureFn=void(__cdecl *)(Font *,const char *,int *,int *,float,float,int);
const auto measure=reinterpret_cast<MeasureFn>(0x350ca0);

void place(const Group &g,float x,float y,float ink_h,float sx,float sy,unsigned alpha)
{
    float unit=ink_h/112.f;
    x+=.5f*(advance(g,ink_h)-unit*g.pixels)*sx;
    y-=8*unit*sy;
    for (unsigned i=0;i<g.count;++i) {
        const auto *s=g.parts[i];
        placements.push_back({s,x,y,s->width*unit*sx,128*unit*sy,alpha});
        x+=(s->width+8)*unit*sx;
    }
}
void ngl_origin(float &x,float &y)
{
    auto *state=*reinterpret_cast<uint8_t **>(0x50c2b8);
    auto *scene=*reinterpret_cast<uint8_t **>(0x50bdf0);
    if (state[0x34] && ((*reinterpret_cast<uint8_t **>(scene+0x128))[0x1c]&8)) {
        x*=*reinterpret_cast<float *>(state+0x38);
        y*=*reinterpret_cast<float *>(state+0x3c);
    }
}
bool draw_buttons(Text *t)
{
    // All World tag runs contain printable button bytes. Preserve an unfamiliar
    // control sequence as a whole so colour, scale and line breaks stay native.
    bool any=false;
    for (auto p=t->s; *p; ++p) {
        if (*p<' ' || *p>last || !glyph(t->font,*p)) return false;
        any |= lookup(*p)!=nullptr;
    }
    if (!any) return false;
    float origin_x=t->x, origin_y=t->y;
    ngl_origin(origin_x,origin_y);
    float pen=0;
    for (auto p=t->s; *p; ++p) {
        const Glyph &m=*glyph(t->font,*p);
        if (const auto *g=lookup(*p)) {
            HostFpu host;
            place(*g,origin_x+pen,origin_y+m.gy*t->sy,(float)m.h,t->sx,t->sy,t->color>>24);
            pen+=advance(*g,(float)m.h)*t->sx;
        } else {
            char one[]={*p,0}; Text copy=*t;
            copy.s=one; copy.x+=pen;
            if (*p!=' ') native_draw(&copy);
            pen+=m.advance*t->sx;
        }
    }
    return true;
}

struct LiteralRun {
    std::string sentence, word;
    int action;
};
std::vector<LiteralRun> literal_runs;
void cache_literal_runs()
{
    static const char *table;
    const char *current=sm2text::raw(13);
    if (table==current) return;
    table=current;
    literal_runs.clear();
    if (!current) return;
    for (const auto &l:sm2control::literals) {
        const char *raw=sm2text::raw(l.id);
        if (!raw) continue;
        std::string bytes(raw);
        for (const wchar_t *phrase:{l.en,l.zh}) {
            const auto decoded=sm2text::decode(raw,bytes.size());
            const size_t pos=decoded.find(phrase);
            if (pos==decoded.npos) continue;
            size_t at=0, index=0, start=0;
            while (at<bytes.size() && index<pos+std::wcslen(phrase)) {
                if (index==pos) start=at;
                const auto c=static_cast<unsigned char>(bytes[at++]);
                if (c<0x20 && c!='\n' && c!='\t') continue;
                if (c>=0xe0 && at<bytes.size() && static_cast<unsigned char>(bytes[at])>=0x80) ++at;
                ++index;
            }
            literal_runs.push_back({bytes,bytes.substr(start,at-start),l.action});
            break;
        }
    }
}
bool literal_prompt(Text *t)
{
    const std::string_view line(t->s);
    for (const auto &r:literal_runs) {
        if (line.size()>r.sentence.size() || line.size()<r.word.size()) continue;
        const size_t at=line.find(r.word);
        if (at==line.npos || (line!=r.sentence && (line.size()==r.word.size() || r.sentence.find(line)==line.npos))) continue;
        Group g;
        if (r.action>=sm2control::MoveStick) {
            if (r.action==sm2control::LookStick) {
                if (cached!=Mode::Keyboard) g.add(find_sprite(cached==Mode::PlayStation?"ps/rstick":"xbox/rstick"));
                else if (g_cfg.mouse_look) g.add(find_sprite("kbm/mouse_move"));
                else for (auto a:{sm2keys::LookUp,sm2keys::LookLeft,sm2keys::LookDown,sm2keys::LookRight}) g.add(key_sprite(a));
            } else {
                static const char motion[]={'0',0,')',',','+','*','.'};
                g=resolve(motion[r.action-sm2control::MoveStick],cached,false);
            }
        } else if (cached==Mode::Keyboard) g.add(key_sprite(keys[r.action]));
        else {
            const int p=pad_map().src[r.action];
            g.add(find_sprite(std::string(cached==Mode::PlayStation?"ps/":"xbox/")+(cached==Mode::PlayStation?ps_ids[p]:xbox_ids[p])));
        }
        const auto *capital=glyph(t->font,'A');
        if (!g.count || !capital) return false;
        const Group *group=&g;
        std::string prefix(line.substr(0,at)), suffix(line.substr(at+r.word.size()));
    auto width=[&](const char *s) { int w=0,h=0; measure(t->font,s,&w,&h,t->sx,t->sy,1); return w; };
    int word=width(r.word.c_str()), left=width(prefix.c_str());
    // The localized title uses the CJK patch's approximately one-em ink square.
    // Its English capitals use the smaller ascent and top bearing of I_SERPENTINE.
    const bool cjk=std::any_of(t->s,t->s+std::strlen(t->s),[](unsigned char c){return c>=0xe0;});
    float ink=cjk ? (float)t->font->cellh : (float)capital->h;
    float bearing=cjk ? 0.f : (float)capital->gy;
    float icon=advance(*group,ink)*t->sx;
    Text part=*t;
    part.x+=(word-icon)*.5f; // retain the native centre, pulse, baseline and both language builds' credit line
    part.s=prefix.c_str();
    if (*part.s) native_draw(&part);
    part.x+=left;
    float x=part.x, y=part.y; ngl_origin(x,y);
    { HostFpu host; place(*group,x,y+bearing*t->sy,ink,t->sx,t->sy,t->color>>24); }
    part.x+=icon; part.s=suffix.c_str();
    if (*part.s && !literal_prompt(&part)) native_draw(&part);
    return true;
    }
    return false;
}
void *__fastcall draw_node(Text *t,void *)
{
    if (GetCurrentThreadId()==render_thread.load(std::memory_order_relaxed) &&
        cached!=Mode::Original && atlas && t->font && t->s && *t->s) {
        if (t->font==button_font() ? draw_buttons(t) : literal_prompt(t)) return nullptr;
    }
    return native_draw(t);
}

using NativeLine=int(__thiscall *)(const Line *,float,DWORD,DWORD,float,float,float,float);
const auto native_line=reinterpret_cast<NativeLine>(0x1e9310);
int __fastcall draw_line(const Line *line,const uint8_t *owner,float z,DWORD color,DWORD tint,
                         float sx,float sy,float button_scale,float lift)
{
    // Offsets in long-lived FE objects were cached at construction for the *stock*
    // font. Change a transient copy so an already visible hint tracks device changes.
    if (GetCurrentThreadId()!=render_thread.load(std::memory_order_relaxed) ||
        cached==Mode::Original || !atlas || !line->text)
        return native_line(line,z,color,tint,sx,sy,button_scale,lift);
    if (line->count<=0 || !line->splits) {
        if (line->font==4 && line->length==1) {
            auto *g=lookup(*line->text);
            auto *m=glyph(button_font(),*line->text);
            if (g && m) sx*=std::min(1.f,m->advance/advance(*g,(float)m->h));
        }
        return native_line(line,z,color,tint,sx,sy,button_scale,lift);
    }
    Line display=*line;
    std::vector<Split> splits;
    {
        HostFpu host;
        splits.assign(line->splits,line->splits+line->count);
        float original_scale=button_scale, stock_icons=0, new_icons=0;
        float stock_width=line->width;
        int align=(*reinterpret_cast<const int *>(owner+160)) & 0xf0;
        for (int i=0;i<line->count;i+=2) {
            const auto &s=splits[i];
            if (s.byte<0 || s.byte>=line->length) continue;
            unsigned c=(unsigned char)line->text[s.byte];
            const auto *m=glyph(button_font(),c);
            if (!m) continue;
            const auto *g=lookup(c);
            stock_icons+=m->advance*button_scale;
            new_icons+=(g ? advance(*g,(float)m->h) : m->advance)*button_scale;
            stock_width=std::max(stock_width,s.offset+m->advance*button_scale);
        }
        // A HUD interaction can have a dedicated icon box and a separate text object.
        // A cached line built before a device switch may also be wider than its wrap box.
        // Use the available slot in those cases, keeping the centre of the ink fixed.
        float anchor=line->x+(align==32 ? line->width*.5f : align==64 ? line->width : 0);
        float room=align==32 ? 2*std::min(anchor,640-anchor) : align==64 ? anchor : 640-anchor;
        int wrap=*reinterpret_cast<const int *>(owner+212);
        if (wrap>0) room=std::min(room,(float)wrap);
        if (line->length==1 && line->count==1) room=stock_width;
        room=std::max(stock_width,room);
        float available=room-stock_width+stock_icons;
        if (new_icons>available+2 && available>0) {
            button_scale*=available/new_icons;
            const auto *m=glyph(button_font(),'!');
            if (m) lift-=(m->gy+m->h*.5f)*(original_scale-button_scale);
        }
        int delta=0;
        for (int i=0;i<line->count;i++) {
            auto &s=splits[i];
            s.offset=static_cast<short>(s.offset+delta);
            if (i%2 || s.byte<0 || s.byte>=line->length) continue;
            int c=static_cast<unsigned char>(line->text[s.byte]);
            auto *g=lookup(c); auto *m=glyph(button_font(),c);
            if (m) delta+=static_cast<int>((g ? advance(*g,(float)m->h) : m->advance)*button_scale)
                          -static_cast<int>(m->advance*original_scale);
        }
        if (align==32) display.x-=delta*.5f;
        if (align==64) display.x-=delta;
        display.width+=(float)delta;
        display.splits=splits.data();
    }
    return native_line(&display,z,color,tint,sx,sy,button_scale,lift);
}
__declspec(naked) void line_entry()
{
    __asm mov edx, esi  // FE owner at 0x1e9822. ECX = line, other seven args are already on the stack
    __asm jmp draw_line
}
// The word wrapper measures a freshly resolved tag with a by-value game string.
// The native call always destroys its argument, including when we supply a new width.
float __cdecl wrap_width(const char *s,int length,int capacity,float scale,int font)
{
    const Group *g=length==1 ? lookup((unsigned char)*s) : nullptr;
    const Glyph *m=g ? glyph(button_font(),*s) : nullptr;
    float custom=m ? (float)static_cast<int>(advance(*g,(float)m->h)*scale) : 0;
    using MeasureTag=float(__cdecl *)(const char *,int,int,float,int);
    float stock=reinterpret_cast<MeasureTag>(0x1e9580)(s,length,capacity,scale,font);
    return m ? custom : stock;
}
struct Vertex { float x,y,z,w; DWORD color; float u,v; };

bool expected_call(uintptr_t site,uintptr_t target)
{
    return *reinterpret_cast<BYTE *>(site)==0xe8 && site+5+*reinterpret_cast<int32_t *>(site+1)==target;
}
int __cdecl alias_tag(const char *src,const char **glyph)
{
    using Resolver=int(__cdecl *)(const char *,const char **);
    const auto original=reinterpret_cast<Resolver>(0x1db0f0);
    if (!std::strncmp(src,"~triange",8)) { original("~triangle",glyph); return 8; }
    return original(src,glyph);
}
void redirect(uintptr_t site,uintptr_t target)
{
    *reinterpret_cast<int32_t *>(site+1)=static_cast<int32_t>(target-site-5);
    FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void *>(site),5);
}
} // namespace

void install()
{
    if (!g_cfg.known_build || (g_cfg.background && g_cfg.prompt_icons==Mode::Original)) return;
    auto &slot=*reinterpret_cast<uintptr_t *>(0x480b2c);
    if (slot!=reinterpret_cast<uintptr_t>(native_draw) || !expected_call(0x1e9822,0x1e9310) ||
        !expected_call(0x1f5529,0x1e9580)) {
        logf("[prompts] World text signatures do not match; using the native font");
        return;
    }
    if (expected_call(0x1f5501,0x1db0f0) && expected_call(0x1f56cc,0x1db0f0)) {
        redirect(0x1f5501,reinterpret_cast<uintptr_t>(&alias_tag));
        redirect(0x1f56cc,reinterpret_cast<uintptr_t>(&alias_tag));
    }
    slot=reinterpret_cast<uintptr_t>(&draw_node);
    redirect(0x1e9822,reinterpret_cast<uintptr_t>(&line_entry));
    redirect(0x1f5529,reinterpret_cast<uintptr_t>(&wrap_width));
    installed=true;
    logf("[prompts] installed World text hooks, mode %s",names[(int)g_cfg.prompt_icons]);
}

float footer_width(char c,float scale,float stock)
{
    const Group *g=lookup(c);
    const Glyph *m=g ? glyph(button_font(),c) : nullptr;
    return m ? advance(*g,(float)m->h)*scale : stock;
}

void next_frame()
{
    if (!installed) return;
    render_thread.store(GetCurrentThreadId(),std::memory_order_relaxed);
    unsigned frame=g_frame_count.load()+1;
    if (!placements.empty() && !g_cfg.text_log.empty() && !g_cfg.screenshot_dir.empty() &&
        g_cfg.shot_every && frame%g_cfg.shot_every==0) {
        HostFpu host;
        for (const auto &p:placements) if (p.alpha)
            logf("[prompt-rect] f=%u %s xywh=%.2f,%.2f,%.2f,%.2f alpha=%u",frame,p.s->id,p.x,p.y,p.w,p.h,p.alpha);
    }
    placements.clear();
    Mode mode=g_cfg.prompt_icons==Mode::Auto ? last_device() : g_cfg.prompt_icons;
    if (mode!=Mode::Original && !atlas && host3d::dev() && GetTickCount64()>=retry_after) {
        HostFpu host;
        atlas=load_art_texture(ART_PROMPT_ATLAS,&atlas_w,&atlas_h,true);
        retry_after=GetTickCount64()+3000;
        if (atlas) logf("[prompts] loaded %zu icons, %dx%d; guest x87=%04x MXCSR=%04x",
                        std::size(sprites),atlas_w,atlas_h,host.cw,host.csr);
    }
    if (mode!=Mode::Original) cache_literal_runs();
    static sm2keys::Bindings old_keys;
    static sm2pad::Map old_pad;
    static unsigned old_layout = ~0u;
    const unsigned layout = sm2options::layout_flags();
    if (mode!=cached || layout!=old_layout || !(old_keys==key_bindings()) || std::memcmp(old_pad.src,pad_map().src,sizeof(old_pad.src))) {
        old_layout=layout;
        cached=mode; old_keys=key_bindings(); old_pad=pad_map();
        if (mode!=Mode::Original) {
            for (unsigned menu=0;menu<2;menu++)
                for (int c=first;c<=last;c++) groups[menu][c-first]=resolve(c,mode,menu!=0);
        }
        if (!g_cfg.text_log.empty()) logf("[prompts] frame=%u device=%s",g_frame_count.load()+1,names[(int)mode]);
    }
    native_page=cached!=Mode::Original && sm2ui::native::current().object!=0;
}

void draw()
{
    if (placements.empty() || !atlas) return;
    HostFpu host;
    int w,h;
    if (!xd3d::ov::begin(&w,&h)) return;
    RECT frame{},pic{};
    host3d::frame_layout(&frame,&pic);
    float pw=(float)(pic.right-pic.left), ph=(float)(pic.bottom-pic.top);
    float dx=pw*(g_cfg.widescreen?.75f:1.f)/640.f, dy=ph/480.f;
    float x0=pic.left+pw*.5f-320*dx-.5f, y0=pic.top-.5f;
    auto *d=host3d::dev();
    d->SetTexture(0,atlas);
    d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_MODULATE);
    d->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);
    d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1);
    for (auto &p:placements) {
        if (!p.alpha) continue;
        const auto &s=*p.s;
        float x=x0+p.x*dx,y=y0+p.y*dy,r=x+p.w*dx,b=y+p.h*dy;
        float u=(float)s.x/atlas_w,v=(float)s.y/atlas_h;
        float u1=(float)(s.x+s.width)/atlas_w,v1=(float)(s.y+128)/atlas_h;
        DWORD color=D3DCOLOR_ARGB(p.alpha,255,255,255);
        Vertex q[]={{x,y,0,1,color,u,v},{r,y,0,1,color,u1,v},{x,b,0,1,color,u,v1},{r,b,0,1,color,u1,v1}};
        d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,q,sizeof(Vertex));
    }
    xd3d::ov::end();
}
} // namespace sm2prompt
