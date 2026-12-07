// Spider-Man 2 (World, Xbox XDK 5849 non-LTCG): HLE hook table and SM2-specific D3D8 APIs
// (LoadVertexShaderProgram, SelectVertexShaderDirect, SetVertexShaderInputDirect, SetPixelShaderProgram,
// SetShaderConstantMode, RunPushBuffer, SetRenderTargetFast, SetSwapCallback, BlockUntilVerticalBlank).
#include "d3d/device.h"
#include "d3d/dispatch.h"
#include "d3d/host.h"
#include "d3d/nv2a_psh.h"
#include "d3d/nv2a_vsh.h"
#include "d3d/pushbuf.h"
#include "d3d/state.h"
#include "d3d/vshader.h"
#include "common.h"
#include "kernel/kexports.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace xd3d {

// ---- implementations in device.cpp / draw.cpp / resources.cpp ----
HRESULT __stdcall Direct3D_CreateDevice(uint32_t Adapter, uint32_t DeviceType, uint32_t hFocusWindow, uint32_t BehaviorFlags,
                                        PresentParameters *pp, uint8_t **ppDevice);
HRESULT __stdcall D3DDevice_GetDisplayMode(DisplayMode *pMode);
void __stdcall D3DDevice_GetDisplayFieldStatus(uint32_t *pFieldStatus);
HRESULT __stdcall D3DDevice_Clear(uint32_t Count, const D3DRECT *pRects, uint32_t Flags, uint32_t Color, float Z, uint32_t Stencil);
uint32_t __stdcall D3DDevice_Swap(uint32_t Flags);
HRESULT __stdcall D3DDevice_SetRenderTarget(Surface *pRenderTarget, Surface *pNewZStencil);
Surface *__stdcall D3DDevice_GetRenderTarget2();
Surface *__stdcall D3DDevice_GetDepthStencilSurface2();
void __stdcall D3DDevice_SetTransform(uint32_t State, const D3DMATRIX *pMatrix);
void __stdcall D3DDevice_SetViewport(const Viewport *pViewport);
void __stdcall D3DDevice_GetViewportOffsetAndScale(float *pOffset, float *pScale);
void __stdcall D3DDevice_SetScreenSpaceOffset(float x, float y);
void __stdcall D3DDevice_SetScissors(uint32_t Count, BOOL Exclusive, const D3DRECT *pRects);
void __stdcall D3DDevice_SetTexture(uint32_t Stage, Resource *pTexture);
void __stdcall D3DDevice_SetPalette(uint32_t Stage, Palette *pPalette);
void __stdcall D3DDevice_SetStreamSource(uint32_t StreamNumber, VertexBuffer *pStreamData, uint32_t Stride);
void __stdcall D3DDevice_SetRenderStateNotInline(uint32_t State, uint32_t Value);
void __stdcall D3DDevice_SetRenderState_Simple(uint32_t Method, uint32_t Value);
void __stdcall D3DDevice_SetTextureStageStateNotInline(uint32_t Stage, uint32_t Type, uint32_t Value);
void __stdcall D3DDevice_SetVertexShader(uint32_t Handle);
void __stdcall D3DDevice_SetVertexShaderConstant1Fast(int Register, const float *pConstantData);
void __stdcall D3DDevice_SetVertexShaderConstantNotInlineFast(int Register, const float *pConstantData, uint32_t DwordCount);
void __stdcall D3DDevice_SetPixelShader(uint32_t Handle);
void __stdcall D3DDevice_SetPixelShaderConstant(uint32_t Register, const float *pConstantData, uint32_t ConstantCount);
uint32_t *__stdcall D3D_MakeRequestedSpace(uint32_t MinimumSpace, uint32_t RequestedSpace);
uint32_t *__stdcall D3DDevice_BeginPush(uint32_t Count);
void __stdcall D3DDevice_EndPush(uint32_t *pPush);
void __stdcall D3DDevice_End();
uint32_t __stdcall D3D_SetFence(uint32_t Flags);
void __stdcall D3D_BlockOnTime(uint32_t Time, BOOL MakeSpace);
void __stdcall D3DDevice_DrawVerticesUP(uint32_t PrimitiveType, uint32_t VertexCount, const void *pVertexStreamZeroData,
                                        uint32_t VertexStreamZeroStride);
void __stdcall D3DDevice_DrawVertices(uint32_t PrimitiveType, uint32_t StartVertex, uint32_t VertexCount);
void __stdcall D3DDevice_DrawIndexedVertices(uint32_t PrimitiveType, uint32_t VertexCount, const uint16_t *pIndexData);
Resource *__stdcall D3DDevice_CreateTexture2(uint32_t Width, uint32_t Height, uint32_t Depth, uint32_t Levels, uint32_t Usage,
                                             uint32_t Format, uint32_t D3DResource);
Surface *__stdcall D3D_CreateSurface2(uint32_t Width, uint32_t Height, uint32_t Usage, uint32_t Format);
void *__stdcall D3DVertexBuffer_Lock2(Resource *pVB, uint32_t Flags);
void *__stdcall D3DPalette_Lock2(Resource *pThis, uint32_t Flags);
uint32_t __stdcall D3DResource_AddRef(Resource *pThis);
uint32_t __stdcall D3DResource_Release(Resource *pThis);
void __stdcall D3D_DestroyResource(Resource *pResource);
void __stdcall D3DResource_BlockUntilNotBusy(Resource *pThis);
Surface *__stdcall D3DTexture_GetSurfaceLevel2(PixelContainer *pThis, uint32_t Level);
Surface *__stdcall D3DCubeTexture_GetCubeMapSurface2(PixelContainer *pThis, uint32_t Face, uint32_t Level);
HRESULT __stdcall D3DTexture_LockRect(PixelContainer *pThis, uint32_t Level, D3DLOCKED_RECT *pLockedRect, const RECT *pRect,
                                      uint32_t Flags);
HRESULT __stdcall D3DSurface_LockRect(Surface *pThis, D3DLOCKED_RECT *pLockedRect, const RECT *pRect, uint32_t Flags);
void __stdcall X5849_Get2DSurfaceDesc(PixelContainer *pc, uint32_t Level, void *pDesc);
void __stdcall X5849_SurfaceGetDesc(Surface *pThis, void *pDesc);
Surface *hle_backbuffer(); // device.cpp
Surface *hle_frontbuffer();

namespace {

constexpr uint32_t TSS_TEXCOORDINDEX = 28, TSS_BORDERCOLOR = 29, TSS_COLORKEYCOLOR = 30;

// ---- direct vertex shader program RAM & VAF cache ----
// Xbox D3DVERTEXATTRIBUTEFORMAT: 16 entries x 16 bytes = 256 bytes (0x40 dwords).
struct VafEntry {
    uint32_t stream;
    uint32_t offset;
    uint32_t format; // NV2A format byte in bits 0..7; (format & 0xF0) == 0 means disabled (D3DVSDT_NONE = 0x02)
    uint32_t pad;
};
static_assert(sizeof(VafEntry) == 16, "");

struct StreamInput {
    VertexBuffer *vb;
    uint32_t stride;
    uint32_t offset;
};
static_assert(sizeof(StreamInput) == 12, "");

struct PushBuffer : Resource {
    uint32_t Size;
    uint32_t AllocationSize;
};

constexpr uint32_t kVsRamSlots = 136;
uint32_t g_vs_ram[kVsRamSlots][4] = {};
uint32_t g_vs_prog_addr = 0;
bool g_vs_direct_active = false;
VafEntry g_cur_vaf[16] = {};
bool g_has_vaf = false;

struct DirectVsKey {
    uint64_t prog_hash;
    uint64_t vaf_hash;
    uint32_t insts;
    bool operator==(const DirectVsKey &o) const
    {
        return prog_hash == o.prog_hash && vaf_hash == o.vaf_hash && insts == o.insts;
    }
};

struct DirectVsKeyHash {
    size_t operator()(const DirectVsKey &k) const
    {
        // 32-bit arithmetic: a 64-bit multiply is a helper call in 32-bit code
        return (size_t)((uint32_t)k.prog_hash ^ (uint32_t)(k.prog_hash >> 32) * 31u ^ (uint32_t)k.vaf_hash * 0x9E3779B9u ^
                        (uint32_t)(k.vaf_hash >> 32) ^ k.insts);
    }
};

std::unordered_map<DirectVsKey, VertexShader *, DirectVsKeyHash> g_direct_vs_cache;
uint32_t g_vs_ram_gen = 0; // counts writes to g_vs_ram (LoadVertexShaderProgram / LoadVertexShader)

uint32_t fmix32(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    return h ^ (h >> 16);
}

// 64-bit content hash in 32-bit arithmetic: two MurmurHash3-style lanes with different constants over 32-bit words.
// It replaced FNV-1a 64 over bytes, which needed a 64-bit multiply (the _allmul helper in 32-bit code) per byte:
// with programs of ~2 KB bound hundreds of times a frame, fnv1a64 + _allmul were 13.6% of the frame time
// (perf recording 2026-12-06, city route at 60 fps).
uint64_t hash64(const void *data, size_t bytes)
{
    const auto *p = (const uint8_t *)data;
    uint32_t a = 0x9E3779B9u ^ (uint32_t)bytes, b = 0x7F4A7C15u + (uint32_t)bytes;
    size_t i = 0;
    for (; i + 4 <= bytes; i += 4) {
        uint32_t w;
        memcpy(&w, p + i, 4);
        a ^= _rotl(w * 0xCC9E2D51u, 15) * 0x1B873593u;
        a = _rotl(a, 13) * 5 + 0xE6546B64u;
        b ^= _rotl(w * 0x85EBCA77u, 17) * 0xC2B2AE3Du;
        b = _rotl(b, 11) * 9 + 0x27D4EB2Fu;
    }
    if (i < bytes) {
        uint32_t w = 0;
        memcpy(&w, p + i, bytes - i);
        a ^= _rotl(w * 0xCC9E2D51u, 15) * 0x1B873593u;
        b ^= _rotl(w * 0x85EBCA77u, 17) * 0xC2B2AE3Du;
    }
    a = fmix32(a ^ b);
    b = fmix32(b + a);
    return (uint64_t)b << 32 | a;
}

uint32_t measure_program_insts(uint32_t addr)
{
    if (addr >= kVsRamSlots) return 0;
    uint32_t max_insts = kVsRamSlots - addr;
    for (uint32_t i = 0; i < max_insts; i++) {
        if (g_vs_ram[addr + i][3] & 1u) return i + 1; // NV2A final instruction bit
    }
    return max_insts;
}

VertexShader *get_or_create_direct_vs(uint32_t addr, const VafEntry *vaf)
{
    // The same program and attribute format are bound again and again (SetVertexShaderInputDirect before draws):
    // nothing to look up while neither the program RAM nor the format changed since the last bind.
    static VertexShader *s_last;
    static uint32_t s_last_addr, s_last_gen;
    static VafEntry s_last_vaf[16];
    if (s_last && addr == s_last_addr && g_vs_ram_gen == s_last_gen && !memcmp(vaf, s_last_vaf, sizeof s_last_vaf))
        return s_last;
    uint32_t insts = measure_program_insts(addr);
    if (!insts) return nullptr;
    uint64_t ph = hash64(g_vs_ram[addr], insts * 16);
    uint64_t vh = hash64(vaf, sizeof(VafEntry) * 16);
    DirectVsKey key{ph, vh, insts};
    auto it = g_direct_vs_cache.find(key);
    if (it != g_direct_vs_cache.end()) {
        if (!memcmp(it->second->program, g_vs_ram[addr], insts * 16)) {
            s_last = it->second;
            s_last_addr = addr;
            s_last_gen = g_vs_ram_gen;
            memcpy(s_last_vaf, vaf, sizeof s_last_vaf);
            return it->second;
        }
        static int told;
        if (told++ < 4) logf("[vsh] direct shader hash collision (addr %u, %u insts): a new shader replaces the entry", addr, insts);
    }

    auto *vs = (VertexShader *)xk::ExAllocatePoolWithTag(sizeof(VertexShader), 'hsVX');
    memset(vs, 0, sizeof *vs);
    vs->magic = VSH_MAGIC;
    vs->program_type = 0x2078;
    vs->program_insts = insts;
    vs->program = (uint32_t *)xk::ExAllocatePoolWithTag(insts * 16 + 16, 'grPV');
    memcpy(vs->program, g_vs_ram[addr], insts * 16);
    for (uint32_t reg = 0; reg < 16; reg++) {
        uint32_t fmt = vaf[reg].format & 0xFFu;
        if ((fmt & 0xF0u) == 0) continue; // D3DVSDT_NONE / disabled attribute
        VertexElement &el = vs->elements[vs->num_elements++];
        el.stream = (uint8_t)(vaf[reg].stream & 0xFu);
        el.reg = (uint8_t)reg;
        el.xtype = (uint8_t)fmt;
        el.offset = (uint16_t)vaf[reg].offset;
        uint32_t end = el.offset + vsdt_size(el.xtype);
        if (end > vs->stream_stride[el.stream]) vs->stream_stride[el.stream] = end;
    }
    g_direct_vs_cache[key] = vs;
    s_last = vs;
    s_last_addr = addr;
    s_last_gen = g_vs_ram_gen;
    memcpy(s_last_vaf, vaf, sizeof s_last_vaf);

    static std::atomic<int> logged{0};
    if (++logged <= 64) {
        std::string decl;
        for (uint32_t i = 0; i < vs->num_elements; i++) {
            char b[48];
            snprintf(b, sizeof b, "%sv%u=s%u+%u:%02x", i ? " " : "", vs->elements[i].reg, vs->elements[i].stream,
                     vs->elements[i].offset, vs->elements[i].xtype);
            decl += b;
        }
        logf("[vsh] direct shader %p (addr %u, %u insts, cache %zu): decl [%s]", vs, addr, insts,
             g_direct_vs_cache.size(), decl.c_str());
        if (logged <= 12) {
            std::string dis = vsh_disasm(vs->program, vs->program_insts);
            size_t pos = 0;
            while (pos < dis.size()) {
                size_t nl = dis.find('\n', pos);
                logf("[vsh]   %s", dis.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos).c_str());
                if (nl == std::string::npos) break;
                pos = nl + 1;
            }
        }
    }
    return vs;
}

void bind_direct_vs()
{
    if (!g_vs_direct_active || !g_has_vaf) return;
    if (VertexShader *vs = get_or_create_direct_vs(g_vs_prog_addr, g_cur_vaf)) {
        g_st.vertex_shader = (uint32_t)(uintptr_t)vs | 1u;
    }
}

struct DirectPsHandle {
    uint32_t ref;
    uint32_t owned;
    const PixelShaderDef *def;
};
DirectPsHandle g_direct_ps_handle = {1, 0, nullptr};

} // namespace

// ---- device / targets / sync ----


HRESULT __stdcall SM2_SetRenderTargetFast(Surface *pRenderTarget, Surface *pNewZStencil, uint32_t Flags)
{
    DTRACE("%p, %p, 0x%x", pRenderTarget, pNewZStencil, Flags);
    return D3DDevice_SetRenderTarget(pRenderTarget, pNewZStencil);
}

Surface *__stdcall SM2_GetBackBuffer2(int32_t BackBuffer)
{
    DTRACE("%d", BackBuffer);
    // -1: the frame on screen (a copy of the last presented frame), 0 and 1: the frame being drawn
    Surface *s = BackBuffer == -1 && hle_frontbuffer() ? hle_frontbuffer() : hle_backbuffer();
    if (s) D3DResource_AddRef(s);
    return s;
}

HRESULT __stdcall SM2_Reset(PresentParameters *pp)
{
    if (!pp) return D3DERR_INVALIDCALL;
    logf("[d3d] Reset: %ux%u fmt 0x%x, flags 0x%x, interval 0x%x", pp->BackBufferWidth, pp->BackBufferHeight,
         pp->BackBufferFormat, pp->Flags, pp->FullScreen_PresentationInterval);
    return reset_presentation(*pp);
}

void __stdcall SM2_SetGammaRamp(uint32_t dwFlags, const uint8_t *pRamp)
{
    DTRACE("0x%x, %p", dwFlags, pRamp);
    if (!pRamp) return;
    uint8_t *dev = (uint8_t *)(uintptr_t)addr_device_object();
    memcpy(dev + DEV_GAMMA_RAMP, pRamp, 768);
    *(uint32_t *)(dev + DEV_GAMMA_INDEX) = 0;
    *(uint32_t *)(dev + DEV_GAMMA_DIRTY) = 1;
}

void __stdcall SM2_SetSwapCallback(void *pCallback)
{
    logf("[d3d] SetSwapCallback(%p %s)", pCallback, sym_name((uint32_t)(uintptr_t)pCallback).c_str());
    if (g_dev) *(void **)(g_dev + DEV_SWAPCALLBACK) = pCallback;
}

void __stdcall SM2_BlockUntilVerticalBlank()
{
    DTRACE("");
    pb_flush();
    block_until_vblank();
}

void __stdcall SM2_SetFlickerFilter(uint32_t Filter) { DTRACE("%u", Filter); }
void __stdcall SM2_SetSoftDisplayFilter(BOOL Enable) { DTRACE("%d", Enable); }
void __stdcall SM2_SetTileNoWait(uint32_t Index, const void *pTile) { DTRACE("%u, %p", Index, pTile); }
void __stdcall SM2_SetPushBufferSize(uint32_t PushBufferSize, uint32_t KickOffSize)
{
    logf("[d3d] SetPushBufferSize(0x%x, 0x%x)", PushBufferSize, KickOffSize);
}

uint32_t __stdcall SM2_InsertFence()
{
    return D3D_SetFence(0);
}

void __stdcall SM2_BlockOnFence(uint32_t Fence)
{
    DTRACE("%u", Fence);
    pb_flush();
}

BOOL __stdcall SM2_IsBusy()
{
    DTRACE("");
    return FALSE;
}

void __stdcall SM2_KickOffAndWaitForIdle()
{
    DTRACE("");
    pb_flush();
}

uint32_t *__stdcall SM2_MakeSpace()
{
    return D3D_MakeRequestedSpace(0x100, 0x1000);
}

uint32_t *__stdcall SM2_BeginStateBig(uint32_t Count)
{
    return D3DDevice_BeginPush(Count);
}

void __stdcall SM2_RunPushBuffer(PushBuffer *pPushBuffer, void *pFixup)
{
    DTRACE("%p, %p", pPushBuffer, pFixup);
    if (!pPushBuffer) return;
    if (pFixup) KNOTE_ONCE("D3DDevice_RunPushBuffer called with non-null pFixup=%p (not implemented)", pFixup);
    const uint32_t *data = ((pPushBuffer->Common & 0x80000000u) || pPushBuffer->Data >= 0x04000000u)
                               ? (const uint32_t *)(uintptr_t)pPushBuffer->Data
                               : (const uint32_t *)phys_to_virt(pPushBuffer->Data);
    uint32_t dwords = pPushBuffer->Size >= 4 ? (pPushBuffer->Size - 4) / 4 : 0;
    pb_run(data, dwords);
}

void __stdcall SM2_SwitchTexture(uint32_t Method, uint32_t Data, uint32_t Format)
{
    DTRACE("method 0x%x, data 0x%x, format 0x%08x", Method, Data, Format);
    pb_flush();
    uint32_t stage = ((Method & 0x1FFC) - 0x1B00) / 0x40;
    if (stage >= 4) {
        KNOTE_ONCE("SwitchTexture: method 0x%x is not a texture offset", Method);
        return;
    }
    static std::unordered_map<uint64_t, PixelContainer *> headers;
    uint64_t key = ((uint64_t)Data << 32) | Format;
    PixelContainer *&h = headers[key];
    if (!h) {
        h = (PixelContainer *)xk::ExAllocatePoolWithTag(sizeof(PixelContainer), 'wsTX');
        h->Common = 1 | (RTYPE_TEXTURE << COMMON_TYPE_SHIFT);
        h->Data = Data;
        h->Lock = 0;
        h->Format = Format;
        h->Size = 0;
    }
    if (format_info((Format >> FMT_FORMAT_SHIFT) & 0xFF).linear) {
        const Resource *cur = g_st.textures[stage];
        h->Size = cur && resource_type(cur) != RTYPE_PALETTE ? ((const PixelContainer *)cur)->Size : 0;
    }
    D3DDevice_SetTexture(stage, h);
}

void __stdcall SM2_Begin(uint32_t PrimitiveType)
{
    DTRACE("%u", PrimitiveType);
    pb_begin(PrimitiveType);
}

void __stdcall SM2_SetVertexData2f(uint32_t Register, float a, float b)
{
    DTRACE("%u, %g, %g", Register, a, b);
    pb_vertex_data2f(Register, a, b);
}

// ---- direct vertex & pixel shaders ----

void __stdcall SM2_SetShaderConstantMode(uint32_t Mode)
{
    logf("[d3d] SetShaderConstantMode(0x%x)", Mode);
    pb_flush();
    g_st.shader_constant_mode = Mode;
    if (g_dev) {
        uint32_t &flags = *(uint32_t *)(g_dev + DEV_STATEFLAGS);
        if (Mode & 0x10u) flags |= 0x200u;
        else flags &= ~0x200u;
    }
    update_viewport_constants();
}

void __stdcall SM2_LoadVertexShaderProgram(const uint32_t *pFunction, uint32_t Address)
{
    DTRACE("%p, %u", pFunction, Address);
    if (!pFunction || Address >= kVsRamSlots) return;
    pb_flush();
    uint32_t insts = (pFunction[0] >> 16) & 0xFFFFu;
    if (Address + insts > kVsRamSlots) insts = kVsRamSlots - Address;
    memcpy(g_vs_ram[Address], pFunction + 1, insts * 16);
    g_vs_ram_gen++;
    if (g_vs_direct_active && Address <= g_vs_prog_addr && g_vs_prog_addr < Address + insts) {
        bind_direct_vs();
    }
}

void __stdcall SM2_LoadVertexShader(uint32_t Handle, uint32_t Address)
{
    DTRACE("0x%x, %u", Handle, Address);
    VertexShader *vs = vs_from_handle(Handle);
    if (!vs || !vs->program || Address >= kVsRamSlots) return;
    pb_flush();
    uint32_t insts = std::min(vs->program_insts, kVsRamSlots - Address);
    memcpy(g_vs_ram[Address], vs->program, insts * 16);
    g_vs_ram_gen++;
}

void __stdcall SM2_SelectVertexShaderDirect(const VafEntry *pVAF, uint32_t Address)
{
    DTRACE("%p, %u", pVAF, Address);
    pb_flush();
    if (pVAF) {
        memcpy(g_cur_vaf, pVAF, sizeof g_cur_vaf);
        g_has_vaf = true;
    }
    g_vs_prog_addr = Address;
    g_vs_direct_active = true;
    bind_direct_vs();
}

void __stdcall SM2_SelectVertexShader(uint32_t Handle, uint32_t Address)
{
    DTRACE("0x%x, %u", Handle, Address);
    pb_flush();
    if (Handle) {
        g_vs_direct_active = false;
        g_st.vertex_shader = Handle;
    } else {
        g_vs_prog_addr = Address;
        g_vs_direct_active = true;
        bind_direct_vs();
    }
}

void __stdcall SM2_SetVertexShaderInputDirect(const VafEntry *pVAF, uint32_t StreamCount, const StreamInput *pStreamInputs)
{
    DTRACE("%p, %u, %p", pVAF, StreamCount, pStreamInputs);
    pb_flush();
    if (!pVAF) {
        for (int i = 0; i < 16; i++) g_st.streams[i] = {nullptr, 0, 0};
        return;
    }
    memcpy(g_cur_vaf, pVAF, sizeof g_cur_vaf);
    g_has_vaf = true;
    uint32_t n = std::min(StreamCount, 16u);
    for (uint32_t i = 0; i < n; i++) {
        g_st.streams[i] = {pStreamInputs[i].vb, pStreamInputs[i].stride, pStreamInputs[i].offset};
    }
    for (uint32_t i = n; i < 16; i++) g_st.streams[i] = {nullptr, 0, 0};
    if (g_vs_direct_active) bind_direct_vs();
}

void __stdcall SM2_SetVertexShaderInput(uint32_t Handle, uint32_t StreamCount, const StreamInput *pStreamInputs)
{
    DTRACE("0x%x, %u, %p", Handle, StreamCount, pStreamInputs);
    pb_flush();
    if (!Handle) {
        for (int i = 0; i < 16; i++) g_st.streams[i] = {nullptr, 0, 0};
        return;
    }
    uint32_t n = std::min(StreamCount, 16u);
    for (uint32_t i = 0; i < n; i++) {
        g_st.streams[i] = {pStreamInputs[i].vb, pStreamInputs[i].stride, pStreamInputs[i].offset};
    }
    for (uint32_t i = n; i < 16; i++) g_st.streams[i] = {nullptr, 0, 0};
    g_vs_direct_active = false;
    g_st.vertex_shader = Handle;
}

void __stdcall SM2_SetVertexShader(uint32_t Handle)
{
    DTRACE("0x%x", Handle);
    g_vs_direct_active = false;
    D3DDevice_SetVertexShader(Handle);
}

void __stdcall SM2_SetPixelShaderProgram(const PixelShaderDef *pPSDef)
{
    DTRACE("%p", pPSDef);
    if (!pPSDef) {
        D3DDevice_SetPixelShader(0);
        return;
    }
    g_direct_ps_handle.def = pPSDef;
    D3DDevice_SetPixelShader((uint32_t)(uintptr_t)&g_direct_ps_handle);
}

// ---- render and texture-stage states ----

#define RS_SETTER(fn, state)                         \
    void __stdcall fn(uint32_t Value)                \
    {                                                \
        DTRACE("0x%x", Value);                       \
        pb_flush();                                  \
        write_render_state(state, Value);            \
    }
RS_SETTER(SM2_RS_PSTextureModes, XRS_PSTEXTUREMODES)
RS_SETTER(SM2_RS_EdgeAntiAlias, XRS_EDGEANTIALIAS)
RS_SETTER(SM2_RS_ShadowFunc, XRS_SHADOWFUNC)
RS_SETTER(SM2_RS_FogColor, XRS_FOGCOLOR)
RS_SETTER(SM2_RS_CullMode, XRS_CULLMODE)
RS_SETTER(SM2_RS_FrontFace, XRS_FRONTFACE)
RS_SETTER(SM2_RS_NormalizeNormals, XRS_NORMALIZENORMALS)
RS_SETTER(SM2_RS_TextureFactor, XRS_TEXTUREFACTOR)
RS_SETTER(SM2_RS_LineWidth, XRS_LINEWIDTH)
RS_SETTER(SM2_RS_Dxt1NoiseEnable, XRS_DXT1NOISEENABLE)
RS_SETTER(SM2_RS_LogicOp, XRS_LOGICOP)
RS_SETTER(SM2_RS_FillMode, XRS_FILLMODE)
RS_SETTER(SM2_RS_BackFillMode, XRS_BACKFILLMODE)
RS_SETTER(SM2_RS_TwoSidedLighting, XRS_TWOSIDEDLIGHTING)
RS_SETTER(SM2_RS_VertexBlend, XRS_VERTEXBLEND)
RS_SETTER(SM2_RS_ZEnable, XRS_ZENABLE)
RS_SETTER(SM2_RS_StencilEnable, XRS_STENCILENABLE)
RS_SETTER(SM2_RS_StencilFail, XRS_STENCILFAIL)
RS_SETTER(SM2_RS_YuvEnable, XRS_YUVENABLE)
RS_SETTER(SM2_RS_OcclusionCullEnable, XRS_OCCLUSIONCULLENABLE)
RS_SETTER(SM2_RS_StencilCullEnable, XRS_STENCILCULLENABLE)
RS_SETTER(SM2_RS_RopZCmpAlwaysRead, XRS_ROPZCMPALWAYSREAD)
RS_SETTER(SM2_RS_RopZRead, XRS_ROPZREAD)
RS_SETTER(SM2_RS_DoNotCullUncompressed, XRS_DONOTCULLUNCOMPRESSED)
RS_SETTER(SM2_RS_MultiSampleMode, XRS_MULTISAMPLEMODE)
RS_SETTER(SM2_RS_MultiSampleRenderTargetMode, XRS_MULTISAMPLERENDERTARGETMODE)
RS_SETTER(SM2_RS_MultiSampleAntiAlias, XRS_MULTISAMPLEANTIALIAS)
RS_SETTER(SM2_RS_MultiSampleMask, XRS_MULTISAMPLEMASK)
RS_SETTER(SM2_RS_SampleAlpha, XRS_SAMPLEALPHA)
#undef RS_SETTER

void __stdcall SM2_TS_TexCoordIndex(uint32_t Stage, uint32_t Value)
{
    DTRACE("%u, 0x%x", Stage, Value);
    pb_flush();
    if (Stage < 4) texture_state(Stage)[TSS_TEXCOORDINDEX] = Value;
}
void __stdcall SM2_TS_BumpEnv(uint32_t Stage, uint32_t Type, uint32_t Value)
{
    DTRACE("%u, %u, 0x%x", Stage, Type, Value);
    pb_flush();
    if (Stage < 4 && Type < 32) texture_state(Stage)[Type] = Value;
}
void __stdcall SM2_TS_BorderColor(uint32_t Stage, uint32_t Value)
{
    DTRACE("%u, 0x%x", Stage, Value);
    pb_flush();
    if (Stage < 4) texture_state(Stage)[TSS_BORDERCOLOR] = Value;
}
void __stdcall SM2_TS_ColorKeyColor(uint32_t Stage, uint32_t Value)
{
    DTRACE("%u, 0x%x", Stage, Value);
    pb_flush();
    if (Stage < 4) texture_state(Stage)[TSS_COLORKEYCOLOR] = Value;
}

// ---- table ----

#define H(addr, fn, params, ret) {addr, #fn, (void *)&fn, params, ret}
#define NATIVE(addr, name) {addr, name, nullptr, "", false}

static const Hle kTable[] = {
    // Verified pure-CPU functions (no GPU register access)
    NATIVE(0x003C4B70, "Direct3DCreate8 (mov eax,1; ret 4)"),
    NATIVE(0x003BE910, "D3DResource_GetPriority (Common >> 30)"),
    NATIVE(0x003BEB20, "D3DResource_GetType"),
    NATIVE(0x003BEBB0, "D3DResource_Register (Data += base)"),
    NATIVE(0x003BED10, "D3DBaseTexture_GetLevelCount"),
    NATIVE(0x003C0510, "D3DDevice_GetCreationParameters-like (mov [arg],1; ret 4)"),
    NATIVE(0x003C0520, "D3DDevice_GetDeviceCaps (memcpy 0x4EB718)"),

    // Device, frame, targets, sync, push buffer
    H(0x003C4AC0, Direct3D_CreateDevice, "s s s s s s", true),
    H(0x003C0990, SM2_Reset, "s", true),
    H(0x003C3F30, D3DDevice_Swap, "s", true),
    H(0x003C2A70, D3DDevice_Clear, "s s s s s s", true),
    H(0x003C08C0, D3DDevice_GetDisplayMode, "s", true),
    H(0x003C12F0, D3DDevice_GetDisplayFieldStatus, "s", false),
    H(0x003C0A40, D3DDevice_SetRenderTarget, "s s", true),
    H(0x003C0CC0, SM2_SetRenderTargetFast, "s s s", true),
    H(0x003C0DE0, SM2_GetBackBuffer2, "s", true),
    H(0x003C0E30, D3DDevice_GetDepthStencilSurface2, "", true),
    H(0x003C05D0, D3DDevice_SetTransform, "s s", false),
    H(0x003C0E50, D3DDevice_SetViewport, "s", false),
    H(0x003BEEC0, D3DDevice_GetViewportOffsetAndScale, "s s", false),
    H(0x003C1710, D3DDevice_SetScreenSpaceOffset, "s s", false),
    H(0x003C1410, D3DDevice_SetScissors, "s s s", false),
    H(0x003C0540, SM2_SetGammaRamp, "s s", false),
    H(0x003C0740, SM2_SetSwapCallback, "s", false),
    H(0x003C0760, SM2_BlockUntilVerticalBlank, "", false),
    H(0x003C0790, SM2_SetFlickerFilter, "s", false),
    H(0x003C07E0, SM2_SetSoftDisplayFilter, "s", false),
    H(0x003C1330, SM2_SetTileNoWait, "s s", false),
    H(0x003C0840, SM2_InsertFence, "", true),
    H(0x003C0730, SM2_BlockOnFence, "s", false),
    H(0x003C12C0, SM2_IsBusy, "", true),
    H(0x003C45F0, D3D_SetFence, "s", true),
    H(0x003C46B0, D3D_BlockOnTime, "s s", false),
    H(0x003C49C0, SM2_KickOffAndWaitForIdle, "", false),
    H(0x003C49E0, D3DResource_BlockUntilNotBusy, "s", false),
    H(0x003C4AA0, SM2_SetPushBufferSize, "s s", false),
    H(0x003C44A0, D3DDevice_BeginPush, "s", true),
    H(0x003C44C0, D3DDevice_EndPush, "s", false),
    H(0x003C4820, D3D_MakeRequestedSpace, "s s", true),
    H(0x003C4960, SM2_MakeSpace, "", true),
    H(0x003C4970, SM2_BeginStateBig, "s", true),
    H(0x003C4C20, SM2_RunPushBuffer, "s s", false),

    // Textures, palettes, immediate mode
    H(0x003C1080, D3DDevice_SetTexture, "s s", false),
    H(0x003C06F0, SM2_SwitchTexture, "ecx edx s", false),
    H(0x003C1230, D3DDevice_SetPalette, "s s", false),
    H(0x003C1EF0, SM2_Begin, "s", false),
    H(0x003C1F30, D3DDevice_End, "", false),
    H(0x003C1EB0, SM2_SetVertexData2f, "s s s", false),

    // Render states
    H(0x003BEE30, D3DDevice_SetRenderState_Simple, "ecx edx", false),
    H(0x003BEE60, D3DDevice_SetRenderStateNotInline, "s s", false),
    H(0x003BEE00, SM2_RS_PSTextureModes, "s", false),
    H(0x003BF130, SM2_RS_EdgeAntiAlias, "s", false),
    H(0x003BF170, SM2_RS_ShadowFunc, "s", false),
    H(0x003BF1B0, SM2_RS_FogColor, "s", false),
    H(0x003BF200, SM2_RS_CullMode, "s", false),
    H(0x003BF270, SM2_RS_FrontFace, "s", false),
    H(0x003BF2B0, SM2_RS_NormalizeNormals, "s", false),
    H(0x003BF2F0, SM2_RS_TextureFactor, "s", false),
    H(0x003BF350, SM2_RS_LineWidth, "s", false),
    H(0x003BF3C0, SM2_RS_Dxt1NoiseEnable, "s", false),
    // XDK derives the slope, constant offset and three enables, then saves ZBIAS.
    // Its only calls are to SetRenderStateNotInline (0x3BEE60), handled above.
    NATIVE(0x003BF440, "D3DDevice_SetRenderState_ZBias"),
    H(0x003BF4C0, SM2_RS_LogicOp, "s", false),
    H(0x003BF520, SM2_RS_FillMode, "s", false),
    H(0x003BF570, SM2_RS_BackFillMode, "s", false),
    H(0x003BF5D0, SM2_RS_TwoSidedLighting, "s", false),
    H(0x003BF650, SM2_RS_VertexBlend, "s", false),
    H(0x003C0080, SM2_RS_ZEnable, "s", false),
    H(0x003C0110, SM2_RS_StencilEnable, "s", false),
    H(0x003C01B0, SM2_RS_StencilFail, "s", false),
    H(0x003C0220, SM2_RS_YuvEnable, "s", false),
    H(0x003C0250, SM2_RS_OcclusionCullEnable, "s", false),
    H(0x003C02C0, SM2_RS_StencilCullEnable, "s", false),
    H(0x003C0330, SM2_RS_RopZCmpAlwaysRead, "s", false),
    H(0x003C0350, SM2_RS_RopZRead, "s", false),
    H(0x003C0370, SM2_RS_DoNotCullUncompressed, "s", false),
    H(0x003C0390, SM2_RS_MultiSampleMode, "s", false),
    H(0x003C03C0, SM2_RS_MultiSampleRenderTargetMode, "s", false),
    H(0x003C03F0, SM2_RS_MultiSampleAntiAlias, "s", false),
    H(0x003C0470, SM2_RS_MultiSampleMask, "s", false),
    H(0x003C04C0, SM2_RS_SampleAlpha, "s", false),

    // Texture stage states
    H(0x003BF8A0, D3DDevice_SetTextureStageStateNotInline, "s s s", false),
    H(0x003BF6A0, SM2_TS_TexCoordIndex, "s s", false),
    H(0x003BF7B0, SM2_TS_BumpEnv, "s s s", false),
    H(0x003BF820, SM2_TS_BorderColor, "s s", false),
    H(0x003BF860, SM2_TS_ColorKeyColor, "s s", false),

    // Shaders
    H(0x003C2500, SM2_SetShaderConstantMode, "s", false),
    H(0x003C23F0, SM2_LoadVertexShaderProgram, "s s", false),
    H(0x003C2390, SM2_LoadVertexShader, "s s", false),
    H(0x003C21E0, SM2_SelectVertexShaderDirect, "s s", false),
    H(0x003C2460, SM2_SelectVertexShader, "s s", false),
    H(0x003C2350, SM2_SetVertexShaderInputDirect, "s s s", false),
    H(0x003C28C0, SM2_SetVertexShaderInput, "s s s", false),
    H(0x003C2750, SM2_SetVertexShader, "s", false),
    H(0x003C2220, D3DDevice_SetVertexShaderConstant1Fast, "ecx edx", false),
    H(0x003C2270, D3DDevice_SetVertexShaderConstantNotInlineFast, "ecx edx s", false),
    H(0x003C2E60, SM2_SetPixelShaderProgram, "s", false),
    H(0x003C2EA0, D3DDevice_SetPixelShader, "s", false),
    H(0x003C30A0, D3DDevice_SetPixelShaderConstant, "s s s", false),

    // Draws
    H(0x003C1A40, D3DDevice_DrawVerticesUP, "s s s s", false),
    H(0x003C1BB0, D3DDevice_DrawVertices, "s s s", false),
    H(0x003C1C50, D3DDevice_DrawIndexedVertices, "s s s", false),

    // Resources
    H(0x003BEC60, D3DDevice_CreateTexture2, "s s s s s s s", true),
    H(0x003C3400, D3D_CreateSurface2, "s s s s", true),
    H(0x003BED30, D3DTexture_GetSurfaceLevel2, "s s", true),
    H(0x003BEDB0, D3DCubeTexture_GetCubeMapSurface2, "s s s", true),
    H(0x003BED80, D3DTexture_LockRect, "s s s s s", true),
    H(0x003BED20, X5849_Get2DSurfaceDesc, "s s s", false), // D3DTexture_GetLevelDesc (jmp Get2DSurfaceDesc)
    H(0x003C52E0, X5849_Get2DSurfaceDesc, "s s s", false),
    H(0x003C3490, X5849_SurfaceGetDesc, "s s", false),
    H(0x003C34B0, D3DSurface_LockRect, "s s s s", true),
    H(0x003BE8A0, D3DVertexBuffer_Lock2, "s s", true),
    H(0x003BE8F0, D3DPalette_Lock2, "s s", true),
    H(0x003BEA90, D3DResource_AddRef, "s", true),
    H(0x003BEAD0, D3DResource_Release, "s", true),
    H(0x003BE970, D3D_DestroyResource, "s", false),
    H(0x003BEBE0, D3DResource_BlockUntilNotBusy, "s", false),
};

const Hle *hle_sm2_d3d_table(size_t *count)
{
    *count = sizeof kTable / sizeof kTable[0];
    return kTable;
}

} // namespace xd3d
