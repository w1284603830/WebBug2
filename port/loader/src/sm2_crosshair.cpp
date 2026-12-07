#include "sm2_webaim.h"
#include "common.h"
#include "d3d/device.h"
#include "d3d/draw.h"
#include "d3d/host.h"

#include <algorithm>
#include <cmath>
#include <xmmintrin.h>

namespace sm2web {
namespace {
// Host geometry and pixel rounding only. Native target queries run before entering this scope.
struct PixelRounding {
    unsigned short cw;
    unsigned csr;
    PixelRounding() {
        unsigned short saved, nearest = 0x027F;
        __asm fnstcw saved
        __asm fldcw nearest
        cw = saved;
        csr = _mm_getcsr();
        _mm_setcsr(0x1F80);
    }
    ~PixelRounding() {
        unsigned short saved = cw;
        __asm fldcw saved
        _mm_setcsr(csr);
    }
};
IDirect3DTexture9 *atlas;
int height, tile, length;
int pixels(int value, int h) { return std::max(1, (value*h + 540)/1080); }

// Three square tiles: the centre dot and the horizontal/vertical marks. Eight samples
// per axis. Straight-alpha texels let one diffuse tint colour the fill and retain a black edge.
bool build(IDirect3DDevice9 *d, int h)
{
    release_texture();
    const float radius = pixels(4,h) * 0.5f, stroke = (float)pixels(1,h);
    const float half_width = pixels(2,h) * 0.5f;
    length = pixels(6,h);
    tile = 2 * (int)std::ceil(std::max(radius,length * 0.5f) + stroke + 2);
    if (FAILED(d->CreateTexture(3*tile,tile,1,D3DUSAGE_DYNAMIC,D3DFMT_A8R8G8B8,
                                D3DPOOL_DEFAULT,&atlas,nullptr))) return false;
    D3DLOCKED_RECT lock;
    if (FAILED(atlas->LockRect(0,&lock,nullptr,D3DLOCK_DISCARD))) { release_texture(); return false; }
    for (int y=0; y<tile; ++y) {
        auto row = reinterpret_cast<DWORD *>(static_cast<uint8_t *>(lock.pBits) + y*lock.Pitch);
        for (int shape=0; shape<3; ++shape) for (int x=0; x<tile; ++x) {
            int fill=0, edge=0;
            for (int sy=0; sy<8; ++sy) for (int sx=0; sx<8; ++sx) {
                float a=std::abs(x+(sx+0.5f)/8-tile*0.5f), b=std::abs(y+(sy+0.5f)/8-tile*0.5f);
                if (shape == 2) std::swap(a,b);
                bool inside, border;
                if (!shape) {
                    inside = a*a+b*b <= radius*radius;
                    border = a*a+b*b <= (radius+stroke)*(radius+stroke);
                } else {
                    inside = a<=length*0.5f && b<=half_width;
                    border = a<=length*0.5f+stroke && b<=half_width+stroke;
                }
                fill += inside;
                edge += border && !inside;
            }
            float white = fill*(shape ? 0.80f : 0.92f), alpha = white+edge*(shape ? 0.45f : 0.50f);
            int c = alpha ? (int)std::lround(255*white/alpha) : 0;
            row[shape*tile+x] = D3DCOLOR_ARGB((int)std::lround(255*alpha/64),c,c,c);
        }
    }
    atlas->UnlockRect(0);
    height=h;
    return true;
}
struct Vertex { float x,y,z,w; DWORD rgba; float u,v; };
void quad(Vertex *out, float cx, float cy, int shape, DWORD tint)
{
    float x=cx-tile*0.5f-0.5f, y=cy-tile*0.5f-0.5f, u=shape/3.0f, v=(shape+1)/3.0f;
    Vertex corners[4]={{x,y,0,1,tint,u,0},{x+tile,y,0,1,tint,v,0},
                       {x,y+tile,0,1,tint,u,1},{x+tile,y+tile,0,1,tint,v,1}};
    int i=0;
    for (int n : {0,1,2,2,1,3}) out[i++]=corners[n];
}
float slide(float from, bool up, float step)
{
    return up ? std::min(1.0f,from+step) : std::max(0.0f,from-step);
}
}

void release_texture()
{
    if (atlas) atlas->Release();
    atlas=nullptr;
    height=0;
}
void draw(bool interpolated)
{
    static float alpha, lock_mix, kick;
    if (!g_cfg.mouse_look && alpha==0) return;
    static Reticle state{};
    if (!interpolated) state=reticle();
    PixelRounding rounding;
    static LARGE_INTEGER hz=[] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    static LARGE_INTEGER last{};
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float ms=last.QuadPart ? float(1000.0*(now.QuadPart-last.QuadPart)/hz.QuadPart) : 0;
    last=now;
    static bool was_visible;
    static uint32_t last_shot;
    if (state.visible!=was_visible) ms=0;
    was_visible=state.visible;
    alpha=slide(alpha,state.visible,ms/(state.visible ? 150 : 100));
    lock_mix=slide(lock_mix,state.target,ms/90);
    kick=state.visible && state.shots!=last_shot ? 1.0f : std::max(0.0f,kick-ms/120);
    last_shot=state.shots;
    if (!alpha && !state.visible) { lock_mix=kick=0; return; }

    RECT frame,pic;
    host3d::frame_layout(&frame,&pic);
    int h=frame.bottom-frame.top;
    IDirect3DDevice9 *dev=host3d::dev();
    if (!dev || h<=0 || ((!atlas || h!=height) && !build(dev,h))) return;
    float base=pixels(7,h)+(pixels(5,h)-pixels(7,h))*lock_mix;
    float gap=base+(pixels(10,h)-base)*kick;
    const float cx=(pic.left+pic.right)*0.5f;
    const float cy=pic.top+(pic.bottom-pic.top)*(g_cfg.camera_options.crosshair_y/100.f), arm=gap+length*0.5f;
    int a=(int)std::lround(255*alpha);
    auto channel=[&](int red) { return (int)std::lround(255+(red-255)*lock_mix); };
    DWORD tint=D3DCOLOR_ARGB(a,channel(0xE5),channel(0x39),channel(0x2F));
    Vertex v[30];
    quad(v,cx,cy,0,D3DCOLOR_ARGB(a,255,255,255));
    quad(v+6,cx-arm,cy,1,tint); quad(v+12,cx+arm,cy,1,tint);
    quad(v+18,cx,cy-arm,2,tint); quad(v+24,cx,cy+arm,2,tint);
    int w,view_h;
    if (!xd3d::ov::begin(&w,&view_h)) return;
    dev->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1);
    dev->SetTexture(0,atlas);
    dev->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);
    dev->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_MODULATE);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST,10,v,sizeof(Vertex));
    xd3d::ov::end();
    if (!interpolated && g_cfg.web_shots && !g_cfg.screenshot_dir.empty() && alpha==1) {
        static bool saved[3]{};
        int id = kick==1 ? 2 : kick==0 && lock_mix==1 ? 1 : kick==0 && lock_mix==0 ? 0 : -1;
        if (id>=0 && !saved[id]) {
            static const wchar_t *names[]={L"normal",L"target",L"fire"};
            IDirect3DSurface9 *bb=nullptr;
            if (SUCCEEDED(dev->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&bb))) {
                std::wstring path=g_cfg.screenshot_dir+L"\\web_"+names[id]+L".png";
                saved[id]=xd3d::save_surface_png(bb,path.c_str(),false,&frame);
                bb->Release();
                logf("[web-capture] frame=%u state=%d saved=%d",g_frame_count.load()+1,id,saved[id]);
            }
        }
    }
    if (!interpolated && g_cfg.mouse_trace)
        logf("[reticle] frame=%u visible=%d target=%d alpha=%.3f lock=%.3f recoil=%.3f gap=%.2f center=%.1f,%.1f size=%dx%d",
             g_frame_count.load()+1,state.visible,state.target,alpha,lock_mix,kick,gap,cx,cy,w,view_h);
}
}
