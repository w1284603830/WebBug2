#include "d3d/pshader.h"

#include "d3d/host.h"
#include "perf.h"
#include "d3d/nv2a_psh.h"
#include "d3d/state.h"

#include "d3d/compiler.h"

#include <cstring>
#include <string>
#include <unordered_map>

namespace xd3d {
namespace {

std::unordered_map<std::string, IDirect3DPixelShader9 *> g_cache; // key: program dwords (no constants) + cube mask

uint32_t cube_mask()
{
    uint32_t m = 0;
    for (int s = 0; s < 4; s++) {
        Resource *r = g_st.textures[s];
        if (r && resource_type(r) == RTYPE_TEXTURE && (((PixelContainer *)r)->Format & FMT_CUBEMAP)) m |= 1u << s;
    }
    return m;
}

} // namespace

// What the bound textures and their stage states add to the definition (psh_to_hlsl's extra): depth-format textures
// (shadow buffers) compare instead of returning a colour, ALPHAKILL kills a pixel whose texel alpha is 0.
uint32_t stage_bits()
{
    uint32_t m = 0;
    for (int s = 0; s < 4; s++) {
        Resource *r = g_st.textures[s];
        if (!r || resource_type(r) != RTYPE_TEXTURE) continue;
        const uint32_t *ts = texture_state(s);
        if (ts[11] & 4) m |= 0x10000u << s; // D3DTALPHAKILL_ENABLE
        const uint32_t f = (((PixelContainer *)r)->Format >> FMT_FORMAT_SHIFT) & 0xFF;
        if (f < XFMT_D24S8 || f > XFMT_LIN_F16) continue;
        m |= 1u << s;
        if (f == XFMT_D24S8 || f == XFMT_F24S8 || f == XFMT_LIN_D24S8 || f == XFMT_LIN_F24S8) m |= 0x10u << s;
        if (ts[3] >= 2) m |= 0x100u << s; // linear magnification: the NV2A blends four compares
    }
    if (m & 0xF) m |= ((render_state()[XRS_SHADOWFUNC] - 0x200) & 7) << 12;
    return m;
}

namespace {

uint32_t pack_color(const float *v)
{
    auto c = [](float f) {
        f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
        return (uint32_t)(f * 255.0f + 0.5f);
    };
    return (c(v[3]) << 24) | (c(v[0]) << 16) | (c(v[1]) << 8) | c(v[2]);
}

void unpack_color(uint32_t c, float *o)
{
    o[0] = ((c >> 16) & 255) / 255.0f;
    o[1] = ((c >> 8) & 255) / 255.0f;
    o[2] = (c & 255) / 255.0f;
    o[3] = (c >> 24) / 255.0f;
}

void log_def(const PixelShaderDef &d)
{
    logf("[psh] combiners 0x%x texmodes 0x%x dotmap 0x%x inputtex 0x%x compare 0x%x final 0x%08x 0x%08x", d.PSCombinerCount,
         d.PSTextureModes, d.PSDotMapping, d.PSInputTexture, d.PSCompareMode, d.PSFinalCombinerInputsABCD, d.PSFinalCombinerInputsEFG);
    for (uint32_t i = 0; i < (d.PSCombinerCount & 0xFF) && i < 8; i++)
        logf("[psh]   stage %u: rgb in 0x%08x out 0x%08x | alpha in 0x%08x out 0x%08x", i, d.PSRGBInputs[i], d.PSRGBOutputs[i],
             d.PSAlphaInputs[i], d.PSAlphaOutputs[i]);
}

} // namespace

IDirect3DPixelShader9 *ps_host_shader(bool fog_input)
{
    const uint32_t *rs = render_state();
    PixelShaderDef def = {};
    memcpy(&def, rs, 57 * 4);
    def.PSTextureModes = rs[XRS_PSTEXTUREMODES];
    // A shader without a final combiner gets the one Xbox D3D builds from the render states (the game's lazy fog
    // update, 0x132a10): r0 (+ specular v1 with SPECULARENABLE), blended toward the fog colour by FOG.a with
    // FOGENABLE. Returning plain r0 loses the fog: FF2's first-person title background lit up (black fog gone).
    uint32_t default_final = 0;
    if (!def.PSFinalCombinerInputsABCD && !def.PSFinalCombinerInputsEFG) {
        const bool fog = rs[XRS_FOGENABLE] != 0, spec = rs[XRS_SPECULARENABLE] != 0;
        def.PSFinalCombinerInputsABCD = fog ? 0x130c0300u + (spec ? 0x20000u : 0u) : (spec ? 0x0eu : 0x0cu);
        def.PSFinalCombinerInputsEFG = 0x1c80;
        default_final = 0x200u | (fog ? 0x400u : 0u) | (spec ? 0x800u : 0u);
    }
    uint32_t cube = cube_mask();
    const uint32_t extra = stage_bits();
    // key: everything except the constant values (10-25, 43, 44)
    uint32_t key[49];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 57; i++)
        if (!(i >= 10 && i <= 25) && i != 43 && i != 44) key[n++] = rs[i];
    key[n++] = def.PSTextureModes;
    key[n++] = cube | (fog_input ? 0x100u : 0u) | default_final;
    key[n++] = extra;
    static uint32_t last_key[49], last_n;
    static IDirect3DPixelShader9 *last_ps;
    if (n == last_n && !memcmp(key, last_key, n * 4)) return last_ps; // most draws keep the previous shader
    std::string k((const char *)key, n * 4);
    auto it = g_cache.find(k);
    if (it != g_cache.end()) {
        memcpy(last_key, key, n * 4);
        last_n = n;
        return last_ps = it->second;
    }

    std::string hlsl = psh_to_hlsl(def, cube, fog_input, extra);
    if (hlsl.find("not emulated") != std::string::npos) // a texture mode the translator leaves out (logged for reports)
        KNOTE_ONCE("pixel shader uses a texture mode that is not emulated (that stage reads 0): texmodes 0x%x", def.PSTextureModes);
    perf::Scope perf_scope(perf::kCompile);
    ID3DBlob *errors = nullptr;
    IDirect3DPixelShader9 *ps = nullptr;
    HRESULT hr = translated_shader(hlsl,true,[&](const DWORD *code) { return host3d::dev()->CreatePixelShader(code,&ps); },&errors);
    static int logged;
    if (FAILED(hr)) {
        logf("[psh] shader creation failed 0x%08x: %s", hr, errors ? (const char *)errors->GetBufferPointer() : "?");
        log_def(def);
        static int dumped;
        if (dumped++ < 3) logf("[psh] HLSL:\n%s", hlsl.c_str());
    } else if (logged++ < 40) {
        logf("[psh] pixel shader #%zu translated (cube mask 0x%x)", g_cache.size() + 1, cube);
        log_def(def);
    }
    if (errors) errors->Release();
    g_cache[k] = ps; // failures are cached too (drawn with the fallback)
    memcpy(last_key, key, n * 4);
    last_n = n;
    return last_ps = ps;
}

void upload_ps_constants(IDirect3DDevice9 *d)
{
    const uint32_t *rs = render_state();
    float c[23][4];
    for (int i = 0; i < 8; i++) {
        unpack_color(rs[XRS_PSCONSTANT0_0 + i], c[i]);
        unpack_color(rs[XRS_PSCONSTANT1_0 + i], c[8 + i]);
    }
    unpack_color(rs[43], c[16]); // PSFinalCombinerConstant0
    unpack_color(rs[44], c[17]); // PSFinalCombinerConstant1
    unpack_color(rs[XRS_FOGCOLOR], c[18]);
    for (int s = 0; s < 4; s++) {
        const uint32_t *ts = texture_state(s);
        memcpy(&c[19 + s][0], &ts[22], 4); // BUMPENVMAT00
        memcpy(&c[19 + s][1], &ts[23], 4); // BUMPENVMAT01
        memcpy(&c[19 + s][2], &ts[25], 4); // BUMPENVMAT10
        memcpy(&c[19 + s][3], &ts[24], 4); // BUMPENVMAT11
    }
    d->SetPixelShaderConstantF(0, &c[0][0], 23);
}

void ps_set_constant(const PixelShaderDef *def, uint32_t reg, const float *v)
{
    uint32_t color = pack_color(v);
    uint32_t *rs = render_state();
    for (int i = 0; i < 8; i++) {
        if (((def->PSC0Mapping >> (4 * i)) & 0xF) == reg) rs[XRS_PSCONSTANT0_0 + i] = color;
        if (((def->PSC1Mapping >> (4 * i)) & 0xF) == reg) rs[XRS_PSCONSTANT1_0 + i] = color;
    }
    if ((def->PSFinalCombinerConstants & 0xF) == reg) rs[43] = color;
    if (((def->PSFinalCombinerConstants >> 4) & 0xF) == reg) rs[44] = color;
}

} // namespace xd3d
