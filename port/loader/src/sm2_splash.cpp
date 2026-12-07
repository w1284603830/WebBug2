// The translation group's credits card before the game (the group's wish, 2026-12-04, the same card as in their
// OTOGI 2 and Fatal Frame II ports). art/splash_hans.jpg, made by
// l10n/tools/make_credits_art.py (the group's logo, credits, the Chinese version and the release notice; nothing from the
// game), is shown once at the game's first Swap, in every game language: 3.5 s, 0.6 s in from black, 2.3 s, 0.6 s out
// to black, not skippable. It fills the window (its content is in the 4:3 centre, so a 4:3 window only loses empty
// sides). The game waits in that Swap meanwhile (before its first frame is counted, so the hang watch allows 3x its
// limit). Automated runs (--background) skip it unless --splash; with --screenshot it then saves splash_in/hold/out.
#include "common.h"
#include "art_texture.h"
#include "d3d/device.h"
#include "d3d/draw.h"
#include "d3d/host.h"
#include "../art/art_ids.h"

#include <windows.h>
#include <d3d9.h>
#include <wincodec.h>

#include <algorithm>

extern "C" IMAGE_DOS_HEADER __ImageBase; // this DLL (its resources)

// A picture of this DLL's resources (JPEG or PNG) as a texture, through WIC; null when it cannot be had.
IDirect3DTexture9 *load_art_texture(int id, int *w, int *h, bool mipmaps)
{
    HMODULE mod = (HMODULE)&__ImageBase;
    HRSRC r = FindResourceW(mod, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10)); // RT_RCDATA
    HGLOBAL g = r ? LoadResource(mod, r) : nullptr;
    const void *data = g ? LockResource(g) : nullptr;
    DWORD size = r ? SizeofResource(mod, r) : 0;
    if (!data || !size) {
        logf("[splash] picture %d: not in the DLL", id);
        return nullptr;
    }
    // This thread may not have COM yet; RPC_E_CHANGED_MODE (it has, in another mode) is fine for WIC too.
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory *f = nullptr;
    IWICStream *st = nullptr;
    IWICBitmapDecoder *dec = nullptr;
    IWICBitmapFrameDecode *fr = nullptr;
    IWICFormatConverter *cv = nullptr;
    IDirect3DTexture9 *tex = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory((BYTE *)data, size)) &&
        SUCCEEDED(f->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnLoad, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr)) &&
        SUCCEEDED(f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
        UINT pw = 0, ph = 0;
        cv->GetSize(&pw, &ph);
        if (pw && ph && mipmaps)
            host3d::dev()->CreateTexture(pw, ph, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
        if (pw && ph && (tex ||
            SUCCEEDED(host3d::dev()->CreateTexture(pw, ph, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)))) {
            D3DLOCKED_RECT lr;
            bool ok = false;
            if (SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0))) {
                ok = SUCCEEDED(cv->CopyPixels(nullptr, (UINT)lr.Pitch, (UINT)lr.Pitch * ph, (BYTE *)lr.pBits));
                tex->UnlockRect(0);
            }
            if (ok) {
                if (mipmaps && (tex->GetAutoGenFilterType() != D3DTEXF_NONE)) tex->GenerateMipSubLevels();
                *w = (int)pw;
                *h = (int)ph;
            } else {
                tex->Release();
                tex = nullptr;
            }
        }
    }
    if (cv) cv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (st) st->Release();
    if (f) f->Release();
    if (SUCCEEDED(co)) CoUninitialize();
    if (!tex) logf("[splash] picture %d: could not be decoded", id);
    return tex;
}

namespace {
struct V {
    float x, y, z, rhw;
    DWORD c;
    float u, v;
};
constexpr DWORD kFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

void show()
{
    int sw = 0, sh = 0;
    IDirect3DTexture9 *sp = load_art_texture(ART_SPLASH_HANS, &sw, &sh);
    if (!sp) return;
    logf("[splash] credits card (%dx%d), 3.5 s", sw, sh);
    constexpr double kTotal = 3.5, kFade = 0.6;
    const struct {
        double at;
        const char *tag;
    } shots[] = {{0.3, "splash_in"}, {1.75, "splash_hold"}, {3.2, "splash_out"}}; // --screenshot (tests)
    size_t next_shot = 0;
    LARGE_INTEGER f, t0;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (;;) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const double t = (double)(now.QuadPart - t0.QuadPart) / f.QuadPart;
        if (t >= kTotal || exit_requested()) break;
        float a = (float)std::clamp(std::min(t, kTotal - t) / kFade, 0.0, 1.0);
        a = a * a * (3 - 2 * a); // smoothstep
        xd3d::ov::recompose();
        int W, H;
        if (xd3d::ov::begin(&W, &H)) {
            IDirect3DDevice9 *d = host3d::dev();
            d->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
            const float s = std::max((float)W / sw, (float)H / sh), w = sw * s, h = sh * s; // fill
            const float x = (W - w) * 0.5f, y = (H - h) * 0.5f;
            const int k = (int)(255 * a + 0.5f);
            const DWORD c = D3DCOLOR_ARGB(255, k, k, k); // fades through black
            d->SetTexture(0, sp);
            d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2); // opaque (the diffuse alpha)
            d->SetFVF(kFVF);
            V q[4] = {{x - 0.5f, y - 0.5f, 0, 1, c, 0, 0}, {x + w - 0.5f, y - 0.5f, 0, 1, c, 1, 0},
                      {x - 0.5f, y + h - 0.5f, 0, 1, c, 0, 1}, {x + w - 0.5f, y + h - 0.5f, 0, 1, c, 1, 1}};
            d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
            d->SetTexture(0, nullptr);
            xd3d::ov::end();
        }
        if (next_shot < std::size(shots) && t >= shots[next_shot].at) xd3d::screenshot_now(shots[next_shot++].tag);
        if (!xd3d::ov::present()) break;
        LARGE_INTEGER t2;
        QueryPerformanceCounter(&t2);
        double ms = (t2.QuadPart - now.QuadPart) * 1000.0 / f.QuadPart;
        if (ms < 16.0) Sleep((DWORD)(16.0 - ms));
    }
    sp->Release(); // shown once: its 14 MB go back
    xd3d::ov::recompose(); // the game's own first frame again, for the present that follows
    logf("[splash] done");
}

} // namespace

// D3DDevice_Swap, before the frame is counted: the card at the first one.
void splash_first_swap()
{
    static bool done;
    if (done) return;
    done = true;
    if (!g_cfg.background || g_cfg.splash) show();
}
