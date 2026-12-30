// Direct3D 11 offscreen mesh renderer implementation.
// See viewers/mesh_renderer.hpp for the public API, lifetime and state contract.

#include "viewers/mesh_renderer.hpp"

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <d3d11.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "pak/shader_pack.hpp"
#include "ui/tracy_profiler.hpp"
#include "viewers/ani.hpp"
#include "viewers/dds.hpp"
#include "viewers/effect_system.hpp"
#include "viewers/material.hpp"
#include "viewers/msh.hpp"
#include "viewers/skeleton.hpp"
#include "viewers/skn.hpp"

namespace dnt::viewers {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kMaxViewportSize = 8192;

template <class T>
void safe_release(T*& p) {
    if (p != nullptr) {
        p->Release();
        p = nullptr;
    }
}

std::string lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && static_cast<unsigned char>(s[b]) <= 0x20u) ++b;
    while (e > b && static_cast<unsigned char>(s[e - 1]) <= 0x20u) --e;
    return std::string(s.substr(b, e - b));
}

std::string hr_string(const char* what, HRESULT hr) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "%s failed (hr=0x%08lx)", what, static_cast<unsigned long>(hr));
    return buf;
}

// Fallback palette for meshes without a resolved SKN material (flat unlit tint).
constexpr std::uint32_t kPalette[] = {
    0x4E9A9Au, 0xB86B4Bu, 0x7C9C5Au, 0x9A6B9Au, 0xC2A34Eu, 0x5A7FB8u, 0xB85A6Bu, 0x7A8A9Au,
};

// --- Constant buffer layouts (must match the HLSL declarations below) -------------------------
struct alignas(16) FrameCB {
    float center_scale[4];  // xyz center (raw), w normScale
    float eye_focal[4];     // xyz eye (normalized), w focal
    float angles[4];        // cosX, sinX, cosY, sinY
    float viewport[4];      // halfW, halfH, alphaRef, bgLum
    float light_ambient[4]; // rgb
    float light_dir[4];     // xyz key light (view space)
    float light_dir2[4];    // xyz fill light (view space)
};
static_assert(sizeof(FrameCB) == 112, "FrameCB layout");

struct alignas(16) MaterialCB {
    float diffuse[4];
    float ambient[4];
    std::uint32_t use_tex;
    std::uint32_t unlit_mode;
    std::uint32_t emissive;
    std::uint32_t alpha_mode;
};
static_assert(sizeof(MaterialCB) == 48, "MaterialCB layout");

struct MeshVertex {
    float pos[3];
    float nrm[3];
    float uv[2];
};
static_assert(sizeof(MeshVertex) == 32, "MeshVertex stride");
static_assert(sizeof(DynamicMeshVertex) == sizeof(MeshVertex), "DynamicMeshVertex stride");

struct alignas(16) TerrainCB {
    float distances[4]; // world units per UV repeat (<= 0 -> 1)
    float rotations[4]; // degrees around the up axis
};
static_assert(sizeof(TerrainCB) == 32, "TerrainCB layout");
static_assert(sizeof(TerrainVertex) == 40, "TerrainVertex stride");

struct GridVertex {
    float pos[3];
    float col[4];
};
static_assert(sizeof(GridVertex) == 28, "GridVertex stride");

// FX (particles / EFF mesh cards / decals): pos3, uv2, rgba4.
struct FxVertex {
    float pos[3];
    float uv[2];
    float col[4];
};
static_assert(sizeof(FxVertex) == 36, "FxVertex stride");

struct alignas(16) FxCB {
    float params[4];   // x useTex, y bump, z lit, w premultiply
    float params2[4];  // x alphaTest, y alphaModulate, z alphaRef, w unused
    float light_dir[4]; // xyz view-space light direction (same convention as GlMeshRenderer)
    float scroll[4];   // xy UV scroll speed, z time (seconds), w scroll/mask enabled
};
static_assert(sizeof(FxCB) == 64, "FxCB layout");

// Zero-based D3D9 blend index (GlMeshRenderer.blendModeToGl table) -> D3D11 blend factor.
// The game client maps D3DBLEND_DESTALPHA (zero-based index 6, raw EFF destBlend 7 / PTC dst 6)
// to D3D11_BLEND_ONE: verified against the game capture (RenderDoc here-frame13253.rdc) where
// WJ-Fx_Wind_Helix_Reverse / WJ-FX_ElectricBend elements with raw dest=7 render as
// SRC_ALPHA + ONE [ADD], never as SRC_ALPHA + DEST_ALPHA.
D3D11_BLEND fx_blend_factor(int mode) {
    switch (mode) {
        case 0: return D3D11_BLEND_ZERO;
        case 1: return D3D11_BLEND_ONE;
        case 2: return D3D11_BLEND_SRC_COLOR;
        case 3: return D3D11_BLEND_INV_SRC_COLOR;
        case 4: return D3D11_BLEND_SRC_ALPHA;
        case 5: return D3D11_BLEND_INV_SRC_ALPHA;
        case 6: return D3D11_BLEND_ONE; // game client: DESTALPHA -> ONE
        case 7: return D3D11_BLEND_INV_DEST_ALPHA;
        case 8: return D3D11_BLEND_DEST_COLOR;
        case 9: return D3D11_BLEND_INV_DEST_COLOR;
        case 10: return D3D11_BLEND_SRC_ALPHA_SAT;
        case 11: return D3D11_BLEND_ZERO; // BOTHSRCALPHA (approximation, mirrors the GL mapping)
        case 12: return D3D11_BLEND_ONE;  // BOTHINVSRCALPHA (approximation)
        case 13: return D3D11_BLEND_BLEND_FACTOR;
        case 14: return D3D11_BLEND_INV_BLEND_FACTOR;
        default: return D3D11_BLEND_ZERO;
    }
}

D3D11_BLEND_OP fx_blend_op(int op) {
    switch (op) {
        case 1: return D3D11_BLEND_OP_SUBTRACT;
        case 2: return D3D11_BLEND_OP_REV_SUBTRACT;
        case 3: return D3D11_BLEND_OP_MIN;
        case 4: return D3D11_BLEND_OP_MAX;
        default: return D3D11_BLEND_OP_ADD;
    }
}

// --- HLSL ------------------------------------------------------------------------------------
// All shaders share FrameCB at b0.  MaterialCB lives at b1 for the mesh shaders.
constexpr const char* kMeshVS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;   // xyz = model center (raw), w = normScale
    float4 uEyeFocal;      // xyz = eye (normalized model space), w = focal
    float4 uAngles;        // cosX, sinX, cosY, sinY
    float4 uViewport;      // halfW, halfH, alphaRef, bgLum
    float4 uLightAmbient;  // rgb
    float4 uLightDir;      // key light direction (view space)
    float4 uLightDir2;     // fill light direction (view space)
};
cbuffer MaterialCB : register(b1)
{
    float4 uDiffuse;
    float4 uAmbient;
    uint uUseTex;
    uint uUnlitMode;
    uint uEmissive;
    uint uAlphaMode;
};

struct VSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float2 uv  : TEXCOORD0;
};

struct VSOut
{
    float4 pos     : SV_Position;
    float2 uv      : TEXCOORD0;
    float3 viewPos : TEXCOORD1;
    float3 viewNrm : TEXCOORD2;
};

VSOut VSMain(VSIn i)
{
    float3 p = (i.pos - uCenterScale.xyz) * uCenterScale.w - uEyeFocal.xyz;
    float cosX = uAngles.x, sinX = uAngles.y, cosY = uAngles.z, sinY = uAngles.w;
    // Turntable: yaw around Y first, then pitch around X (VERT_SRC, row-vector math).
    float x1 = p.x * cosY + p.z * sinY;
    float z1 = -p.x * sinY + p.z * cosY;
    float y2 = p.y * cosX - z1 * sinX;
    float z2 = p.y * sinX + z1 * cosX;
    // Rotate the vertex normal into view space with the same basis.
    float nx1 = i.nrm.x * cosY + i.nrm.z * sinY;
    float nz1 = -i.nrm.x * sinY + i.nrm.z * cosY;

    float focal = uEyeFocal.w;
    float halfW = max(uViewport.x, 1.0);
    float halfH = max(uViewport.y, 1.0);
    // Linear view-depth mapping near=1 .. far=100000 normalized units; w = z2 gives the
    // perspective divide x_ndc = x1 * focal / (halfW * z2) matching the projection.
    float depth = min((z2 - 1.0) / 99999.0, 1.0);

    VSOut o;
    o.pos = float4(x1 * focal / halfW, y2 * focal / halfH, depth * z2, z2);
    o.uv = i.uv;
    o.viewPos = float3(x1, y2, z2);
    o.viewNrm = float3(nx1, i.nrm.y * cosX - nz1 * sinX, i.nrm.y * sinX + nz1 * cosX);
    return o;
}
)HLSL";

constexpr const char* kMeshPS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};
cbuffer MaterialCB : register(b1)
{
    float4 uDiffuse;
    float4 uAmbient;
    uint uUseTex;
    uint uUnlitMode;
    uint uEmissive;
    uint uAlphaMode;
};

Texture2D uTex : register(t0);
SamplerState uSamp : register(s0);

struct PSIn
{
    float4 pos     : SV_Position;
    float2 uv      : TEXCOORD0;
    float3 viewPos : TEXCOORD1;
    float3 viewNrm : TEXCOORD2;
};

float4 PSMain(PSIn i, bool frontFace : SV_IsFrontFace) : SV_Target
{
    float4 texel = (uUseTex != 0) ? uTex.Sample(uSamp, i.uv) : float4(1.0, 1.0, 1.0, 1.0);
    // Client / GlMeshRenderer: alpha = g_MaterialAmbient.a * tex.a.
    float alpha = uAmbient.a * texel.a;
    float alpha8 = floor(clamp(alpha, 0.0, 1.0) * 255.0 + 0.5);
    if (uAlphaMode == 1 && alpha8 < uViewport.z) discard;

    float3 rgb;
    if (uUnlitMode == 2)
    {
        rgb = texel.rgb; // SkyBox.fx
    }
    else if (uUnlitMode == 1)
    {
        rgb = texel.rgb * uAmbient.rgb; // Flat.fx
    }
    else
    {
        float3 n;
        float nl = length(i.viewNrm);
        if (nl > 0.01) n = i.viewNrm / nl;
        else n = normalize(-cross(ddx(i.viewPos), ddy(i.viewPos)));
        if (!frontFace) n = -n; // two-sided lighting
        float ndl = 0.85 * max(0.0, dot(n, normalize(uLightDir.xyz)))
                  + 0.45 * max(0.0, dot(n, normalize(uLightDir2.xyz)));
        rgb = (uAmbient.rgb * uLightAmbient.rgb + uDiffuse.rgb * ndl) * texel.rgb;
        if (uEmissive != 0) rgb += texel.rgb * uAmbient.rgb * 0.35;
    }
    rgb = clamp(rgb, 0.0, 1.0);
    if (uAlphaMode == 2)
    {
        // Premultiplied alpha: blend state is ONE / INV_SRC_ALPHA.
        return float4(rgb * alpha, alpha);
    }
    return float4(rgb, 1.0);
}
)HLSL";

// --- Layered terrain shaders -------------------------------------------------------------------
// Same FrameCB at b0 and vertex transform / normal transform / light formula as the mesh shaders.
// TerrainCB at b1 holds 4 layer distances (world units per UV repeat) and rotations (degrees).
constexpr const char* kTerrainVS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};

struct VSIn
{
    float3 pos     : POSITION;
    float3 nrm     : NORMAL;
    float4 weights : TEXCOORD0;
};

struct VSOut
{
    float4 pos     : SV_Position;
    float3 viewPos : TEXCOORD0;
    float3 viewNrm : TEXCOORD1;
    float2 worldXZ : TEXCOORD2;
    float4 weights : TEXCOORD3;
};

VSOut VSMain(VSIn i)
{
    float3 p = (i.pos - uCenterScale.xyz) * uCenterScale.w - uEyeFocal.xyz;
    float cosX = uAngles.x, sinX = uAngles.y, cosY = uAngles.z, sinY = uAngles.w;
    float x1 = p.x * cosY + p.z * sinY;
    float z1 = -p.x * sinY + p.z * cosY;
    float y2 = p.y * cosX - z1 * sinX;
    float z2 = p.y * sinX + z1 * cosX;
    float nx1 = i.nrm.x * cosY + i.nrm.z * sinY;
    float nz1 = -i.nrm.x * sinY + i.nrm.z * cosY;

    float focal = uEyeFocal.w;
    float halfW = max(uViewport.x, 1.0);
    float halfH = max(uViewport.y, 1.0);
    float depth = min((z2 - 1.0) / 99999.0, 1.0);

    VSOut o;
    o.pos = float4(x1 * focal / halfW, y2 * focal / halfH, depth * z2, z2);
    o.viewPos = float3(x1, y2, z2);
    o.viewNrm = float3(nx1, i.nrm.y * cosX - nz1 * sinX, i.nrm.y * sinX + nz1 * cosX);
    o.worldXZ = i.pos.xz;
    o.weights = i.weights;
    return o;
}
)HLSL";

constexpr const char* kTerrainPS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};
cbuffer TerrainCB : register(b1)
{
    float4 uTerrainDistances;
    float4 uTerrainRotations;
};

Texture2D uLayer0 : register(t0);
Texture2D uLayer1 : register(t1);
Texture2D uLayer2 : register(t2);
Texture2D uLayer3 : register(t3);
SamplerState uSamp : register(s0);

struct PSIn
{
    float4 pos     : SV_Position;
    float3 viewPos : TEXCOORD0;
    float3 viewNrm : TEXCOORD1;
    float2 worldXZ : TEXCOORD2;
    float4 weights : TEXCOORD3;
};

float4 SampleLayer(Texture2D tex, float2 xz, float weight, float rotDeg, float dist)
{
    float d = (dist > 1e-6) ? dist : 1.0;
    float rad = radians(rotDeg);
    float c = cos(rad), s = sin(rad);
    float2 p = float2(xz.x * c - xz.y * s, xz.x * s + xz.y * c);
    return weight * tex.Sample(uSamp, p / d);
}

float4 PSMain(PSIn i, bool frontFace : SV_IsFrontFace) : SV_Target
{
    float4 w = i.weights;
    float sum = w.x + w.y + w.z + w.w;
    if (sum <= 1e-5)
        w = float4(1.0, 0.0, 0.0, 0.0);
    else
        w /= sum;

    float4 texel = float4(0.0, 0.0, 0.0, 0.0);
    texel += SampleLayer(uLayer0, i.worldXZ, w.x, uTerrainRotations.x, uTerrainDistances.x);
    texel += SampleLayer(uLayer1, i.worldXZ, w.y, uTerrainRotations.y, uTerrainDistances.y);
    texel += SampleLayer(uLayer2, i.worldXZ, w.z, uTerrainRotations.z, uTerrainDistances.z);
    texel += SampleLayer(uLayer3, i.worldXZ, w.w, uTerrainRotations.w, uTerrainDistances.w);

    float3 n;
    float nl = length(i.viewNrm);
    if (nl > 0.01) n = i.viewNrm / nl;
    else n = normalize(-cross(ddx(i.viewPos), ddy(i.viewPos)));
    if (!frontFace) n = -n; // two-sided lighting
    float ndl = 0.85 * max(0.0, dot(n, normalize(uLightDir.xyz)))
              + 0.45 * max(0.0, dot(n, normalize(uLightDir2.xyz)));
    const float3 ambient = float3(0.7, 0.7, 0.7);
    const float3 diffuse = float3(1.0, 1.0, 1.0);
    float3 rgb = (ambient * uLightAmbient.rgb + diffuse * ndl) * texel.rgb;
    rgb += texel.rgb * ambient * 0.35; // emissive (same style as the mesh PS emissive term)
    rgb = clamp(rgb, 0.0, 1.0);
    return float4(rgb, 1.0);
}
)HLSL";

constexpr const char* kGridVS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};

struct VSIn
{
    float3 pos : POSITION;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 pos : SV_Position;
    float4 col : COLOR0;
};

VSOut VSMain(VSIn i)
{
    float3 p = (i.pos - uCenterScale.xyz) * uCenterScale.w - uEyeFocal.xyz;
    float cosX = uAngles.x, sinX = uAngles.y, cosY = uAngles.z, sinY = uAngles.w;
    float x1 = p.x * cosY + p.z * sinY;
    float z1 = -p.x * sinY + p.z * cosY;
    float y2 = p.y * cosX - z1 * sinX;
    float z2 = p.y * sinX + z1 * cosX;
    float focal = uEyeFocal.w;
    float halfW = max(uViewport.x, 1.0);
    float halfH = max(uViewport.y, 1.0);
    float depth = min((z2 - 1.0) / 99999.0, 1.0);
    VSOut o;
    o.pos = float4(x1 * focal / halfW, y2 * focal / halfH, depth * z2, z2);
    o.col = i.col;
    return o;
}
)HLSL";

constexpr const char* kGridPS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};

struct PSIn
{
    float4 pos : SV_Position;
    float4 col : COLOR0;
};

float4 PSMain(PSIn i) : SV_Target
{
    float3 rgb = i.col.rgb;
    float a = i.col.a;
    // Contrast inversion on light backgrounds (uBgLum > 0.5 rule): darken grid and axes.
    if (uViewport.w > 0.5)
    {
        rgb *= (a > 0.2 ? 0.30 : 0.55);
        a = saturate(a * 1.4);
    }
    // Premultiplied output for the ONE / INV_SRC_ALPHA blend state.
    return float4(rgb * a, a);
}
)HLSL";

// --- FX shaders (particles, EFF mesh cards, ground decals) ---------------------------------------
// Same FrameCB at b0 and raw-model-space turntable transform as the mesh/grid shaders, so FX
// share the scene camera and bounds normalization (GlMeshRenderer FX_VERT_SRC/FX_FRAG_SRC).
constexpr const char* kFxVS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};

struct VSIn
{
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 pos     : SV_Position;
    float2 uv      : TEXCOORD0;
    float4 col     : COLOR0;
    float3 screen  : TEXCOORD1; // screen UV (fs_particle_bump); xy = pixel / viewport
    float3 viewPos : TEXCOORD2; // view-space position for the built-in lit fallback
    float3 t7      : TEXCOORD7;
    float4 fog     : FOGFACTOR;
};

VSOut VSMain(VSIn i)
{
    float3 p = (i.pos - uCenterScale.xyz) * uCenterScale.w - uEyeFocal.xyz;
    float cosX = uAngles.x, sinX = uAngles.y, cosY = uAngles.z, sinY = uAngles.w;
    float x1 = p.x * cosY + p.z * sinY;
    float z1 = -p.x * sinY + p.z * cosY;
    float y2 = p.y * cosX - z1 * sinX;
    float z2 = p.y * sinX + z1 * cosX;
    float focal = uEyeFocal.w;
    float halfW = max(uViewport.x, 1.0);
    float halfH = max(uViewport.y, 1.0);
    float depth = min((z2 - 1.0) / 99999.0, 1.0);
    VSOut o;
    o.pos = float4(x1 * focal / halfW, y2 * focal / halfH, depth * z2, z2);
    o.uv = i.uv;
    o.col = i.col;
    float ndcX = x1 * focal / (halfW * max(z2, 1e-5));
    float ndcY = y2 * focal / (halfH * max(z2, 1e-5));
    o.screen = float3(ndcX * 0.5 + 0.5, 0.5 - ndcY * 0.5, 0.0);
    o.viewPos = float3(x1, y2, z2);
    o.t7 = float3(0.0, 0.0, 0.0);
    o.fog = float4(0.0, 0.0, 1.0, 0.0);
    return o;
}
)HLSL";

// Vertex-shader adapter for the game's compiled fs_particle / fs_particle_bump pixel shaders
// (dnshaders2.dat). The output semantics are declared in the exact order/masks expected by
// those pixel shaders (SV_Position, COLOR, TEXCOORD7, FOGFACTOR, TEXCOORD0, TEXCOORD1); the
// client's vs_particle consumes its GPU particle vertex format (44-byte emitter buffer +
// u_Particle* tables), while DNTool's CPU particle simulator produces plain billboard quads.
constexpr const char* kGameSpriteVS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};

struct VSIn
{
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct VSOut
{
    float4 pos    : SV_Position;
    float4 col    : COLOR0;
    float3 t7     : TEXCOORD7;
    float4 fog    : FOGFACTOR;
    float2 uv     : TEXCOORD0;
    float3 screen : TEXCOORD1;
};

VSOut VSMain(VSIn i)
{
    float3 p = (i.pos - uCenterScale.xyz) * uCenterScale.w - uEyeFocal.xyz;
    float cosX = uAngles.x, sinX = uAngles.y, cosY = uAngles.z, sinY = uAngles.w;
    float x1 = p.x * cosY + p.z * sinY;
    float z1 = -p.x * sinY + p.z * cosY;
    float y2 = p.y * cosX - z1 * sinX;
    float z2 = p.y * sinX + z1 * cosX;
    float focal = uEyeFocal.w;
    float halfW = max(uViewport.x, 1.0);
    float halfH = max(uViewport.y, 1.0);
    float depth = min((z2 - 1.0) / 99999.0, 1.0);
    VSOut o;
    o.pos = float4(x1 * focal / halfW, y2 * focal / halfH, depth * z2, z2);
    o.col = i.col;
    o.t7 = float3(0.0, 0.0, 0.0);
    o.fog = float4(0.0, 0.0, 1.0, 0.0);
    o.uv = i.uv;
    float ndcX = x1 * focal / (halfW * max(z2, 1e-5));
    float ndcY = y2 * focal / (halfH * max(z2, 1e-5));
    o.screen = float3(ndcX * 0.5 + 0.5, 0.5 - ndcY * 0.5, 0.0);
    return o;
}
)HLSL";

constexpr const char* kFxPS = R"HLSL(
cbuffer FrameCB : register(b0)
{
    float4 uCenterScale;
    float4 uEyeFocal;
    float4 uAngles;
    float4 uViewport;
    float4 uLightAmbient;
    float4 uLightDir;
    float4 uLightDir2;
};
cbuffer FxCB : register(b2)
{
    float4 uFxParams;   // x useTex, y bump, z lit, w premultiply
    float4 uFxParams2;  // x alphaTest, y alphaModulate, z alphaRef, w unused
    float4 uFxLightDir; // xyz view-space light direction
    float4 uFxScroll;   // xy UV scroll speed, z time (seconds), w scroll/mask enabled
};

Texture2D uTex : register(t0);
Texture2D uBackBuffer : register(t1);
Texture2D uMaskTex : register(t2);
SamplerState uSamp : register(s0);
SamplerState uSampClamp : register(s1);

struct PSIn
{
    float4 pos     : SV_Position;
    float2 uv      : TEXCOORD0;
    float4 col     : COLOR0;
    float3 viewPos : TEXCOORD2;
};

float4 PSMain(PSIn i) : SV_Target
{
    // DiffuseUVScroll* FX meshes (game PS 102994 lines 161-173): sample the mask texture at the
    // base UV, offset the diffuse UV by mask.r * frac(scroll * time), and multiply the diffuse
    // alpha by mask.a.  Flat / non-scroll FX meshes keep the plain texel sample.
    float2 uv = i.uv;
    float4 mask = float4(1.0, 1.0, 1.0, 1.0);
    if (uFxScroll.w != 0.0)
    {
        mask = uMaskTex.Sample(uSamp, i.uv);
        uv += mask.r * frac(uFxScroll.xy * uFxScroll.z);
    }
    float4 texel = (uFxParams.x != 0.0) ? uTex.Sample(uSamp, uv) : float4(1.0, 1.0, 1.0, 1.0);
    float4 c;
    if (uFxParams.y != 0.0)
    {
        // fs_particle_bump: refract the already-rendered frame.  i.pos.xy is the pixel center;
        // uViewport.xy are half extents, so pixel / (2*half) = screen UV matching the copied
        // back buffer (row 0 = top).  Offset = (r-0.5, 0.5-g) * 0.01 (RenderDoc EID 37690).
        float2 screenUV = i.pos.xy * float2(0.5 / max(uViewport.x, 1.0), 0.5 / max(uViewport.y, 1.0));
        float2 distort = float2(texel.r - 0.5, 0.5 - texel.g) * 0.01;
        float4 bg = uBackBuffer.Sample(uSampClamp, screenUV + distort);
        c = bg * i.col;
        c.a *= texel.a;
    }
    else
    {
        c = i.col * texel;
        if (uFxScroll.w != 0.0) c.a *= mask.a;
    }
    // FX alpha test: the game client uses alpha ref 1/255 for both sprite (PS 69973) and effect
    // mesh (PS 102666) draws, i.e. it only discards fully transparent texels. Particles keep
    // alphaTest = 0; mesh cards use the same 1/255 threshold (cb.params2[2] = 1.0).
    if (uFxParams2.x != 0.0)
    {
        float a8 = floor(clamp(c.a, 0.0, 1.0) * 255.0 + 0.5);
        if (a8 < uFxParams2.z) discard;
    }
    if (uFxParams.z != 0.0)
    {
        // Diffuse.fx effect mesh cards: facing normal from screen-space derivatives (D3D y-down
        // cross gives the same view-space normal as the GL -cross(dFdx, dFdy)).
        float3 n = normalize(cross(ddx(i.viewPos), ddy(i.viewPos)));
        float ndl = max(0.0, dot(n, normalize(uFxLightDir.xyz)));
        c.rgb *= (0.45 + 0.75 * ndl);
    }
    // Respect alpha for SRCCOLOR / subtractive blends where the hardware factor ignores it.
    if (uFxParams2.y != 0.0) c.rgb *= c.a;
    if (uFxParams.w != 0.0) c.rgb *= c.a;
    return c;
}
)HLSL";

bool compile_shader(const char* source, const char* entry, const char* target, ID3DBlob** out_blob,
                    std::string& error) {
    *out_blob = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, target,
                                  D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                  out_blob, &errors);
    if (FAILED(hr)) {
        error = std::string("D3DCompile(") + entry + ", " + target + ") failed";
        if (errors != nullptr && errors->GetBufferPointer() != nullptr) {
            error += ": ";
            error += static_cast<const char*>(errors->GetBufferPointer());
        } else {
            error += " (";
            error += hr_string("hr", hr);
            error += ")";
        }
        safe_release(errors);
        safe_release(*out_blob);
        return false;
    }
    safe_release(errors);
    return true;
}

struct CameraBasis {
    float cosX, sinX, cosY, sinY;
    float fx, fy, fz; // forward (camera looks along +Z in view space)
};

CameraBasis camera_basis(const Camera& c) {
    const float a = c.pitch * (kPi / 180.0f);
    const float b = c.yaw * (kPi / 180.0f);
    CameraBasis r{};
    r.cosX = std::cos(a);
    r.sinX = std::sin(a);
    r.cosY = std::cos(b);
    r.sinY = std::sin(b);
    r.fx = -r.sinY * r.cosX;
    r.fy = r.sinX;
    r.fz = r.cosY * r.cosX;
    return r;
}

} // namespace

// =================================================================================================
// Impl: owns every GPU object and the CPU scene copy.
// =================================================================================================
struct MeshRenderer::Impl {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    bool initialized = false;

    // Pipeline objects
    ID3D11VertexShader* mesh_vs = nullptr;
    ID3D11PixelShader* mesh_ps = nullptr;
    ID3D11VertexShader* grid_vs = nullptr;
    ID3D11PixelShader* grid_ps = nullptr;
    ID3D11InputLayout* mesh_layout = nullptr;
    ID3D11InputLayout* grid_layout = nullptr;
    ID3D11Buffer* frame_cb = nullptr;
    ID3D11Buffer* material_cb = nullptr;

    // Layered terrain pipeline objects (separate 40-byte vertex layout; MeshVertex unchanged).
    ID3D11VertexShader* terrain_vs = nullptr;
    ID3D11PixelShader* terrain_ps = nullptr;
    ID3D11InputLayout* terrain_layout = nullptr;
    ID3D11Buffer* terrain_cb = nullptr;
    ID3D11RasterizerState* rs_solid = nullptr;
    ID3D11RasterizerState* rs_wire = nullptr;
    ID3D11DepthStencilState* ds_write = nullptr;
    ID3D11DepthStencilState* ds_ro = nullptr;
    ID3D11BlendState* bs_opaque = nullptr;
    ID3D11BlendState* bs_alpha = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11Texture2D* white_tex = nullptr;
    ID3D11ShaderResourceView* white_srv = nullptr;

    // FX (particles / EFF mesh cards / decals) pipeline objects
    ID3D11VertexShader* fx_vs = nullptr;
    ID3D11PixelShader* fx_ps = nullptr;
    ID3D11VertexShader* game_sprite_vs = nullptr;
    ID3D11InputLayout* game_sprite_layout = nullptr;
    ID3D11InputLayout* fx_layout = nullptr;
    ID3D11Buffer* fx_cb = nullptr;
    ID3D11Buffer* fx_vb = nullptr;
    UINT fx_vb_capacity = 0; // in vertices
    ID3D11SamplerState* sampler_clamp = nullptr;
    std::unordered_map<std::uint32_t, ID3D11BlendState*> fx_blend_states; // D3D blend cache
    std::unordered_set<std::uint32_t> fx_blend_state_failures;
    std::vector<FxVertex> fx_scratch;
    std::vector<MeshVertex> game_card_scratch;

    // Game shader pack (resource\sharedeffect\dnshaders2.dat, SHD1): actual client FX shaders.
    ShaderPackProvider shader_pack_provider;
    pak::ShaderPack game_pack;
    bool game_pack_tried = false;
    bool game_shaders_ready = false;
    ID3D11VertexShader* game_vs_default = nullptr;
    ID3D11InputLayout* game_card_layout = nullptr;
    ID3D11Buffer* game_card_vb = nullptr;
    UINT game_card_vb_capacity = 0;
    ID3D11Buffer* game_card_cb = nullptr; // 2208-byte vs_default constant buffer
    ID3D11Buffer* game_ps_cb = nullptr;   // 1280-byte pixel constant buffer (largest FSH 1168)
    std::unordered_map<std::string, ID3D11VertexShader*> game_vs;
    std::unordered_map<std::string, ID3D11PixelShader*> game_ps;
    // Attached runtime (borrowed) + FX pass options/stats
    const EffectSystem* fx_system = nullptr;
    bool show_effects = true;
    FxRenderStats fx_stats{};

    // Offscreen target
    ID3D11Texture2D* color_tex = nullptr;
    ID3D11RenderTargetView* color_rtv = nullptr;
    ID3D11ShaderResourceView* color_srv = nullptr;
    ID3D11Texture2D* depth_tex = nullptr;
    ID3D11DepthStencilView* depth_dsv = nullptr;
    // Shader-resource copy of the already-rendered scene for fs_particle_bump refraction.
    ID3D11Texture2D* fx_backbuffer_tex = nullptr;
    ID3D11ShaderResourceView* fx_backbuffer_srv = nullptr;
    int width = 0;
    int height = 0;

    // Scene (CPU)
    bool has_scene = false;
    Msh* msh = nullptr; // owned copy
    Ani* ani = nullptr; // owned copy or null
    int anim_index = -1;
    bool ani_usable = false;
    int frame_count = 0;
    float frame = 0.0f;
    std::array<float, 3> bounds_min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> bounds_max{0.0f, 0.0f, 0.0f};
    std::array<float, 3> center{0.0f, 0.0f, 0.0f};
    float norm_scale = 1.0f;
    float raw_extent = 1.0f;
    std::array<float, 3> mesh_bounds_min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> mesh_bounds_max{0.0f, 0.0f, 0.0f};
    bool has_mesh_bounds = false;
    std::array<float, 3> terrain_bounds_min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> terrain_bounds_max{0.0f, 0.0f, 0.0f};
    bool has_terrain_bounds = false;
    TextureProvider provider; // valid only during set_scene()

    struct TexEntry {
        ID3D11Texture2D* tex = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
    };
    std::unordered_map<std::string, TexEntry> textures; // key: lowercased dds name
    int loaded_textures = 0;
    int missing_textures = 0;

    struct GpuTerrainBatch {
        ID3D11Buffer* vb = nullptr;
        ID3D11Buffer* ib = nullptr;
        UINT vertex_count = 0;
        UINT index_count = 0;
        std::array<ID3D11ShaderResourceView*, 4> srvs{nullptr, nullptr, nullptr, nullptr};
        float distances[4] = {500.0f, 500.0f, 500.0f, 500.0f};
        float rotations[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    };
    std::vector<GpuTerrainBatch> terrain_batches;
    std::unordered_map<std::string, TexEntry> terrain_textures; // terrain-owned DDS cache

    struct GpuMesh {
        int mesh_index = 0;
        int vertex_count = 0;
        int index_count = 0;
        ID3D11Buffer* vb = nullptr;
        ID3D11Buffer* ib = nullptr;
        ID3D11ShaderResourceView* srv = nullptr; // owned by textures map
        bool has_tex = false;
        int alpha_mode = 0; // 0 opaque, 1 alpha test, 2 blend
        int unlit_mode = 0; // 0 lit, 1 flat, 2 skybox
        int emissive = 0;
        float diffuse[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        float ambient[4] = {0.7f, 0.7f, 0.7f, 1.0f};
        // Present only for caller-owned dynamic meshes (set_dynamic_meshes); full VB shadow so
        // partial updates can be uploaded with D3D11_MAP_WRITE_DISCARD.
        std::optional<std::vector<MeshVertex>> cpu_vb;
    };
    std::vector<GpuMesh> meshes;

    ID3D11Buffer* grid_vb = nullptr;
    int grid_vertex_count = 0;

    std::vector<DeformedMesh> deformed;
    std::vector<MeshVertex> vertex_scratch;
    bool vertices_dirty = false;

    // Options
    std::array<float, 3> bg{0.2f, 0.2f, 0.2f}; // #333333
    bool show_grid = true;
    bool wireframe = false;
    std::string error;

    // --- Resource lifetime helpers -----------------------------------------------------------
    void release_target() {
        safe_release(color_rtv);
        safe_release(color_srv);
        safe_release(color_tex);
        safe_release(depth_dsv);
        safe_release(depth_tex);
        safe_release(fx_backbuffer_srv);
        safe_release(fx_backbuffer_tex);
        width = 0;
        height = 0;
    }

    void release_fx_pipeline() {
        for (auto& kv : fx_blend_states) safe_release(kv.second);
        fx_blend_states.clear();
        fx_blend_state_failures.clear();
        safe_release(fx_vb);
        fx_vb_capacity = 0;
        safe_release(fx_cb);
        safe_release(fx_layout);
        safe_release(fx_vs);
        safe_release(fx_ps);
        safe_release(game_sprite_layout);
        safe_release(game_sprite_vs);
        safe_release(sampler_clamp);
        release_game_shaders();
        fx_scratch.clear();
        fx_scratch.shrink_to_fit();
        game_card_scratch.clear();
        game_card_scratch.shrink_to_fit();
    }

    void release_game_shaders() {
        for (auto& kv : game_vs) safe_release(kv.second);
        for (auto& kv : game_ps) safe_release(kv.second);
        game_vs.clear();
        game_ps.clear();
        safe_release(game_vs_default);
        safe_release(game_card_layout);
        safe_release(game_card_vb);
        game_card_vb_capacity = 0;
        safe_release(game_card_cb);
        safe_release(game_ps_cb);
        game_shaders_ready = false;
    }

    static std::string lower_name(std::string_view s) {
        std::string out(s);
        for (char& c : out) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return out;
    }

    const pak::ShaderEntry* find_game_entry(std::string_view name) const {
        const std::string want = lower_name(name);
        for (const pak::ShaderEntry& e : game_pack.entries) {
            if (lower_name(e.name) == want) return &e;
        }
        return nullptr;
    }

    ID3D11VertexShader* get_game_vs(const std::string& name) {
        auto it = game_vs.find(name);
        if (it != game_vs.end()) return it->second;
        const pak::ShaderEntry* e = find_game_entry(name + ".bin");
        if (e == nullptr || !e->hasDxbc() || device == nullptr) return nullptr;
        ID3D11VertexShader* vs = nullptr;
        if (FAILED(device->CreateVertexShader(e->dxbc.data(), e->dxbc.size(), nullptr, &vs))) return nullptr;
        game_vs.emplace(name, vs);
        return vs;
    }

    ID3D11PixelShader* get_game_ps(const std::string& name) {
        auto it = game_ps.find(name);
        if (it != game_ps.end()) return it->second;
        const pak::ShaderEntry* e = find_game_entry(name + ".bin");
        if (e == nullptr || !e->hasDxbc() || device == nullptr) return nullptr;
        ID3D11PixelShader* ps = nullptr;
        if (FAILED(device->CreatePixelShader(e->dxbc.data(), e->dxbc.size(), nullptr, &ps))) return nullptr;
        game_ps.emplace(name, ps);
        return ps;
    }

    // Loads resource\sharedeffect\dnshaders2.dat (SHD1, 170 compiled game shaders) through the
    // provider and creates the vertex/pixel shaders used by the FX pass:
    //   EFF card shaders selected by SKN fx filename (IDA sub_140BA9B10 mapping):
    //     Flat.fx -> vs_default + fs_flat; FlatUVScroll.fx -> fs_flatuvscroll;
    //     DiffuseUVScroll*.fx -> fs_diffuseuvscroll[_rim|tiling...]; Particle.fx -> fs_particle
    //     (+ fs_particle_bump for bump refraction).
    void load_game_shaders() {
        if (game_pack_tried) return;
        game_pack_tried = true;
        game_shaders_ready = false;
        release_game_shaders();
        if (!shader_pack_provider || device == nullptr) return;
        std::vector<std::uint8_t> bytes = shader_pack_provider("resource\\sharedeffect\\dnshaders2.dat");
        if (bytes.empty()) bytes = shader_pack_provider("dnshaders2.dat");
        if (bytes.empty()) return;
        std::string err;
        if (!pak::parseShaderPack(std::span<const std::uint8_t>(bytes.data(), bytes.size()), game_pack, &err)) {
            game_pack.entries.clear();
            return;
        }
        if (const pak::ShaderEntry* vsdef = find_game_entry("vs_default.bin");
            vsdef != nullptr && vsdef->hasDxbc()) {
            if (SUCCEEDED(device->CreateVertexShader(vsdef->dxbc.data(), vsdef->dxbc.size(), nullptr, &game_vs_default))) {
                const D3D11_INPUT_ELEMENT_DESC elems[] = {
                    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
                };
                if (FAILED(device->CreateInputLayout(elems, 5, vsdef->dxbc.data(), vsdef->dxbc.size(),
                                                     &game_card_layout))) {
                    safe_release(game_vs_default);
                    safe_release(game_card_layout);
                }
            }
        }
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.ByteWidth = 2208;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &game_card_cb))) safe_release(game_card_cb);
        bd.ByteWidth = 1280;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &game_ps_cb))) safe_release(game_ps_cb);
        if (game_ps_cb != nullptr) {
            std::vector<float> init(1280u / 4u, 0.0f);
            init[0] = 1.0f / 255.0f;
            context->UpdateSubresource(game_ps_cb, 0, nullptr, init.data(), 0, 0);
        }
        // Pre-create the pixel shaders that the FX pass can select.
        static const char* const kFxPsNames[] = {
            "fs_particle", "fs_particle_bump", "fs_flat", "fs_flatuvscroll", "fs_flatuvscrollturbulence",
            "fs_diffuseuvscroll", "fs_diffuseuvscroll_rim", "fs_diffuseuvscrolltiling",
            "fs_diffuseuvscrolltiling_rim", "fs_diffuseemissiveuvscroll", "fs_decal", "fs_decal_pointlight",
        };
        bool any = false;
        for (const char* n : kFxPsNames) {
            if (get_game_ps(n) != nullptr) any = true;
        }
        game_shaders_ready = any;
    }

    void release_textures() {
        for (auto& kv : textures) {
            safe_release(kv.second.srv);
            safe_release(kv.second.tex);
        }
        textures.clear();
        loaded_textures = 0;
        missing_textures = 0;
    }

    void release_terrain() {
        for (GpuTerrainBatch& b : terrain_batches) {
            safe_release(b.vb);
            safe_release(b.ib);
        }
        terrain_batches.clear();
        for (auto& kv : terrain_textures) {
            safe_release(kv.second.srv);
            safe_release(kv.second.tex);
        }
        terrain_textures.clear();
        has_terrain_bounds = false;
        terrain_bounds_min = {0.0f, 0.0f, 0.0f};
        terrain_bounds_max = {0.0f, 0.0f, 0.0f};
    }

    void release_terrain_pipeline() {
        release_terrain();
        safe_release(terrain_layout);
        safe_release(terrain_vs);
        safe_release(terrain_ps);
        safe_release(terrain_cb);
    }

    // Recomputes center / raw_extent / norm_scale from the mesh scene bounds (if any) unioned
    // with the terrain bounds (if any).
    void recompute_bounds() {
        bool any = false;
        float mn[3] = {0.0f, 0.0f, 0.0f};
        float mx[3] = {0.0f, 0.0f, 0.0f};
        const auto include = [&](const std::array<float, 3>& lo, const std::array<float, 3>& hi) {
            if (!any) {
                for (int i = 0; i < 3; ++i) {
                    mn[i] = lo[static_cast<std::size_t>(i)];
                    mx[i] = hi[static_cast<std::size_t>(i)];
                }
                any = true;
            } else {
                for (int i = 0; i < 3; ++i) {
                    mn[i] = std::min(mn[i], lo[static_cast<std::size_t>(i)]);
                    mx[i] = std::max(mx[i], hi[static_cast<std::size_t>(i)]);
                }
            }
        };
        if (has_mesh_bounds) include(mesh_bounds_min, mesh_bounds_max);
        if (has_terrain_bounds) include(terrain_bounds_min, terrain_bounds_max);
        if (!any) {
            bounds_min = {0.0f, 0.0f, 0.0f};
            bounds_max = {0.0f, 0.0f, 0.0f};
            center = {0.0f, 0.0f, 0.0f};
            raw_extent = 1.0f;
            norm_scale = 1.0f;
            return;
        }
        bounds_min = {mn[0], mn[1], mn[2]};
        bounds_max = {mx[0], mx[1], mx[2]};
        center = {(mn[0] + mx[0]) * 0.5f, (mn[1] + mx[1]) * 0.5f, (mn[2] + mx[2]) * 0.5f};
        raw_extent = std::max({1e-3f, mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]});
        norm_scale = kNormalizedExtent / raw_extent;
    }

    void release_scene() {
        release_terrain();
        for (GpuMesh& g : meshes) {
            g.cpu_vb.reset();
            safe_release(g.vb);
            safe_release(g.ib);
        }
        meshes.clear();
        release_textures();
        safe_release(grid_vb);
        grid_vertex_count = 0;
        delete msh;
        msh = nullptr;
        delete ani;
        ani = nullptr;
        ani_usable = false;
        anim_index = -1;
        frame_count = 0;
        frame = 0.0f;
        has_scene = false;
        has_mesh_bounds = false;
        deformed.clear();
        vertex_scratch.clear();
        vertices_dirty = false;
        provider = nullptr;
    }

    void release_all() {
        release_scene();
        release_target();
        safe_release(mesh_vs);
        safe_release(mesh_ps);
        safe_release(grid_vs);
        safe_release(grid_ps);
        safe_release(mesh_layout);
        safe_release(grid_layout);
        safe_release(frame_cb);
        safe_release(material_cb);
        release_terrain_pipeline();
        safe_release(rs_solid);
        safe_release(rs_wire);
        safe_release(ds_write);
        safe_release(ds_ro);
        safe_release(bs_opaque);
        safe_release(bs_alpha);
        safe_release(sampler);
        safe_release(white_srv);
        safe_release(white_tex);
        release_fx_pipeline();
        fx_stats = FxRenderStats{};
        device = nullptr;
        context = nullptr;
        initialized = false;
    }

    bool create_target(int w, int h) {
        D3D11_TEXTURE2D_DESC cd{};
        cd.Width = static_cast<UINT>(w);
        cd.Height = static_cast<UINT>(h);
        cd.MipLevels = 1;
        cd.ArraySize = 1;
        cd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        cd.SampleDesc.Count = 1;
        cd.Usage = D3D11_USAGE_DEFAULT;
        cd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = device->CreateTexture2D(&cd, nullptr, &color_tex);
        if (FAILED(hr)) {
            error = hr_string("CreateTexture2D(color)", hr);
            release_target();
            return false;
        }
        hr = device->CreateRenderTargetView(color_tex, nullptr, &color_rtv);
        if (FAILED(hr)) {
            error = hr_string("CreateRenderTargetView", hr);
            release_target();
            return false;
        }
        hr = device->CreateShaderResourceView(color_tex, nullptr, &color_srv);
        if (FAILED(hr)) {
            error = hr_string("CreateShaderResourceView(color)", hr);
            release_target();
            return false;
        }

        D3D11_TEXTURE2D_DESC dd{};
        dd.Width = static_cast<UINT>(w);
        dd.Height = static_cast<UINT>(h);
        dd.MipLevels = 1;
        dd.ArraySize = 1;
        dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dd.SampleDesc.Count = 1;
        dd.Usage = D3D11_USAGE_DEFAULT;
        dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        hr = device->CreateTexture2D(&dd, nullptr, &depth_tex);
        if (FAILED(hr)) {
            error = hr_string("CreateTexture2D(depth)", hr);
            release_target();
            return false;
        }
        hr = device->CreateDepthStencilView(depth_tex, nullptr, &depth_dsv);
        if (FAILED(hr)) {
            error = hr_string("CreateDepthStencilView", hr);
            release_target();
            return false;
        }

        // Shader-resource copy of the color target for bump-particle refraction.
        D3D11_TEXTURE2D_DESC bd = cd;
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        hr = device->CreateTexture2D(&bd, nullptr, &fx_backbuffer_tex);
        if (FAILED(hr)) {
            error = hr_string("CreateTexture2D(fx backbuffer)", hr);
            release_target();
            return false;
        }
        hr = device->CreateShaderResourceView(fx_backbuffer_tex, nullptr, &fx_backbuffer_srv);
        if (FAILED(hr)) {
            error = hr_string("CreateShaderResourceView(fx backbuffer)", hr);
            release_target();
            return false;
        }
        width = w;
        height = h;
        return true;
    }

    bool create_texture_from_dds(const std::vector<std::uint8_t>& bytes, ID3D11Texture2D** out_tex,
                                 ID3D11ShaderResourceView** out_srv, bool premultiply_alpha = false) {
        *out_tex = nullptr;
        *out_srv = nullptr;

        DdsDecodeOptions opts;
        opts.mip_mode = DdsMipMode::All;
        opts.compute_average = false;
        DdsDecodeResult res = decode_dds(bytes, opts);
        if (!res.ok()) {
            opts.mip_mode = DdsMipMode::FirstOnly;
            res = decode_dds(bytes, opts);
        }
        if (!res.ok() || !res.image.has_value()) return false;
        const DdsImage& img = *res.image;
        if (img.mips.empty() || img.width == 0 || img.height == 0) return false;
        if (img.mips.size() > 16u) return false; // D3D11 max mips for <= 8192 is 14

        // Optional premultiplied-alpha variant (RGB *= A), used for FX batches whose blend
        // source factor ignores alpha (ONE / SRC_COLOR) so the game fs_particle shader
        // (tex * vColor) still produces an alpha-masked image.
        std::vector<std::vector<std::uint8_t>> premul_mips;
        if (premultiply_alpha) {
            premul_mips.resize(img.mips.size());
            for (std::size_t mi = 0; mi < img.mips.size(); ++mi) {
                const DdsMipLevel& level = img.mips[mi];
                if (level.width == 0 || level.height == 0 ||
                    level.rgba.size() < static_cast<std::size_t>(level.width) * level.height * 4u) {
                    return false;
                }
                premul_mips[mi] = level.rgba;
                std::uint8_t* p = premul_mips[mi].data();
                const std::size_t px = static_cast<std::size_t>(level.width) * level.height;
                for (std::size_t i = 0; i < px; ++i) {
                    const unsigned a = p[i * 4u + 3u];
                    p[i * 4u + 0u] = static_cast<std::uint8_t>((p[i * 4u + 0u] * a + 127u) / 255u);
                    p[i * 4u + 1u] = static_cast<std::uint8_t>((p[i * 4u + 1u] * a + 127u) / 255u);
                    p[i * 4u + 2u] = static_cast<std::uint8_t>((p[i * 4u + 2u] * a + 127u) / 255u);
                }
            }
        }

        std::vector<D3D11_SUBRESOURCE_DATA> subs;
        subs.reserve(img.mips.size());
        for (std::size_t mi = 0; mi < img.mips.size(); ++mi) {
            const DdsMipLevel& level = img.mips[mi];
            if (level.width == 0 || level.height == 0 ||
                level.rgba.size() < static_cast<std::size_t>(level.width) * level.height * 4u) {
                return false;
            }
            D3D11_SUBRESOURCE_DATA sd{};
            sd.pSysMem = premultiply_alpha ? premul_mips[mi].data() : level.rgba.data();
            sd.SysMemPitch = level.width * 4u;
            subs.push_back(sd);
        }

        D3D11_TEXTURE2D_DESC td{};
        td.Width = img.mips[0].width;
        td.Height = img.mips[0].height;
        td.MipLevels = static_cast<UINT>(subs.size());
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D* tex = nullptr;
        HRESULT hr = device->CreateTexture2D(&td, subs.data(), &tex);
        if (FAILED(hr)) return false;

        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = td.Format;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MostDetailedMip = 0;
        srvd.Texture2D.MipLevels = td.MipLevels;
        ID3D11ShaderResourceView* srv = nullptr;
        hr = device->CreateShaderResourceView(tex, &srvd, &srv);
        if (FAILED(hr)) {
            tex->Release();
            return false;
        }
        *out_tex = tex;
        *out_srv = srv;
        return true;
    }

    ID3D11ShaderResourceView* resolve_texture(const std::string& name) {
        const std::string trimmed = trim_ascii(name);
        const std::string key = lower_ascii(trimmed);
        auto it = textures.find(key);
        if (it != textures.end()) return it->second.srv;

        TexEntry entry{};
        std::vector<std::uint8_t> bytes;
        if (provider) {
            try {
                bytes = provider(trimmed);
            } catch (...) {
                bytes.clear();
            }
        }
        if (!bytes.empty() && create_texture_from_dds(bytes, &entry.tex, &entry.srv)) {
            ++loaded_textures;
        } else {
            entry.tex = nullptr;
            entry.srv = nullptr;
            ++missing_textures;
        }
        auto inserted = textures.emplace(key, entry);
        return inserted.first->second.srv;
    }

    // Terrain layer texture: uploaded through the terrain's provider into the terrain-owned
    // texture cache (released by clear_terrain()/set_terrain()/release_scene()). Missing or empty
    // names return null; the caller substitutes white_srv.
    ID3D11ShaderResourceView* resolve_terrain_texture(const std::string& name, const TextureProvider& prov) {
        const std::string trimmed = trim_ascii(name);
        if (trimmed.empty()) return nullptr;
        const std::string key = lower_ascii(trimmed);
        auto it = terrain_textures.find(key);
        if (it != terrain_textures.end()) return it->second.srv;
        TexEntry entry{};
        std::vector<std::uint8_t> bytes;
        if (prov) {
            try {
                bytes = prov(trimmed);
            } catch (...) {
                bytes.clear();
            }
        }
        if (!bytes.empty() && create_texture_from_dds(bytes, &entry.tex, &entry.srv)) {
            const std::string dbgName = std::string("Terrain:") + trimmed;
            const UINT dbgLen = static_cast<UINT>(std::min<std::size_t>(dbgName.size(), 200));
            entry.tex->SetPrivateData(WKPDID_D3DDebugObjectName, dbgLen, dbgName.c_str());
            entry.srv->SetPrivateData(WKPDID_D3DDebugObjectName, dbgLen, dbgName.c_str());
        } else {
            entry.tex = nullptr;
            entry.srv = nullptr;
        }
        auto inserted = terrain_textures.emplace(key, entry);
        return inserted.first->second.srv;
    }

    // FX texture: decoded once from the EffectSystem's provider cache (EffectSystem::texture_bytes)
    // and shared with the scene texture map (keyed by lowercased name).
    ID3D11ShaderResourceView* resolve_fx_texture(const EffectSystem& fx, const std::string& name,
                                                 bool premultiply_alpha = false) {
        const std::string trimmed = trim_ascii(name);
        std::string key = lower_ascii(trimmed);
        if (premultiply_alpha) key += "|premul";
        auto it = textures.find(key);
        if (it != textures.end() && it->second.srv != nullptr) return it->second.srv;
        const std::vector<std::uint8_t>& bytes = fx.texture_bytes(trimmed);
        TexEntry entry{};
        if (!bytes.empty() && create_texture_from_dds(bytes, &entry.tex, &entry.srv, premultiply_alpha)) {
            ++loaded_textures;
            // RenderDoc / PIX debug names so captures show which asset each FX draw samples.
            const std::string dbgName = std::string("FX:") + trimmed + (premultiply_alpha ? " (premul)" : "");
            const UINT dbgLen = static_cast<UINT>(std::min<std::size_t>(dbgName.size(), 200));
            entry.tex->SetPrivateData(WKPDID_D3DDebugObjectName, dbgLen, dbgName.c_str());
            entry.srv->SetPrivateData(WKPDID_D3DDebugObjectName, dbgLen, dbgName.c_str());
        } else {
            entry.tex = nullptr;
            entry.srv = nullptr;
            if (it == textures.end()) ++missing_textures;
        }
        if (it != textures.end()) {
            safe_release(it->second.srv);
            safe_release(it->second.tex);
            it->second = entry;
            return entry.srv;
        }
        textures.emplace(key, entry);
        return entry.srv;
    }

    static std::uint32_t fx_blend_key(int op, int src, int dst) {
        return (static_cast<std::uint32_t>(op) & 7u) | ((static_cast<std::uint32_t>(src) & 15u) << 3) |
               ((static_cast<std::uint32_t>(dst) & 15u) << 7);
    }

    // Cached D3D11 blend state for FX batches: alpha channel stays unchanged (ZERO, ONE) so the
    // offscreen target alpha remains 1 for ImGui, mirroring glBlendFuncSeparate(..., 0, 1).
    ID3D11BlendState* get_fx_blend(int op, int src, int dst) {
        const std::uint32_t key = fx_blend_key(op, src, dst);
        auto it = fx_blend_states.find(key);
        if (it != fx_blend_states.end()) return it->second;
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = fx_blend_factor(src);
        bd.RenderTarget[0].DestBlend = fx_blend_factor(dst);
        bd.RenderTarget[0].BlendOp = fx_blend_op(op);
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11BlendState* state = nullptr;
        const HRESULT hr = device->CreateBlendState(&bd, &state);
        if (FAILED(hr) || state == nullptr) {
            // Fallback: plain alpha blend (ONE / INV_SRC_ALPHA, alpha preserved) so the batch
            // still draws; the failure is reported through fx_stats().blend_state_failures.
            state = nullptr;
            D3D11_BLEND_DESC fb{};
            fb.RenderTarget[0].BlendEnable = TRUE;
            fb.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
            fb.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            fb.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            fb.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
            fb.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
            fb.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            fb.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            device->CreateBlendState(&fb, &state);
            fx_blend_state_failures.insert(key);
        }
        fx_blend_states.emplace(key, state);
        return state;
    }

    struct FxBatch {
        UINT first_vertex = 0;
        UINT vertex_count = 0;
        ID3D11ShaderResourceView* srv = nullptr;
        int blend_op = 0;
        int src_blend = 4;
        int dst_blend = 5;
        float depth = 0.0f;
        bool particle = false;     // false = EFF mesh card, true = particle/decal sprite
        bool bump = false;
        bool lit = false;
        bool premultiply = false;
        bool alpha_modulate = false;
        bool alpha_test = false;
        bool wrap_clamp = true;    // true = CLAMP sampler, false = WRAP sampler
        bool ground = false;
        // DiffuseUVScroll* EFF mesh card: optional mask SRV + UV scroll speed.
        ID3D11ShaderResourceView* mask_srv = nullptr;
        float scroll_u = 0.0f;
        float scroll_v = 0.0f;
        bool scroll_mask = false;
        // Game SHD1 shader path (dnshaders2.dat): actual client compiled shaders.
        bool game = false;           // use game PS; game_card selects vs_default+card VB
        bool game_card = false;
        std::string game_ps;         // fs_particle / fs_flat / fs_diffuseuvscroll / ...
        float col[4] = {1.0f, 1.0f, 1.0f, 1.0f}; // card g_MaterialAmbient / decal color
    };

    // Builds FX batches from the EffectSystem snapshot (raw model space), sorts them like the
    // client (non-bump mesh cards -> non-bump particles, each far->near, then bump particles) and
    // draws them with per-batch D3D blend/alpha flags into the bound offscreen target.
    void draw_fx(ID3D11DeviceContext* ctx, const CameraBasis& b, float ex, float ey, float ez,
                 float focal, float w, float h) {
        fx_stats = FxRenderStats{};
        if (fx_system == nullptr || !show_effects || fx_vs == nullptr || fx_ps == nullptr) return;
        if (!game_pack_tried && shader_pack_provider) load_game_shaders();
        const FxFrame& frame = fx_system->frame();
        if (frame.sprites.empty() && frame.meshes.empty()) return;
        std::vector<MeshVertex>& cardVerts = game_card_scratch;
        cardVerts.clear();

        const float cosX = b.cosX, sinX = b.sinX, cosY = b.cosY, sinY = b.sinY;
        // Camera axes in raw model units (after turntable rotation), same as drawEffects.
        const float rx = cosY, ry = 0.0f, rz = sinY;
        const float ux = sinY * sinX, uy = cosX, uz = -cosY * sinX;
        const float nx = -sinY * cosX, ny = sinX, nz = cosY * cosX;

        const auto view_depth = [&](float x, float y, float z) {
            const float px = (x - center[0]) * norm_scale - ex;
            const float py = (y - center[1]) * norm_scale - ey;
            const float pz = (z - center[2]) * norm_scale - ez;
            const float z1 = -px * sinY + pz * cosY;
            return py * sinX + z1 * cosX;
        };
        const float halfW = std::max(1.0f, w * 0.5f);
        const float halfH = std::max(1.0f, h * 0.5f);
        // CPU equivalent of the built-in FX VS projection, producing NDC for vs_default with
        // identity u_model/u_modelView/u_proj (clip = NDC, w = 1).
        const auto project_ndc = [&](float x, float y, float z, float& outX, float& outY, float& outZ) {
            const float px = (x - center[0]) * norm_scale - ex;
            const float py = (y - center[1]) * norm_scale - ey;
            const float pz = (z - center[2]) * norm_scale - ez;
            const float x1 = px * cosY + pz * sinY;
            const float z1 = -px * sinY + pz * cosY;
            const float y2 = py * cosX - z1 * sinX;
            const float z2 = py * sinX + z1 * cosX;
            const float invw = 1.0f / std::max(z2, 1e-4f);
            outX = x1 * focal * invw / halfW;
            outY = y2 * focal * invw / halfH;
            outZ = std::min((z2 - 1.0f) / 99999.0f, 1.0f);
        };

        std::vector<FxBatch> batches;
        batches.reserve(frame.sprites.size() + frame.meshes.size());
        std::vector<FxVertex>& verts = fx_scratch;
        verts.clear();
        const auto push_vert = [&](float x, float y, float z, float u, float v, float r, float g, float bl,
                                   float a) {
            FxVertex vx;
            vx.pos[0] = x;
            vx.pos[1] = y;
            vx.pos[2] = z;
            vx.uv[0] = u;
            vx.uv[1] = v;
            vx.col[0] = r;
            vx.col[1] = g;
            vx.col[2] = bl;
            vx.col[3] = a;
            verts.push_back(vx);
        };

        for (const FxSprite& s : frame.sprites) {
            if (s.size <= 0.0f) continue;
            bool game_sprite = false;
            bool premul = false;
            ID3D11ShaderResourceView* srv = nullptr;
            const char* game_sprite_ps = s.bump ? "fs_particle_bump" : "fs_particle";
            if (game_shaders_ready && !s.ground && get_game_ps(game_sprite_ps) != nullptr) {
                // Game fs_particle/fs_particle_bump = texel * vertexColor (no alpha multiply).
                // For blends whose source factor ignores alpha (ONE / SRC_COLOR) upload a
                // premultiplied texture and premultiply vertex RGB by vertex alpha, preserving
                // the alpha-masked result (RenderDoc EID 179, eye_zun_t_fire06_gray).
                premul = (s.src_blend == 1 || s.src_blend == 2);
                srv = resolve_fx_texture(*fx_system, s.tex_name, premul);
                if (srv != nullptr) game_sprite = true;
            }
            if (!game_sprite) {
                srv = resolve_fx_texture(*fx_system, s.tex_name);
            }
            if (srv == nullptr) {
                ++fx_stats.skipped_missing_textures;
                continue;
            }
            const float vr = (game_sprite && premul) ? s.r * s.a : s.r;
            const float vg = (game_sprite && premul) ? s.g * s.a : s.g;
            const float vb = (game_sprite && premul) ? s.b * s.a : s.b;
            const float va = s.a;
            const float cs = std::cos(s.rot), sn = std::sin(s.rot);
            float brx, bry, brz, bux, buy, buz;
            if (s.y_billboard) {
                brx = cosY; bry = 0.0f; brz = sinY;
                bux = 0.0f; buy = 1.0f; buz = 0.0f;
            } else {
                brx = rx; bry = ry; brz = rz;
                bux = ux; buy = uy; buz = uz;
            }
            if (s.ground) { // horizontal XZ ground decal (normal +Y)
                brx = 1.0f; bry = 0.0f; brz = 0.0f;
                bux = 0.0f; buy = 0.0f; buz = 1.0f;
            }
            const float half = s.size * 0.5f;
            const float axx = (brx * cs + bux * sn) * half;
            const float axy = (bry * cs + buy * sn) * half;
            const float axz = (brz * cs + buz * sn) * half;
            const float ayx = (-brx * sn + bux * cs) * half;
            const float ayy = (-bry * sn + buy * cs) * half;
            const float ayz = (-brz * sn + buz * cs) * half;
            const float x0 = s.x - axx - ayx, y0 = s.y - axy - ayy, z0 = s.z - axz - ayz;
            const float x1 = s.x + axx - ayx, y1 = s.y + axy - ayy, z1 = s.z + axz - ayz;
            const float x2 = s.x - axx + ayx, y2 = s.y - axy + ayy, z2 = s.z - axz + ayz;
            const float x3 = s.x + axx + ayx, y3 = s.y + axy + ayy, z3 = s.z + axz + ayz;
            FxBatch batch;
            batch.first_vertex = static_cast<UINT>(verts.size());
            batch.vertex_count = 6;
            // c0/c2 = bottom edge (v=1), c1/c3 = top edge (v=0) matching Particle.fx UV table.
            push_vert(x0, y0, z0, 0.0f, 1.0f, vr, vg, vb, va);
            push_vert(x1, y1, z1, 1.0f, 1.0f, vr, vg, vb, va);
            push_vert(x2, y2, z2, 0.0f, 0.0f, vr, vg, vb, va);
            push_vert(x2, y2, z2, 0.0f, 0.0f, vr, vg, vb, va);
            push_vert(x1, y1, z1, 1.0f, 1.0f, vr, vg, vb, va);
            push_vert(x3, y3, z3, 1.0f, 0.0f, vr, vg, vb, va);
            batch.srv = srv;
            batch.blend_op = s.blend_op;
            batch.src_blend = s.src_blend;
            batch.dst_blend = s.dst_blend;
            batch.game = game_sprite;
            batch.game_card = false;
            if (game_sprite) batch.game_ps = game_sprite_ps;
            batch.alpha_modulate = !game_sprite && (s.src_blend == 1 || s.src_blend == 2);
            batch.wrap_clamp = true;
            batch.bump = s.bump;
            batch.particle = true;
            batch.alpha_test = false; // particles: D3DRS_ALPHATESTENABLE = FALSE
            batch.lit = false;
            batch.premultiply = false;
            batch.ground = s.ground;
            batch.depth = view_depth(s.x, s.y, s.z);
            batches.push_back(batch);
        }

        for (const FxMeshDraw& d : frame.meshes) {
            if (!d.subs) continue;
            const float dcs = std::cos(d.roll), dsn = std::sin(d.roll);
            for (const FxSubMesh& sm : *d.subs) {
                const std::size_t nv = sm.pos.size() / 3u;
                if (nv == 0 || sm.uv.size() < nv * 2u) continue;
                ID3D11ShaderResourceView* srv = resolve_fx_texture(*fx_system, sm.tex_name);
                if (srv == nullptr) {
                    ++fx_stats.skipped_missing_textures;
                    continue;
                }
                const float cr = d.r * sm.dr, cg = d.g * sm.dg, cb = d.b * sm.db, ca = d.a * sm.da;
                const std::string fx_low = lower_ascii(sm.fx_name);
                // Select the client pixel shader for this SKN material (IDA sub_140BA9B10
                // maps Flat.fx -> fs_flat, FlatUVScroll.fx -> fs_flatuvscroll,
                // DiffuseUVScroll[.Tiling].fx -> fs_diffuseuvscroll[tiling]; cards use
                // vs_default). Unsupported variants keep the built-in fallback shader.
                std::string game_ps_name;
                if (game_shaders_ready && game_vs_default != nullptr && game_card_layout != nullptr &&
                    game_card_cb != nullptr && game_ps_cb != nullptr) {
                    if (fx_low.find("flatuvscrollturbulence") != std::string::npos) {
                        game_ps_name.clear();
                    } else if (fx_low.find("flatuvscroll") != std::string::npos) {
                        game_ps_name = "fs_flatuvscroll";
                    } else if (fx_low.find("diffuseemissiveuvscroll") != std::string::npos) {
                        game_ps_name.clear();
                    } else if (fx_low.find("diffuseuvscroll") != std::string::npos) {
                        const bool tiling = fx_low.find("tiling") != std::string::npos;
                        const bool rim = fx_low.find("rim") != std::string::npos;
                        if (!rim) game_ps_name = tiling ? "fs_diffuseuvscrolltiling" : "fs_diffuseuvscroll";
                    } else {
                        game_ps_name = "fs_flat";
                    }
                    if (!game_ps_name.empty() && get_game_ps(game_ps_name) == nullptr) game_ps_name.clear();
                }
                const bool use_game_card = !game_ps_name.empty();
                FxBatch batch;
                batch.first_vertex = static_cast<UINT>(use_game_card ? cardVerts.size() : verts.size());
                batch.vertex_count = static_cast<UINT>(nv);
                float sx_dep = 0.0f, sy_dep = 0.0f, sz_dep = 0.0f;
                for (std::size_t i = 0; i < nv; ++i) {
                    const float lx = sm.pos[i * 3 + 0], ly = sm.pos[i * 3 + 1], lz = sm.pos[i * 3 + 2];
                    float wx, wy, wz;
                    if (d.billboard) {
                        const float bx = lx * d.sx, by = ly * d.sy, bz = lz * d.sz;
                        const float qx = bx * dcs - by * dsn;
                        const float qy = bx * dsn + by * dcs;
                        wx = d.tx + rx * qx + ux * qy + nx * bz;
                        wy = d.ty + ry * qx + uy * qy + ny * bz;
                        wz = d.tz + rz * qx + uz * qy + nz * bz;
                    } else {
                        const std::array<float, 9>& bm = d.basis;
                        wx = bm[0] * lx + bm[1] * ly + bm[2] * lz + d.tx;
                        wy = bm[3] * lx + bm[4] * ly + bm[5] * lz + d.ty;
                        wz = bm[6] * lx + bm[7] * ly + bm[8] * lz + d.tz;
                    }
                    if (use_game_card) {
                        MeshVertex cv{};
                        project_ndc(wx, wy, wz, cv.pos[0], cv.pos[1], cv.pos[2]);
                        cv.nrm[0] = 0.0f; cv.nrm[1] = 1.0f; cv.nrm[2] = 0.0f;
                        cv.uv[0] = sm.uv[i * 2 + 0];
                        cv.uv[1] = sm.uv[i * 2 + 1];
                        cardVerts.push_back(cv);
                    } else {
                        push_vert(wx, wy, wz, sm.uv[i * 2 + 0], sm.uv[i * 2 + 1], cr, cg, cb, ca);
                    }
                    sx_dep += wx;
                    sy_dep += wy;
                    sz_dep += wz;
                }
                batch.srv = srv;
                batch.blend_op = d.blend_op;
                batch.src_blend = d.src_blend;
                batch.dst_blend = d.dst_blend;
                batch.wrap_clamp = d.tiling_mode; // reference: tilingMode ? CLAMP : REPEAT
                batch.scroll_mask = sm.scroll_mask || fx_low.find("flatuvscroll") != std::string::npos;
                batch.scroll_u = sm.scroll_u;
                batch.scroll_v = sm.scroll_v;
                if (batch.scroll_mask && !sm.mask_tex_name.empty()) {
                    batch.mask_srv = resolve_fx_texture(*fx_system, sm.mask_tex_name);
                }
                if (use_game_card) {
                    batch.game = true;
                    batch.game_card = true;
                    batch.game_ps = game_ps_name;
                    batch.col[0] = cr; batch.col[1] = cg; batch.col[2] = cb; batch.col[3] = ca;
                    batch.lit = false;
                    batch.alpha_test = true;
                    batch.premultiply = false;
                    batch.alpha_modulate = false;
                } else {
                    batch.lit = sm.lit;
                    batch.alpha_test = true; // EFF mesh cards: game alpha ref is 1/255 (see FX shader)
                    batch.premultiply = (d.blend_op == 0 && d.src_blend == 1 && d.dst_blend == 5);
                    // Game PS 102666/102994 output tex * elementColor directly (no rgb *= alpha):
                    // SRC_COLOR blends rely on the full RGB while the element alpha only drives the
                    // destination factor (e.g. jw_icewave_big_g_03 elem0 src=SRCCOLOR dst=SRCALPHA
                    // with alpha 0.002..0.005; multiplying rgb by alpha turned the ring black).
                    batch.alpha_modulate = false;
                }
                batch.depth = view_depth(sx_dep / static_cast<float>(nv), sy_dep / static_cast<float>(nv),
                                         sz_dep / static_cast<float>(nv));
                batches.push_back(batch);
            }
        }
        if (batches.empty()) return;
        // EtRenderStack PASS_ALPHA: non-bump before bump, mesh cards before particles, far -> near
        // (stable sort).
        std::stable_sort(batches.begin(), batches.end(), [](const FxBatch& p, const FxBatch& q) {
            if (p.bump != q.bump) return !p.bump;
            if (p.particle != q.particle) return !p.particle;
            return p.depth > q.depth;
        });

        const UINT total_verts = static_cast<UINT>(verts.size());
        const UINT total_cards = static_cast<UINT>(cardVerts.size());
        if (total_verts == 0 && total_cards == 0) return;
        if (total_verts > 0) {
            if (fx_vb == nullptr || fx_vb_capacity < total_verts) {
                safe_release(fx_vb);
                const UINT cap = std::max<UINT>(total_verts, fx_vb_capacity ? fx_vb_capacity * 2u : 4096u);
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = cap * sizeof(FxVertex);
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                const HRESULT hr = device->CreateBuffer(&bd, nullptr, &fx_vb);
                if (FAILED(hr)) {
                    fx_vb = nullptr;
                    fx_vb_capacity = 0;
                    error = hr_string("CreateBuffer(fx vertex)", hr);
                    return;
                }
                fx_vb_capacity = cap;
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            HRESULT hr = context->Map(fx_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
            if (FAILED(hr) || mapped.pData == nullptr) {
                error = hr_string("Map(fx vertex buffer)", hr);
                return;
            }
            std::memcpy(mapped.pData, verts.data(), verts.size() * sizeof(FxVertex));
            context->Unmap(fx_vb, 0);
        }
        if (total_cards > 0) {
            if (game_card_vb == nullptr || game_card_vb_capacity < total_cards) {
                safe_release(game_card_vb);
                const UINT cap = std::max<UINT>(total_cards, game_card_vb_capacity ? game_card_vb_capacity * 2u : 1024u);
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = cap * sizeof(MeshVertex);
                bd.Usage = D3D11_USAGE_DYNAMIC;
                bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                const HRESULT hr = device->CreateBuffer(&bd, nullptr, &game_card_vb);
                if (FAILED(hr)) {
                    safe_release(game_card_vb);
                    game_card_vb_capacity = 0;
                    error = hr_string("CreateBuffer(game card vb)", hr);
                    return;
                }
                game_card_vb_capacity = cap;
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            HRESULT hr = context->Map(game_card_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
            if (FAILED(hr) || mapped.pData == nullptr) {
                error = hr_string("Map(game card vb)", hr);
                return;
            }
            std::memcpy(mapped.pData, cardVerts.data(), cardVerts.size() * sizeof(MeshVertex));
            context->Unmap(game_card_vb, 0);
        }

        // vs_default constant buffer: identity u_proj / u_model / u_modelView (vertices are
        // already in NDC); u_FogFactor makes the vertex fog factor 1 so the game card shaders
        // output their lit/textured color without fog blending.
        bool have_game_cards = false;
        for (const FxBatch& b : batches) {
            if (b.game_card) { have_game_cards = true; break; }
        }
        if (have_game_cards && game_card_cb != nullptr) {
            std::vector<float> cbuf(2208u / 4u, 0.0f);
            auto set_identity = [&](int row) {
                cbuf[static_cast<std::size_t>(row * 4 + 0)] = 1.0f;
                cbuf[static_cast<std::size_t>(row * 4 + 5)] = 1.0f;
                cbuf[static_cast<std::size_t>(row * 4 + 10)] = 1.0f;
                cbuf[static_cast<std::size_t>(row * 4 + 15)] = 1.0f;
            };
            set_identity(0);   // u_proj
            set_identity(4);   // u_model (first 4x4)
            set_identity(132); // u_modelView
            cbuf[136 * 4 + 0] = 0.0f; cbuf[136 * 4 + 1] = 1.0f; cbuf[136 * 4 + 2] = 0.0f; cbuf[136 * 4 + 3] = 10000.0f;
            cbuf[137 * 4 + 0] = 1.0f; cbuf[137 * 4 + 1] = 1.0f; cbuf[137 * 4 + 2] = 2000.0f; cbuf[137 * 4 + 3] = 0.0f;
            context->UpdateSubresource(game_card_cb, 0, nullptr, cbuf.data(), 0, 0);
        }

        const float timeSec = frame.clock_frame / EffectSystem::kFps;
        std::vector<float> psbuf(1280u / 4u, 0.0f);
        auto upload_game_ps_cb = [&](const FxBatch& batch) {
            std::fill(psbuf.begin(), psbuf.end(), 0.0f);
            auto row = [&](int r) { return psbuf.data() + static_cast<std::size_t>(r) * 4u; };
            row(0)[0] = 1.0f / 255.0f; // u_alphaRef4
            if (batch.game_ps == "fs_flat") {
                auto c = row(1); // g_MaterialAmbient
                c[0] = batch.col[0]; c[1] = batch.col[1]; c[2] = batch.col[2]; c[3] = batch.col[3];
            } else if (batch.game_ps == "fs_flatuvscroll") {
                row(1)[0] = timeSec; // u_Time
                auto c = row(2);     // g_MaterialAmbient
                c[0] = batch.col[0]; c[1] = batch.col[1]; c[2] = batch.col[2]; c[3] = batch.col[3];
                auto s = row(3);     // u_ScrollInfo
                s[0] = batch.scroll_u; s[1] = batch.scroll_v;
            } else if (batch.game_ps == "fs_diffuseuvscroll") {
                row(1)[0] = timeSec; // u_Time
                auto fog = row(2); fog[0] = 1.0f; fog[1] = 1.0f; fog[2] = 1.0f; fog[3] = 1.0f;
                row(3)[0] = 1.0f; row(4)[1] = 1.0f; row(5)[2] = 1.0f; row(6)[3] = 1.0f; // cascade 0 matrix
                reinterpret_cast<int*>(row(19))[0] = 1; // g_NumCascade
                reinterpret_cast<int*>(row(19))[1] = 1; // g_CascadeSize
                auto cascFar = row(20); cascFar[0] = 1.0f; cascFar[1] = 1.0f; cascFar[2] = 1.0f;
                auto bias = row(21); bias[0] = 0.0002f; bias[1] = 0.0005f; bias[2] = 0.001f;
                auto amb = row(25); amb[0] = 1.0f; amb[1] = 1.0f; amb[2] = 1.0f; amb[3] = 1.0f;
                auto bright = row(26); bright[0] = 1.0f; bright[1] = 0.25f; bright[2] = 1.0f;
                // row27 u_LightCount = 0, row33 g_DirLightDiffuse = 0, row69 g_MaterialDiffuse = 0
                auto mat = row(68); mat[0] = batch.col[0]; mat[1] = batch.col[1]; mat[2] = batch.col[2]; mat[3] = batch.col[3];
                auto scroll = row(70); scroll[0] = batch.scroll_u; scroll[1] = batch.scroll_v;
            } else if (batch.game_ps == "fs_diffuseuvscrolltiling") {
                auto fog = row(1); fog[0] = 1.0f; fog[1] = 1.0f; fog[2] = 1.0f; fog[3] = 1.0f;
                row(2)[0] = 1.0f; row(3)[1] = 1.0f; row(4)[2] = 1.0f; row(5)[3] = 1.0f;
                reinterpret_cast<int*>(row(18))[0] = 1;
                reinterpret_cast<int*>(row(18))[1] = 1;
                auto cascFar = row(19); cascFar[0] = 1.0f; cascFar[1] = 1.0f; cascFar[2] = 1.0f;
                auto bias = row(20); bias[0] = 0.0002f; bias[1] = 0.0005f; bias[2] = 0.001f;
                auto amb = row(24); amb[0] = 1.0f; amb[1] = 1.0f; amb[2] = 1.0f; amb[3] = 1.0f;
                auto bright = row(25); bright[0] = 1.0f; bright[1] = 0.25f; bright[2] = 1.0f;
                auto mat = row(67); mat[0] = batch.col[0]; mat[1] = batch.col[1]; mat[2] = batch.col[2]; mat[3] = batch.col[3];
                auto scroll = row(69); scroll[0] = batch.scroll_u; scroll[1] = batch.scroll_v; scroll[2] = 0.0f; scroll[3] = timeSec;
            }
            // fs_particle / fs_particle_bump only need row 0 (u_alphaRef4).
            context->UpdateSubresource(game_ps_cb, 0, nullptr, psbuf.data(), 0, 0);
        };

        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->RSSetState(rs_solid); // FX are always two-sided solid (never wireframe)
        ctx->OMSetDepthStencilState(ds_ro, 0); // depth-tested against scene, no depth writes
        const float blend_factor[4] = {1.0f, 1.0f, 1.0f, 1.0f};

        FxCB cb{};
        // GL view-space light direction (0.35, -0.55, -0.75)/0.996 in the shared (x1, y2, z2)
        // view convention (same normal as GL because D3D's y-down cross flips dFdy).
        cb.light_dir[0] = 0.35f / 0.996f;
        cb.light_dir[1] = -0.55f / 0.996f;
        cb.light_dir[2] = -0.75f / 0.996f;
        cb.light_dir[3] = 0.0f;
        cb.params2[2] = 1.0f; // FX alpha ref = 1/255 (game client see FS cb row0)

        bool bump_started = false;
        for (const FxBatch& batch : batches) {
            if (batch.bump && !bump_started) {
                // Snapshot the already-rendered scene for back-buffer refraction.
                bump_started = true;
                if (fx_backbuffer_tex != nullptr && fx_backbuffer_srv != nullptr) {
                    ctx->CopyResource(fx_backbuffer_tex, color_tex);
                }
            }
            if (batch.game) {
                upload_game_ps_cb(batch);
                if (batch.game_card) {
                    ctx->IASetInputLayout(game_card_layout);
                    ctx->VSSetShader(game_vs_default, nullptr, 0);
                    ID3D11PixelShader* gps = get_game_ps(batch.game_ps);
                    ctx->PSSetShader(gps, nullptr, 0);
                    ID3D11Buffer* vb = game_card_vb;
                    const UINT stride = sizeof(MeshVertex);
                    const UINT offset = 0;
                    ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                    ID3D11Buffer* vcb[1] = {game_card_cb};
                    ctx->VSSetConstantBuffers(0, 1, vcb);
                    ID3D11Buffer* pcb[1] = {game_ps_cb};
                    ctx->PSSetConstantBuffers(0, 1, pcb);
                    ctx->PSSetShaderResources(0, 1, &batch.srv);
                    ID3D11ShaderResourceView* white = white_srv;
                    ctx->PSSetShaderResources(6, 1, &white);
                    ID3D11ShaderResourceView* mask =
                        (batch.scroll_mask && batch.mask_srv != nullptr) ? batch.mask_srv : white_srv;
                    ctx->PSSetShaderResources(7, 1, &mask);
                    ctx->PSSetShaderResources(15, 1, &white);
                    ID3D11SamplerState* s0 = batch.wrap_clamp ? sampler_clamp : sampler;
                    ctx->PSSetSamplers(0, 1, &s0);
                    ctx->PSSetSamplers(6, 1, &sampler_clamp);
                    ctx->PSSetSamplers(7, 1, &sampler_clamp);
                    ctx->PSSetSamplers(15, 1, &sampler);
                } else {
                    ctx->IASetInputLayout(game_sprite_layout);
                    ctx->VSSetShader(game_sprite_vs, nullptr, 0);
                    ID3D11PixelShader* gps = get_game_ps(batch.game_ps);
                    ctx->PSSetShader(gps, nullptr, 0);
                    ID3D11Buffer* vb = fx_vb;
                    const UINT stride = sizeof(FxVertex);
                    const UINT offset = 0;
                    ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                    ID3D11Buffer* vcb[1] = {frame_cb};
                    ctx->VSSetConstantBuffers(0, 1, vcb);
                    ID3D11Buffer* pcb[1] = {game_ps_cb};
                    ctx->PSSetConstantBuffers(0, 1, pcb);
                    ctx->PSSetShaderResources(0, 1, &batch.srv);
                    if (batch.game_ps == "fs_particle_bump") {
                        ID3D11ShaderResourceView* bb =
                            fx_backbuffer_srv != nullptr ? fx_backbuffer_srv : white_srv;
                        ctx->PSSetShaderResources(12, 1, &bb);
                        ctx->PSSetSamplers(0, 1, &sampler_clamp);
                        ctx->PSSetSamplers(12, 1, &sampler_clamp);
                    } else {
                        ID3D11ShaderResourceView* nullbb = nullptr;
                        ctx->PSSetShaderResources(12, 1, &nullbb);
                        ctx->PSSetSamplers(0, 1, &sampler_clamp);
                    }
                }
            } else {
                // Built-in FX shader (fallback when dnshaders2.dat is unavailable, ground decals
                // and unsupported SKN shader variants).
                ctx->IASetInputLayout(fx_layout);
                ctx->VSSetShader(fx_vs, nullptr, 0);
                ctx->PSSetShader(fx_ps, nullptr, 0);
                ID3D11Buffer* cbs[1] = {frame_cb};
                ctx->VSSetConstantBuffers(0, 1, cbs);
                ctx->PSSetConstantBuffers(0, 1, cbs);
                ctx->PSSetConstantBuffers(2, 1, &fx_cb);
                ID3D11SamplerState* samplers[2] = {sampler, sampler_clamp};
                ctx->PSSetSamplers(0, 2, samplers);
                ID3D11Buffer* vb = fx_vb;
                const UINT stride = sizeof(FxVertex);
                const UINT offset = 0;
                ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
                if (batch.bump) {
                    if (fx_backbuffer_srv != nullptr) {
                        ID3D11ShaderResourceView* srvs[2] = {batch.srv, fx_backbuffer_srv};
                        ctx->PSSetShaderResources(0, 2, srvs);
                    } else {
                        ctx->PSSetShaderResources(0, 1, &batch.srv);
                    }
                } else {
                    ctx->PSSetShaderResources(0, 1, &batch.srv);
                }
                ID3D11ShaderResourceView* maskSrv =
                    (batch.scroll_mask && batch.mask_srv != nullptr) ? batch.mask_srv : white_srv;
                ctx->PSSetShaderResources(2, 1, &maskSrv);
                cb.params[0] = 1.0f; // useTex
                cb.params[1] = batch.bump ? 1.0f : 0.0f;
                cb.params[2] = batch.lit ? 1.0f : 0.0f;
                cb.params[3] = batch.premultiply ? 1.0f : 0.0f;
                cb.params2[0] = batch.alpha_test ? 1.0f : 0.0f;
                cb.params2[1] = batch.alpha_modulate ? 1.0f : 0.0f;
                cb.scroll[0] = batch.scroll_u;
                cb.scroll[1] = batch.scroll_v;
                cb.scroll[2] = timeSec;
                cb.scroll[3] = batch.scroll_mask ? 1.0f : 0.0f;
                ctx->UpdateSubresource(fx_cb, 0, nullptr, &cb, 0, 0);
                ID3D11SamplerState* samp = batch.wrap_clamp ? sampler_clamp : sampler;
                ctx->PSSetSamplers(0, 1, &samp);
            }
            ID3D11BlendState* bs = get_fx_blend(batch.blend_op, batch.src_blend, batch.dst_blend);
            if (fx_blend_state_failures.count(fx_blend_key(batch.blend_op, batch.src_blend, batch.dst_blend)) != 0) {
                ++fx_stats.blend_state_failures;
            }
            if (bs != nullptr) ctx->OMSetBlendState(bs, blend_factor, 0xFFFFFFFFu);
            ctx->Draw(batch.vertex_count, batch.first_vertex);

            ++fx_stats.batches;
            fx_stats.vertices += static_cast<int>(batch.vertex_count);
            if (batch.particle) {
                ++fx_stats.sprites;
                if (batch.ground) ++fx_stats.decals;
                if (batch.bump) ++fx_stats.bump_particles;
            } else {
                ++fx_stats.mesh_cards;
            }
        }
        // Restore slot 0 sampler (wrap) and unbind auxiliary SRV slots; render() cleanup unbinds
        // shaders / SRVs / constant buffers afterwards.
        ctx->PSSetSamplers(0, 1, &sampler);
        ID3D11ShaderResourceView* null_ts[16] = {};
        ctx->PSSetShaderResources(0, 16, null_ts);
    }

    void build_grid() {
        safe_release(grid_vb);
        grid_vertex_count = 0;
        if (device == nullptr) return;

        // Blender-style floor grid on raw world Y=0 anchored at raw (0,0,0): 6-unit minor lines,
        // 30-unit major lines, covering at least 2.5x the model extent (capped at +-3000 raw).
        const float want = std::max(300.0f, raw_extent * 2.5f);
        int n = static_cast<int>(std::ceil(want / 6.0f));
        n = ((n + 4) / 5) * 5;
        n = std::clamp(n, 10, 500);
        const float range = static_cast<float>(n) * 6.0f;

        std::vector<GridVertex> verts;
        verts.reserve(static_cast<std::size_t>((2 * n + 1) * 4 + 6));
        const auto add_line = [&](float x0, float y0, float z0, float x1, float y1, float z1, float r,
                                  float g, float b, float a) {
            verts.push_back({{x0, y0, z0}, {r, g, b, a}});
            verts.push_back({{x1, y1, z1}, {r, g, b, a}});
        };
        for (int i = -n; i <= n; ++i) {
            const float c = static_cast<float>(i) * 6.0f;
            const bool major = (i % 5) == 0;
            const float cr = major ? 0.78f : 0.46f;
            const float ca = major ? 0.475f : 0.14f;
            add_line(-range, 0.0f, c, range, 0.0f, c, cr, cr, cr, ca); // parallel to X
            add_line(c, 0.0f, -range, c, 0.0f, range, cr, cr, cr, ca); // parallel to Z
        }
        // Axes: X red, Z green, Y blue vertical from raw origin (DN's Y-up space).
        add_line(-range, 0.0f, 0.0f, range, 0.0f, 0.0f, 0.90f, 0.30f, 0.30f, 0.85f);
        add_line(0.0f, 0.0f, -range, 0.0f, 0.0f, range, 0.30f, 0.85f, 0.35f, 0.85f);
        float y_top = std::max(200.0f, bounds_max[1] + 30.0f);
        add_line(0.0f, 0.0f, 0.0f, 0.0f, y_top, 0.0f, 0.35f, 0.50f, 1.00f, 0.90f);

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(verts.size() * sizeof(GridVertex));
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA sd{};
        sd.pSysMem = verts.data();
        if (FAILED(device->CreateBuffer(&bd, &sd, &grid_vb))) {
            grid_vb = nullptr;
            return;
        }
        grid_vertex_count = static_cast<int>(verts.size());
    }

    // Packs interleaved MeshVertex data (same layout for static and dynamic meshes).
    static void fill_mesh_vertices(const float* pos, const float* nrm, const float* uv, int n,
                                   MeshVertex* out) {
        for (int i = 0; i < n; ++i) {
            MeshVertex& v = out[i];
            v.pos[0] = pos[i * 3 + 0];
            v.pos[1] = pos[i * 3 + 1];
            v.pos[2] = pos[i * 3 + 2];
            if (nrm != nullptr) {
                v.nrm[0] = nrm[i * 3 + 0];
                v.nrm[1] = nrm[i * 3 + 1];
                v.nrm[2] = nrm[i * 3 + 2];
            } else {
                v.nrm[0] = v.nrm[1] = v.nrm[2] = 0.0f;
            }
            if (uv != nullptr) {
                v.uv[0] = uv[i * 2 + 0];
                v.uv[1] = uv[i * 2 + 1];
            } else {
                v.uv[0] = v.uv[1] = 0.0f;
            }
        }
    }

    // Snapshot of the vertex data currently uploaded (or due for upload) for `g`: deformed frame
    // data when present, else rest-pose MSH data.  Dynamic vertex buffers are created with
    // CPU_ACCESS_WRITE only, so the shadow comes from this CPU copy instead of Map(READ).
    bool build_mesh_vertices(const GpuMesh& g, std::vector<MeshVertex>& out) const {
        const int n = g.vertex_count;
        if (n <= 0 || g.mesh_index < 0) return false;
        const std::size_t mi = static_cast<std::size_t>(g.mesh_index);
        const std::size_t n3 = static_cast<std::size_t>(n) * 3u;
        const std::size_t n2 = static_cast<std::size_t>(n) * 2u;
        const DeformedMesh* d = (mi < deformed.size()) ? &deformed[mi] : nullptr;
        const Mesh* rest = (msh != nullptr && mi < msh->meshes.size()) ? &msh->meshes[mi] : nullptr;
        const float* pos = nullptr;
        const float* nrm = nullptr;
        const float* uv = nullptr;
        if (d != nullptr) {
            if (d->positions.size() >= n3) pos = d->positions.data();
            if (d->normals.size() >= n3) nrm = d->normals.data();
            if (d->uvs.size() >= n2) uv = d->uvs.data();
        }
        if (rest != nullptr) {
            if (pos == nullptr && rest->data.vertexData.size() >= n3) pos = rest->data.vertexData.data();
            if (nrm == nullptr && rest->data.normalData.size() >= n3) nrm = rest->data.normalData.data();
            if (uv == nullptr && rest->data.uvData.size() >= n2) uv = rest->data.uvData.data();
        }
        if (pos == nullptr) return false;
        out.resize(static_cast<std::size_t>(n));
        fill_mesh_vertices(pos, nrm, uv, n, out.data());
        return true;
    }

    void upload_vertices() {
        for (GpuMesh& g : meshes) {
            if (g.vb == nullptr || g.vertex_count <= 0) continue;
            const int n = g.vertex_count;
            const MeshVertex* out = nullptr;
            if (g.cpu_vb.has_value()) {
                // Caller-owned dynamic mesh: never overwrite with deformed/REST data.
                if (g.cpu_vb->size() != static_cast<std::size_t>(n)) continue;
                out = g.cpu_vb->data();
            } else {
                if (g.mesh_index < 0 || static_cast<std::size_t>(g.mesh_index) >= deformed.size()) continue;
                const DeformedMesh& d = deformed[static_cast<std::size_t>(g.mesh_index)];
                if (d.positions.size() < static_cast<std::size_t>(n) * 3u) continue;
                vertex_scratch.resize(static_cast<std::size_t>(n));
                fill_mesh_vertices(d.positions.data(),
                                   (d.normals.size() >= static_cast<std::size_t>(n) * 3u)
                                       ? d.normals.data() : nullptr,
                                   (d.uvs.size() >= static_cast<std::size_t>(n) * 2u)
                                       ? d.uvs.data() : nullptr,
                                   n, vertex_scratch.data());
                out = vertex_scratch.data();
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT hr = context->Map(g.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
            if (FAILED(hr) || mapped.pData == nullptr) {
                error = hr_string("Map(vertex buffer)", hr);
                continue;
            }
            std::memcpy(mapped.pData, out, static_cast<std::size_t>(n) * sizeof(MeshVertex));
            context->Unmap(g.vb, 0);
        }
        vertices_dirty = false;
    }
};

// =================================================================================================
// MeshRenderer
// =================================================================================================
MeshRenderer::MeshRenderer() : impl_(std::make_unique<Impl>()) {}
MeshRenderer::~MeshRenderer() {
    impl_->release_all();
}

bool MeshRenderer::init(ID3D11Device* device, ID3D11DeviceContext* context) {
    Impl& m = *impl_;
    if (device == nullptr || context == nullptr) {
        m.error = "MeshRenderer::init: device or context is null";
        return false;
    }
    m.release_all();
    m.device = device;
    m.context = context;
    m.error.clear();

    // --- Compile shaders; keep VS/PS bytecode blobs until the input layouts exist ------------
    ID3DBlob* mesh_vs_blob = nullptr;
    ID3DBlob* mesh_ps_blob = nullptr;
    ID3DBlob* grid_vs_blob = nullptr;
    ID3DBlob* grid_ps_blob = nullptr;
    ID3DBlob* terrain_vs_blob = nullptr;
    ID3DBlob* terrain_ps_blob = nullptr;
    ID3DBlob* fx_vs_blob = nullptr;
    ID3DBlob* fx_ps_blob = nullptr;
    ID3DBlob* game_sprite_vs_blob = nullptr;
    const auto release_blobs = [&]() {
        safe_release(mesh_vs_blob);
        safe_release(mesh_ps_blob);
        safe_release(grid_vs_blob);
        safe_release(grid_ps_blob);
        safe_release(terrain_vs_blob);
        safe_release(terrain_ps_blob);
        safe_release(fx_vs_blob);
        safe_release(fx_ps_blob);
        safe_release(game_sprite_vs_blob);
    };
    const auto fail_blobs = [&](const std::string& msg) {
        release_blobs();
        m.error = msg;
        m.release_all();
        return false;
    };

    {
        std::string err;
        if (!compile_shader(kMeshVS, "VSMain", "vs_5_0", &mesh_vs_blob, err)) return fail_blobs("mesh VS: " + err);
        if (!compile_shader(kMeshPS, "PSMain", "ps_5_0", &mesh_ps_blob, err)) return fail_blobs("mesh PS: " + err);
        if (!compile_shader(kGridVS, "VSMain", "vs_5_0", &grid_vs_blob, err)) return fail_blobs("grid VS: " + err);
        if (!compile_shader(kGridPS, "PSMain", "ps_5_0", &grid_ps_blob, err)) return fail_blobs("grid PS: " + err);
        if (!compile_shader(kTerrainVS, "VSMain", "vs_5_0", &terrain_vs_blob, err))
            return fail_blobs("terrain VS: " + err);
        if (!compile_shader(kTerrainPS, "PSMain", "ps_5_0", &terrain_ps_blob, err))
            return fail_blobs("terrain PS: " + err);

        HRESULT hr = device->CreateVertexShader(mesh_vs_blob->GetBufferPointer(), mesh_vs_blob->GetBufferSize(),
                                                nullptr, &m.mesh_vs);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateVertexShader(mesh)", hr));
        hr = device->CreatePixelShader(mesh_ps_blob->GetBufferPointer(), mesh_ps_blob->GetBufferSize(), nullptr,
                                       &m.mesh_ps);
        if (FAILED(hr)) return fail_blobs(hr_string("CreatePixelShader(mesh)", hr));
        hr = device->CreateVertexShader(grid_vs_blob->GetBufferPointer(), grid_vs_blob->GetBufferSize(), nullptr,
                                        &m.grid_vs);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateVertexShader(grid)", hr));
        hr = device->CreatePixelShader(grid_ps_blob->GetBufferPointer(), grid_ps_blob->GetBufferSize(), nullptr,
                                       &m.grid_ps);
        if (FAILED(hr)) return fail_blobs(hr_string("CreatePixelShader(grid)", hr));
        hr = device->CreateVertexShader(terrain_vs_blob->GetBufferPointer(), terrain_vs_blob->GetBufferSize(),
                                        nullptr, &m.terrain_vs);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateVertexShader(terrain)", hr));
        hr = device->CreatePixelShader(terrain_ps_blob->GetBufferPointer(), terrain_ps_blob->GetBufferSize(),
                                       nullptr, &m.terrain_ps);
        if (FAILED(hr)) return fail_blobs(hr_string("CreatePixelShader(terrain)", hr));

        const D3D11_INPUT_ELEMENT_DESC mesh_elems[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        hr = device->CreateInputLayout(mesh_elems, 3, mesh_vs_blob->GetBufferPointer(), mesh_vs_blob->GetBufferSize(),
                                       &m.mesh_layout);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateInputLayout(mesh)", hr));

        const D3D11_INPUT_ELEMENT_DESC grid_elems[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        hr = device->CreateInputLayout(grid_elems, 2, grid_vs_blob->GetBufferPointer(), grid_vs_blob->GetBufferSize(),
                                       &m.grid_layout);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateInputLayout(grid)", hr));

        // Layered terrain vertex layout: pos3 / nrm3 / weights4 = 40 bytes.
        const D3D11_INPUT_ELEMENT_DESC terrain_elems[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        hr = device->CreateInputLayout(terrain_elems, 3, terrain_vs_blob->GetBufferPointer(),
                                       terrain_vs_blob->GetBufferSize(), &m.terrain_layout);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateInputLayout(terrain)", hr));

        // --- FX (particles / EFF mesh cards / decals) pipeline --------------------------------
        if (!compile_shader(kFxVS, "VSMain", "vs_5_0", &fx_vs_blob, err)) return fail_blobs("fx VS: " + err);
        if (!compile_shader(kGameSpriteVS, "VSMain", "vs_5_0", &game_sprite_vs_blob, err))
            return fail_blobs("game sprite VS: " + err);
        if (!compile_shader(kFxPS, "PSMain", "ps_5_0", &fx_ps_blob, err)) return fail_blobs("fx PS: " + err);
        hr = device->CreateVertexShader(fx_vs_blob->GetBufferPointer(), fx_vs_blob->GetBufferSize(), nullptr,
                                        &m.fx_vs);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateVertexShader(fx)", hr));
        hr = device->CreateVertexShader(game_sprite_vs_blob->GetBufferPointer(), game_sprite_vs_blob->GetBufferSize(),
                                        nullptr, &m.game_sprite_vs);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateVertexShader(game sprite)", hr));
        hr = device->CreatePixelShader(fx_ps_blob->GetBufferPointer(), fx_ps_blob->GetBufferSize(), nullptr,
                                       &m.fx_ps);
        if (FAILED(hr)) return fail_blobs(hr_string("CreatePixelShader(fx)", hr));
        const D3D11_INPUT_ELEMENT_DESC fx_elems[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        hr = device->CreateInputLayout(fx_elems, 3, fx_vs_blob->GetBufferPointer(), fx_vs_blob->GetBufferSize(),
                                       &m.fx_layout);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateInputLayout(fx)", hr));
        hr = device->CreateInputLayout(fx_elems, 3, game_sprite_vs_blob->GetBufferPointer(),
                                       game_sprite_vs_blob->GetBufferSize(), &m.game_sprite_layout);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateInputLayout(game sprite)", hr));
        release_blobs();
    }

    // --- Constant buffers --------------------------------------------------------------------
    {
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.ByteWidth = sizeof(FrameCB);
        HRESULT hr = device->CreateBuffer(&bd, nullptr, &m.frame_cb);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateBuffer(frame_cb)", hr));
        bd.ByteWidth = sizeof(MaterialCB);
        hr = device->CreateBuffer(&bd, nullptr, &m.material_cb);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateBuffer(material_cb)", hr));
        bd.ByteWidth = sizeof(FxCB);
        hr = device->CreateBuffer(&bd, nullptr, &m.fx_cb);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateBuffer(fx_cb)", hr));
        bd.ByteWidth = sizeof(TerrainCB);
        hr = device->CreateBuffer(&bd, nullptr, &m.terrain_cb);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateBuffer(terrain_cb)", hr));
    }

    // --- Rasterizer states (no backface culling, two-sided) -----------------------------------
    {
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.FrontCounterClockwise = FALSE;
        rd.DepthClipEnable = TRUE;
        HRESULT hr = device->CreateRasterizerState(&rd, &m.rs_solid);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateRasterizerState(solid)", hr));
        rd.FillMode = D3D11_FILL_WIREFRAME;
        hr = device->CreateRasterizerState(&rd, &m.rs_wire);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateRasterizerState(wire)", hr));
    }

    // --- Depth-stencil states (LEQUAL like glDepthFunc(GL_LEQUAL)) -----------------------
    {
        D3D11_DEPTH_STENCIL_DESC dd{};
        dd.DepthEnable = TRUE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        HRESULT hr = device->CreateDepthStencilState(&dd, &m.ds_write);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateDepthStencilState(write)", hr));
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        hr = device->CreateDepthStencilState(&dd, &m.ds_ro);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateDepthStencilState(ro)", hr));
    }

    // --- Blend states ------------------------------------------------------------------------
    {
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        HRESULT hr = device->CreateBlendState(&bd, &m.bs_opaque);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateBlendState(opaque)", hr));
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        hr = device->CreateBlendState(&bd, &m.bs_alpha);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateBlendState(alpha)", hr));
    }

    // --- Sampler (linear trilinear, wrap) ----------------------------------------------------
    {
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        HRESULT hr = device->CreateSamplerState(&sd, &m.sampler);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateSamplerState", hr));
        // Clamp sampler for FX sprites, tiling mesh cards and the bump back-buffer snapshot.
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        hr = device->CreateSamplerState(&sd, &m.sampler_clamp);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateSamplerState(clamp)", hr));
    }

    // --- 1x1 white placeholder texture -------------------------------------------------------
    {
        const std::uint32_t white = 0xFFFFFFFFu;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = 1;
        td.Height = 1;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd{};
        sd.pSysMem = &white;
        sd.SysMemPitch = 4;
        HRESULT hr = device->CreateTexture2D(&td, &sd, &m.white_tex);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateTexture2D(white)", hr));
        hr = device->CreateShaderResourceView(m.white_tex, nullptr, &m.white_srv);
        if (FAILED(hr)) return fail_blobs(hr_string("CreateShaderResourceView(white)", hr));
    }

    m.game_pack_tried = false;
    m.load_game_shaders();
    m.initialized = true;
    return true;
}

void MeshRenderer::set_shader_pack_provider(ShaderPackProvider provider) {
    Impl& m = *impl_;
    m.shader_pack_provider = std::move(provider);
    if (m.initialized) {
        m.game_pack_tried = false;
        m.load_game_shaders();
    } else {
        m.game_pack_tried = false;
    }
}

bool MeshRenderer::using_game_fx_shaders() const {
    const Impl& m = *impl_;
    return m.game_shaders_ready && m.game_vs_default != nullptr && m.game_card_layout != nullptr &&
           m.game_card_cb != nullptr && m.game_ps_cb != nullptr;
}

bool MeshRenderer::resize(int width, int height) {
    Impl& m = *impl_;
    if (!m.initialized) {
        m.error = "MeshRenderer::resize: init() not called";
        return false;
    }
    const int w = std::clamp(width, 1, kMaxViewportSize);
    const int h = std::clamp(height, 1, kMaxViewportSize);
    if (w == m.width && h == m.height && m.color_tex != nullptr && m.color_rtv != nullptr &&
        m.color_srv != nullptr && m.depth_dsv != nullptr) {
        m.error.clear();
        return true;
    }
    m.release_target();
    m.error.clear();
    return m.create_target(w, h);
}

bool MeshRenderer::set_scene(const Msh* msh, const Skn* skn, const Ani* ani, int animIndex,
                             TextureProvider provider) {
    Impl& m = *impl_;
    if (!m.initialized) {
        m.error = "MeshRenderer::set_scene: init() not called";
        return false;
    }
    m.release_scene();
    m.error.clear();
    if (msh == nullptr) {
        m.error = "MeshRenderer::set_scene: msh is null";
        return false;
    }

    m.msh = new Msh(*msh);
    m.ani = (ani != nullptr) ? new Ani(*ani) : nullptr;
    m.anim_index = animIndex;
    m.ani_usable = m.ani != nullptr && !m.ani->compound && !m.ani->animationData.empty() &&
                   !m.ani->animations.empty() && animIndex >= 0;
    if (m.ani_usable) {
        int idx = animIndex;
        if (idx >= static_cast<int>(m.ani->animations.size())) idx = 0;
        m.frame_count = std::max(0, m.ani->animations[static_cast<std::size_t>(idx)].numFrames);
    } else {
        m.frame_count = 0;
    }

    // --- Rest-pose bounds (raw MSH units) ----------------------------------------------------
    bool any_vertex = false;
    float mn[3] = {0.0f, 0.0f, 0.0f};
    float mx[3] = {0.0f, 0.0f, 0.0f};
    for (const Mesh& mesh : m.msh->meshes) {
        const std::vector<float>& v = mesh.data.vertexData;
        const std::size_t n = v.size() / 3;
        for (std::size_t i = 0; i < n; ++i) {
            const float x = v[i * 3 + 0], y = v[i * 3 + 1], z = v[i * 3 + 2];
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
            if (!any_vertex) {
                mn[0] = mx[0] = x;
                mn[1] = mx[1] = y;
                mn[2] = mx[2] = z;
                any_vertex = true;
            } else {
                mn[0] = std::min(mn[0], x);
                mn[1] = std::min(mn[1], y);
                mn[2] = std::min(mn[2], z);
                mx[0] = std::max(mx[0], x);
                mx[1] = std::max(mx[1], y);
                mx[2] = std::max(mx[2], z);
            }
        }
    }
    if (!any_vertex) {
        // Empty scene (effect-only ACT playback): nominal 200-unit cube around the origin so FX
        // coordinates are normalized with a sane scale instead of the 1e-3 extent fallback.
        for (int i = 0; i < 3; ++i) {
            mn[i] = -100.0f;
            mx[i] = 100.0f;
        }
    }
    m.mesh_bounds_min = {mn[0], mn[1], mn[2]};
    m.mesh_bounds_max = {mx[0], mx[1], mx[2]};
    m.has_mesh_bounds = true;
    m.recompute_bounds(); // terrain was cleared by release_scene(), so mesh bounds only

    // --- Materials (resolved once from SKN; the SKN itself is not retained) ------------------
    const std::vector<MeshMaterial> materials = resolve_materials(*m.msh, skn);

    // --- Build GPU meshes --------------------------------------------------------------------
    m.provider = std::move(provider);
    int palette_idx = 0;
    for (std::size_t mi = 0; mi < m.msh->meshes.size(); ++mi) {
        const Mesh& mesh = m.msh->meshes[mi];
        const MeshMaterial* mat = (mi < materials.size()) ? &materials[mi] : nullptr;
        if (mat != nullptr && mat->skipSubmesh) continue; // client skips fAlpha <= FLT_EPSILON

        const std::size_t vertex_count = mesh.data.vertexData.size() / 3;
        if (vertex_count == 0) continue;
        std::vector<std::uint32_t> faces = build_faces(mesh);
        if (!faces.empty()) {
            // Drop out-of-range triangles so the GPU can never fetch past the vertex buffer.
            std::size_t w = 0;
            for (std::size_t i = 0; i + 2 < faces.size(); i += 3) {
                const std::uint32_t a = faces[i], b = faces[i + 1], c = faces[i + 2];
                if (a < vertex_count && b < vertex_count && c < vertex_count) {
                    faces[w++] = a;
                    faces[w++] = b;
                    faces[w++] = c;
                }
            }
            faces.resize(w);
        }
        if (faces.empty()) continue;

        Impl::GpuMesh g{};
        g.mesh_index = static_cast<int>(mi);
        g.vertex_count = static_cast<int>(vertex_count);
        g.index_count = static_cast<int>(faces.size());

        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = static_cast<UINT>(vertex_count * sizeof(MeshVertex));
        vbd.Usage = D3D11_USAGE_DYNAMIC;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        HRESULT hr = m.device->CreateBuffer(&vbd, nullptr, &g.vb);
        if (FAILED(hr)) {
            m.error = hr_string("CreateBuffer(vertex)", hr);
            m.release_scene();
            return false;
        }

        D3D11_BUFFER_DESC ibd{};
        ibd.ByteWidth = static_cast<UINT>(faces.size() * sizeof(std::uint32_t));
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA isd{};
        isd.pSysMem = faces.data();
        hr = m.device->CreateBuffer(&ibd, &isd, &g.ib);
        if (FAILED(hr)) {
            safe_release(g.vb);
            m.error = hr_string("CreateBuffer(index)", hr);
            m.release_scene();
            return false;
        }

        if (mat != nullptr && mat->valid) {
            const auto clamp01 = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f; };
            const auto finite_or = [](float v, float d) { return std::isfinite(v) ? v : d; };
            g.diffuse[0] = finite_or(mat->diffuse[0], 1.0f);
            g.diffuse[1] = finite_or(mat->diffuse[1], 1.0f);
            g.diffuse[2] = finite_or(mat->diffuse[2], 1.0f);
            g.diffuse[3] = clamp01(mat->diffuse[3]);
            g.ambient[0] = finite_or(mat->ambient[0], 0.7f);
            g.ambient[1] = finite_or(mat->ambient[1], 0.7f);
            g.ambient[2] = finite_or(mat->ambient[2], 0.7f);
            // CEtSkin replaces g_MaterialAmbient.a with the SKN alpha when the param exists.
            g.ambient[3] = clamp01(mat->hasAmbientParam ? mat->alpha : mat->ambient[3]);
            const std::string fx = lower_ascii(mat->fxName);
            g.unlit_mode = (fx.find("skybox") != std::string::npos) ? 2 : (mat->unlit ? 1 : 0);
            g.emissive = mat->emissive ? 1 : 0;
            const bool need_blend = mat->alphaBlend || mat->alpha < 1.0f;
            if (!mat->diffuseTexName.empty() && m.provider) {
                g.srv = m.resolve_texture(mat->diffuseTexName);
                g.has_tex = g.srv != nullptr;
            }
            // Reference rules: textured meshes use alpha test unless blended; untextured meshes are
            // opaque unless blended.
            g.alpha_mode = g.has_tex ? (need_blend ? 2 : 1) : (need_blend ? 2 : 0);
        } else {
            const std::uint32_t rgb = kPalette[(palette_idx++) % (sizeof(kPalette) / sizeof(kPalette[0]))];
            g.diffuse[0] = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
            g.diffuse[1] = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
            g.diffuse[2] = static_cast<float>(rgb & 0xFF) / 255.0f;
            g.diffuse[3] = 1.0f;
            g.ambient[0] = g.diffuse[0];
            g.ambient[1] = g.diffuse[1];
            g.ambient[2] = g.diffuse[2];
            g.ambient[3] = 1.0f;
            g.unlit_mode = 1; // flat
            g.emissive = 0;
            g.has_tex = false;
            g.alpha_mode = 0;
        }
        m.meshes.push_back(g);
    }
    m.provider = nullptr; // release the closure; it is only used during set_scene()

    m.build_grid();
    m.has_scene = true;
    m.frame = 0.0f;
    m.vertices_dirty = true;
    set_frame(0.0f);
    return true;
}

bool MeshRenderer::set_dynamic_meshes(const std::vector<int>& mesh_indices) {
    Impl& m = *impl_;
    if (!m.initialized || m.context == nullptr || m.device == nullptr || !m.has_scene ||
        m.msh == nullptr) {
        m.error = "MeshRenderer::set_dynamic_meshes: no initialized mesh scene";
        return false;
    }
    m.error.clear();
    try {
        // Validate all requested indices before allocating any shadow (all-or-nothing on a bad
        // index), and deduplicate repeated indices.
        std::vector<Impl::GpuMesh*> targets;
        targets.reserve(mesh_indices.size());
        for (int idx : mesh_indices) {
            Impl::GpuMesh* found = nullptr;
            for (Impl::GpuMesh& g : m.meshes) {
                if (g.mesh_index == idx) {
                    found = &g;
                    break;
                }
            }
            if (found == nullptr || found->vb == nullptr || found->vertex_count <= 0) {
                m.error = "MeshRenderer::set_dynamic_meshes: no GPU mesh for index " +
                          std::to_string(idx);
                return false;
            }
            if (std::find(targets.begin(), targets.end(), found) == targets.end()) {
                targets.push_back(found);
            }
        }
        for (Impl::GpuMesh* g : targets) {
            if (g->cpu_vb.has_value()) continue; // keep existing shadow / caller updates
            std::vector<MeshVertex> shadow;
            if (!m.build_mesh_vertices(*g, shadow)) {
                m.error = "MeshRenderer::set_dynamic_meshes: cannot read vertices for index " +
                          std::to_string(g->mesh_index);
                return false;
            }
            g->cpu_vb = std::move(shadow);
        }
        // Flush the initial GPU contents for all meshes (shadows for dynamic ones, deformed data
        // for the rest) and cue the next render to upload the shadows.
        m.upload_vertices();
        return m.error.empty();
    } catch (const std::exception& e) {
        m.error = std::string("MeshRenderer::set_dynamic_meshes: ") + e.what();
        return false;
    } catch (...) {
        m.error = "MeshRenderer::set_dynamic_meshes: unexpected error";
        return false;
    }
}

bool MeshRenderer::update_dynamic_mesh(int mesh_index, std::uint32_t vertex_offset,
                                       std::uint32_t vertex_count,
                                       const DynamicMeshVertex* vertices) {
    Impl& m = *impl_;
    auto fail = [&](const std::string& msg) {
        m.error = msg;
        return false;
    };
    if (!m.initialized || m.context == nullptr || m.device == nullptr) {
        return fail("MeshRenderer::update_dynamic_mesh: init() not called");
    }
    if (vertices == nullptr) {
        return fail("MeshRenderer::update_dynamic_mesh: vertices is null");
    }
    Impl::GpuMesh* g = nullptr;
    for (Impl::GpuMesh& candidate : m.meshes) {
        if (candidate.mesh_index == mesh_index) {
            g = &candidate;
            break;
        }
    }
    if (g == nullptr || g->vb == nullptr) {
        return fail("MeshRenderer::update_dynamic_mesh: no GPU mesh for index " +
                    std::to_string(mesh_index));
    }
    if (!g->cpu_vb.has_value()) {
        return fail("MeshRenderer::update_dynamic_mesh: mesh index " + std::to_string(mesh_index) +
                    " is not dynamic");
    }
    std::vector<MeshVertex>& shadow = *g->cpu_vb;
    const std::uint32_t total = static_cast<std::uint32_t>(g->vertex_count);
    if (g->vertex_count <= 0 || shadow.size() != static_cast<std::size_t>(total) ||
        vertex_offset > total || vertex_count > total - vertex_offset) {
        return fail("MeshRenderer::update_dynamic_mesh: vertex range out of bounds for index " +
                    std::to_string(mesh_index));
    }
    if (vertex_count == 0) {
        m.error.clear();
        return true;
    }
    // Map before touching the shadow so a Map failure leaves shadow and GPU in sync.
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = m.context->Map(g->vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr) || mapped.pData == nullptr) {
        return fail(hr_string("Map(dynamic vertex buffer)", hr));
    }
    MeshVertex* dst = shadow.data() + vertex_offset;
    for (std::uint32_t i = 0; i < vertex_count; ++i) {
        std::memcpy(dst[i].pos, vertices[i].pos, sizeof(dst[i].pos));
        std::memcpy(dst[i].nrm, vertices[i].nrm, sizeof(dst[i].nrm));
        std::memcpy(dst[i].uv, vertices[i].uv, sizeof(dst[i].uv));
    }
    std::memcpy(mapped.pData, shadow.data(), shadow.size() * sizeof(MeshVertex));
    m.context->Unmap(g->vb, 0);
    m.error.clear();
    return true;
}

bool MeshRenderer::set_terrain(const std::vector<TerrainBatch>& batches, TextureProvider provider) {
    Impl& m = *impl_;
    if (!m.initialized) {
        m.error = "MeshRenderer::set_terrain: init() not called";
        return false;
    }
    m.release_terrain();
    m.error.clear();

    bool any_renderable = false;
    bool any_bounds = false;
    float mn[3] = {0.0f, 0.0f, 0.0f};
    float mx[3] = {0.0f, 0.0f, 0.0f};

    const auto fail = [&](const std::string& msg) {
        m.release_terrain();
        m.has_scene = (m.msh != nullptr);
        m.recompute_bounds();
        if (m.device != nullptr) m.build_grid();
        m.error = msg;
        return false;
    };

    for (const TerrainBatch& tb : batches) {
        const std::size_t vn = tb.vertices.size();
        if (vn == 0 || vn > 0xFFFFFFFFull) continue;

        // Use source indices (dropping out-of-range triangles), or sequential triangles when the
        // batch provides no index list.
        std::vector<std::uint32_t> indices;
        if (!tb.indices.empty()) {
            indices.reserve(tb.indices.size());
            for (std::size_t i = 0; i + 2 < tb.indices.size(); i += 3) {
                const std::uint32_t a = tb.indices[i], b = tb.indices[i + 1], c = tb.indices[i + 2];
                if (a < vn && b < vn && c < vn) {
                    indices.push_back(a);
                    indices.push_back(b);
                    indices.push_back(c);
                }
            }
        } else {
            for (std::size_t i = 0; i + 2 < vn; i += 3) {
                indices.push_back(static_cast<std::uint32_t>(i));
                indices.push_back(static_cast<std::uint32_t>(i + 1));
                indices.push_back(static_cast<std::uint32_t>(i + 2));
            }
        }
        if (indices.empty()) continue;

        Impl::GpuTerrainBatch g{};
        g.vertex_count = static_cast<UINT>(vn);
        g.index_count = static_cast<UINT>(indices.size());

        D3D11_BUFFER_DESC vbd{};
        vbd.ByteWidth = static_cast<UINT>(vn * sizeof(TerrainVertex));
        vbd.Usage = D3D11_USAGE_IMMUTABLE;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vsd{};
        vsd.pSysMem = tb.vertices.data();
        HRESULT hr = m.device->CreateBuffer(&vbd, &vsd, &g.vb);
        if (FAILED(hr)) {
            safe_release(g.vb);
            return fail(hr_string("CreateBuffer(terrain vertex)", hr));
        }

        D3D11_BUFFER_DESC ibd{};
        ibd.ByteWidth = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA isd{};
        isd.pSysMem = indices.data();
        hr = m.device->CreateBuffer(&ibd, &isd, &g.ib);
        if (FAILED(hr)) {
            safe_release(g.vb);
            safe_release(g.ib);
            return fail(hr_string("CreateBuffer(terrain index)", hr));
        }

        for (int k = 0; k < 4; ++k) {
            g.distances[k] = tb.distances[static_cast<std::size_t>(k)];
            g.rotations[k] = tb.rotations[static_cast<std::size_t>(k)];
            g.srvs[static_cast<std::size_t>(k)] =
                m.resolve_terrain_texture(tb.textures[static_cast<std::size_t>(k)], provider);
        }

        for (const TerrainVertex& v : tb.vertices) {
            const float x = v.pos[0], y = v.pos[1], z = v.pos[2];
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
            if (!any_bounds) {
                mn[0] = mx[0] = x;
                mn[1] = mx[1] = y;
                mn[2] = mx[2] = z;
                any_bounds = true;
            } else {
                mn[0] = std::min(mn[0], x);
                mn[1] = std::min(mn[1], y);
                mn[2] = std::min(mn[2], z);
                mx[0] = std::max(mx[0], x);
                mx[1] = std::max(mx[1], y);
                mx[2] = std::max(mx[2], z);
            }
        }

        m.terrain_batches.push_back(g);
        any_renderable = true;
    }

    if (any_bounds) {
        m.has_terrain_bounds = true;
        m.terrain_bounds_min = {mn[0], mn[1], mn[2]};
        m.terrain_bounds_max = {mx[0], mx[1], mx[2]};
    }
    m.has_scene = (m.msh != nullptr) || any_renderable;
    m.recompute_bounds();
    m.build_grid();
    return true;
}

void MeshRenderer::clear_terrain() {
    Impl& m = *impl_;
    m.release_terrain();
    m.has_scene = (m.msh != nullptr);
    m.recompute_bounds();
    if (m.initialized && m.device != nullptr) m.build_grid();
}

void MeshRenderer::set_frame(float frame) {
    Impl& m = *impl_;
    m.frame = frame;
    if (!m.has_scene || m.msh == nullptr) return;
    const Ani* ani = m.ani_usable ? m.ani : nullptr;
    const int idx = m.ani_usable ? m.anim_index : -1;
    const std::vector<Mat4> skin = compute_skin_matrices(*m.msh, ani, idx, frame);
    m.deformed = deform_all(*m.msh, skin);
    m.vertices_dirty = true;
}

int MeshRenderer::frame_count() const { return impl_->frame_count; }
float MeshRenderer::frame() const { return impl_->frame; }
bool MeshRenderer::has_scene() const { return impl_->has_scene; }
ID3D11ShaderResourceView* MeshRenderer::color_srv() const { return impl_->color_srv; }
ID3D11Texture2D* MeshRenderer::color_texture() const { return impl_->color_tex; }
int MeshRenderer::width() const { return impl_->width; }
int MeshRenderer::height() const { return impl_->height; }

void MeshRenderer::set_background(float r, float g, float b) {
    impl_->bg = {std::clamp(r, 0.0f, 1.0f), std::clamp(g, 0.0f, 1.0f), std::clamp(b, 0.0f, 1.0f)};
}
void MeshRenderer::set_show_grid(bool show) { impl_->show_grid = show; }
bool MeshRenderer::show_grid() const { return impl_->show_grid; }
void MeshRenderer::set_wireframe(bool wire) { impl_->wireframe = wire; }
bool MeshRenderer::wireframe() const { return impl_->wireframe; }

void MeshRenderer::set_action_effects(const EffectSystem* fx) { impl_->fx_system = fx; }
const EffectSystem* MeshRenderer::action_effects() const { return impl_->fx_system; }
void MeshRenderer::set_show_effects(bool show) { impl_->show_effects = show; }
bool MeshRenderer::show_effects() const { return impl_->show_effects; }
MeshRenderer::FxRenderStats MeshRenderer::fx_stats() const { return impl_->fx_stats; }

std::array<float, 3> MeshRenderer::bounds_center() const { return impl_->center; }
std::array<float, 3> MeshRenderer::bounds_min() const { return impl_->bounds_min; }
std::array<float, 3> MeshRenderer::bounds_max() const { return impl_->bounds_max; }
float MeshRenderer::norm_scale() const { return impl_->norm_scale; }
int MeshRenderer::draw_mesh_count() const { return static_cast<int>(impl_->meshes.size()); }
int MeshRenderer::loaded_texture_count() const { return impl_->loaded_textures; }
int MeshRenderer::missing_texture_count() const { return impl_->missing_textures; }
const std::string& MeshRenderer::last_error() const { return impl_->error; }

void MeshRenderer::reset_camera(Camera& camera) {
    camera.yaw = kDefaultYaw;
    camera.pitch = kDefaultPitch;
    camera.distance = kDefaultDistance;
    camera.target = {0.0f, 0.0f, 0.0f};
}

void MeshRenderer::orbit_camera(Camera& camera, float dx_pixels, float dy_pixels) {
    camera.yaw -= dx_pixels * 0.30f;
    camera.pitch = std::clamp(camera.pitch - dy_pixels * 0.30f, -89.0f, 89.0f);
}

void MeshRenderer::look_camera(Camera& camera, float dx_pixels, float dy_pixels) {
    // FPS look in place: keep eye = target - forward*distance fixed while yaw/pitch rotate.
    const CameraBasis oldB = camera_basis(camera);
    const float dist = std::max(camera.distance, 0.001f);
    const float ex = camera.target[0] - oldB.fx * dist;
    const float ey = camera.target[1] - oldB.fy * dist;
    const float ez = camera.target[2] - oldB.fz * dist;
    camera.yaw -= dx_pixels * 0.20f;
    camera.pitch = std::clamp(camera.pitch - dy_pixels * 0.20f, -89.0f, 89.0f);
    const CameraBasis nb = camera_basis(camera);
    camera.target[0] = ex + nb.fx * dist;
    camera.target[1] = ey + nb.fy * dist;
    camera.target[2] = ez + nb.fz * dist;
}

void MeshRenderer::move_camera(Camera& camera, float forward, float right, float up, float distance_units) {
    const float len = std::sqrt(forward * forward + right * right + up * up);
    if (len < 1e-9f || distance_units == 0.0f) return;
    const CameraBasis b = camera_basis(camera);
    const float rx = b.cosY, rz = b.sinY;                      // camera right
    const float ux = b.sinY * b.sinX, uy = b.cosX, uz = -b.cosY * b.sinX; // camera up
    const float dx = b.fx * forward + rx * right + ux * up;
    const float dy = b.fy * forward + uy * up;
    const float dz = b.fz * forward + rz * right + uz * up;
    const float s = distance_units / len;
    camera.target[0] += dx * s;
    camera.target[1] += dy * s;
    camera.target[2] += dz * s;
}

void MeshRenderer::pan_camera(Camera& camera, float dx_pixels, float dy_pixels) {
    const CameraBasis b = camera_basis(camera);
    const float rx = b.cosY, ry = 0.0f, rz = b.sinY;                      // camera right
    const float ux = b.sinY * b.sinX, uy = b.cosX, uz = -b.cosY * b.sinX; // camera up
    const float s = 0.12f * std::max(0.25f, camera.distance / kDefaultDistance);
    camera.target[0] += (-rx * dx_pixels + ux * dy_pixels) * s;
    camera.target[1] += (-ry * dx_pixels + uy * dy_pixels) * s;
    camera.target[2] += (-rz * dx_pixels + uz * dy_pixels) * s;
}

void MeshRenderer::zoom_camera(Camera& camera, float notches) {
    camera.distance = std::clamp(camera.distance - 12.0f * notches, kDefaultDistanceMin, 1.0e6f);
}

// =================================================================================================
// Rendering
// =================================================================================================
void MeshRenderer::render(const Camera& camera) {
    DNTOOLS_TRACY_ZONE_N("MeshRenderer.render");
    Impl& m = *impl_;
    if (!m.initialized || m.context == nullptr) {
        m.error = "MeshRenderer::render: init() not called";
        return;
    }
    if (m.color_rtv == nullptr || m.depth_dsv == nullptr || m.width <= 0 || m.height <= 0) {
        m.error = "MeshRenderer::render: resize() not called";
        return;
    }
    ID3D11DeviceContext* ctx = m.context;
    m.error.clear();

    const CameraBasis b = camera_basis(camera);
    const float dist = std::max(camera.distance, 0.001f);
    const float ex = camera.target[0] - b.fx * dist;
    const float ey = camera.target[1] - b.fy * dist;
    const float ez = camera.target[2] - b.fz * dist;
    const float w = static_cast<float>(m.width);
    const float h = static_cast<float>(m.height);
    const float focal = std::max(250.0f, std::min(w, h) * 2.0f);
    const float bg_lum = 0.2126f * m.bg[0] + 0.7152f * m.bg[1] + 0.0722f * m.bg[2];

    // World-fixed sun (1,1,1)/sqrt3 rotated into view space with the same turntable basis as
    // the vertex shader (GlMeshRenderer light setup).  Fill light is already view-space.
    const float inv_sqrt3 = 0.57735026919f;
    const float lwx = inv_sqrt3, lwy = inv_sqrt3, lwz = inv_sqrt3;
    const float lx0 = lwx * b.cosY + lwz * b.sinY;
    const float lz1 = -lwx * b.sinY + lwz * b.cosY;
    float lx = lx0;
    float ly = lwy * b.cosX - lz1 * b.sinX;
    float lz = lwy * b.sinX + lz1 * b.cosX;
    float ll = std::sqrt(lx * lx + ly * ly + lz * lz);
    if (ll < 1e-6f) ll = 1.0f;
    lx /= ll;
    ly /= ll;
    lz /= ll;

    FrameCB frame{};
    frame.center_scale[0] = m.center[0];
    frame.center_scale[1] = m.center[1];
    frame.center_scale[2] = m.center[2];
    frame.center_scale[3] = m.norm_scale;
    frame.eye_focal[0] = ex;
    frame.eye_focal[1] = ey;
    frame.eye_focal[2] = ez;
    frame.eye_focal[3] = focal;
    frame.angles[0] = b.cosX;
    frame.angles[1] = b.sinX;
    frame.angles[2] = b.cosY;
    frame.angles[3] = b.sinY;
    frame.viewport[0] = w * 0.5f;
    frame.viewport[1] = h * 0.5f;
    frame.viewport[2] = kAlphaRef8Bit;
    frame.viewport[3] = bg_lum;
    frame.light_ambient[0] = kLightAmbient;
    frame.light_ambient[1] = kLightAmbient;
    frame.light_ambient[2] = kLightAmbient;
    frame.light_ambient[3] = 1.0f;
    frame.light_dir[0] = lx;
    frame.light_dir[1] = ly;
    frame.light_dir[2] = lz;
    frame.light_dir[3] = 0.0f;
    const float f2x = -0.55f, f2y = 0.35f, f2z = 0.75f;
    const float f2l = std::sqrt(f2x * f2x + f2y * f2y + f2z * f2z);
    frame.light_dir2[0] = f2x / f2l;
    frame.light_dir2[1] = f2y / f2l;
    frame.light_dir2[2] = f2z / f2l;
    frame.light_dir2[3] = 0.0f;
    ctx->UpdateSubresource(m.frame_cb, 0, nullptr, &frame, 0, 0);

    // --- Clear + bind the offscreen target ---------------------------------------------------
    const float clear_rgba[4] = {m.bg[0], m.bg[1], m.bg[2], 1.0f};
    ctx->ClearRenderTargetView(m.color_rtv, clear_rgba);
    ctx->ClearDepthStencilView(m.depth_dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);

    ID3D11RenderTargetView* rtv = m.color_rtv;
    ctx->OMSetRenderTargets(1, &rtv, m.depth_dsv);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, w, h, 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(m.wireframe ? m.rs_wire : m.rs_solid);
    ctx->OMSetDepthStencilState(m.ds_write, 0);
    const float blend_factor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->OMSetBlendState(m.bs_opaque, blend_factor, 0xFFFFFFFFu);

    // --- Upload dirty vertex buffers (interleaved pos3 / nrm3 / uv2) -------------------------
    if (m.vertices_dirty) m.upload_vertices();

    // --- Shared pipeline bindings for the mesh shader ----------------------------------------
    ID3D11Buffer* cbs[2] = {m.frame_cb, m.material_cb};
    ctx->IASetInputLayout(m.mesh_layout);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(m.mesh_vs, nullptr, 0);
    ctx->PSSetShader(m.mesh_ps, nullptr, 0);
    ctx->VSSetConstantBuffers(0, 2, cbs);
    ctx->PSSetConstantBuffers(0, 2, cbs);
    ctx->PSSetSamplers(0, 1, &m.sampler);

    const auto draw_mesh = [&](const Impl::GpuMesh& g) {
        MaterialCB mat{};
        for (int k = 0; k < 4; ++k) {
            mat.diffuse[k] = g.diffuse[k];
            mat.ambient[k] = g.ambient[k];
        }
        mat.use_tex = g.has_tex ? 1u : 0u;
        mat.unlit_mode = static_cast<std::uint32_t>(g.unlit_mode);
        mat.emissive = static_cast<std::uint32_t>(g.emissive);
        mat.alpha_mode = static_cast<std::uint32_t>(g.alpha_mode);
        ctx->UpdateSubresource(m.material_cb, 0, nullptr, &mat, 0, 0);
        ID3D11Buffer* vb = g.vb;
        const UINT stride = sizeof(MeshVertex);
        const UINT offset = 0;
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        ctx->IASetIndexBuffer(g.ib, DXGI_FORMAT_R32_UINT, 0);
        ID3D11ShaderResourceView* srv = (g.has_tex && g.srv != nullptr) ? g.srv : m.white_srv;
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->DrawIndexed(static_cast<UINT>(g.index_count), 0, 0);
    };

    // --- Pass 1: opaque + alpha-test meshes (depth write on, blending off) -------------------
    for (const Impl::GpuMesh& g : m.meshes) {
        if (g.alpha_mode != 2) draw_mesh(g);
    }

    // --- Pass 1b: optional layered terrain (opaque, lit, depth write on) ---------------------
    if (!m.terrain_batches.empty() && m.terrain_vs != nullptr && m.terrain_ps != nullptr &&
        m.terrain_layout != nullptr && m.terrain_cb != nullptr) {
        ctx->IASetInputLayout(m.terrain_layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m.terrain_vs, nullptr, 0);
        ctx->PSSetShader(m.terrain_ps, nullptr, 0);
        ID3D11Buffer* tcb[1] = {m.terrain_cb};
        ctx->PSSetConstantBuffers(1, 1, tcb);
        ctx->PSSetSamplers(0, 1, &m.sampler);
        for (const Impl::GpuTerrainBatch& tb : m.terrain_batches) {
            TerrainCB data{};
            for (int k = 0; k < 4; ++k) {
                data.distances[k] = tb.distances[k];
                data.rotations[k] = tb.rotations[k];
            }
            ctx->UpdateSubresource(m.terrain_cb, 0, nullptr, &data, 0, 0);
            ID3D11Buffer* vb = tb.vb;
            const UINT stride = sizeof(TerrainVertex);
            const UINT offset = 0;
            ctx->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
            ctx->IASetIndexBuffer(tb.ib, DXGI_FORMAT_R32_UINT, 0);
            ID3D11ShaderResourceView* srvs[4] = {
                tb.srvs[0] != nullptr ? tb.srvs[0] : m.white_srv,
                tb.srvs[1] != nullptr ? tb.srvs[1] : m.white_srv,
                tb.srvs[2] != nullptr ? tb.srvs[2] : m.white_srv,
                tb.srvs[3] != nullptr ? tb.srvs[3] : m.white_srv,
            };
            ctx->PSSetShaderResources(0, 4, srvs);
            ctx->DrawIndexed(tb.index_count, 0, 0);
        }
        // Restore the mesh pipeline bindings before grid / alpha-blended mesh / FX passes.
        ID3D11Buffer* mesh_cbs[2] = {m.frame_cb, m.material_cb};
        ctx->VSSetConstantBuffers(0, 2, mesh_cbs);
        ctx->PSSetConstantBuffers(0, 2, mesh_cbs);
        ctx->IASetInputLayout(m.mesh_layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m.mesh_vs, nullptr, 0);
        ctx->PSSetShader(m.mesh_ps, nullptr, 0);
        ctx->PSSetSamplers(0, 1, &m.sampler);
        ID3D11ShaderResourceView* null_srvs[4] = {nullptr, nullptr, nullptr, nullptr};
        ctx->PSSetShaderResources(0, 4, null_srvs);
    }

    // --- Optional floor grid + axes (after opaque, alpha blended, depth write off) -----------
    if (m.show_grid && m.grid_vb != nullptr && m.grid_vertex_count > 0) {
        ctx->IASetInputLayout(m.grid_layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ctx->VSSetShader(m.grid_vs, nullptr, 0);
        ctx->PSSetShader(m.grid_ps, nullptr, 0);
        ctx->OMSetBlendState(m.bs_alpha, blend_factor, 0xFFFFFFFFu);
        ctx->OMSetDepthStencilState(m.ds_ro, 0);
        ID3D11Buffer* gvb = m.grid_vb;
        const UINT gstride = sizeof(GridVertex);
        const UINT goffset = 0;
        ctx->IASetVertexBuffers(0, 1, &gvb, &gstride, &goffset);
        ctx->Draw(static_cast<UINT>(m.grid_vertex_count), 0);
    }

    // --- Pass 2: alpha-blended meshes, sorted back-to-front, depth write off -----------------
    if (!m.deformed.empty()) {
        struct Blended {
            int mesh_slot;
            float depth;
        };
        std::vector<Blended> blended;
        for (std::size_t slot = 0; slot < m.meshes.size(); ++slot) {
            const Impl::GpuMesh& g = m.meshes[slot];
            if (g.alpha_mode != 2) continue;
            float depth = 0.0f;
            if (g.mesh_index >= 0 && static_cast<std::size_t>(g.mesh_index) < m.deformed.size()) {
                const DeformedMesh& d = m.deformed[static_cast<std::size_t>(g.mesh_index)];
                const std::size_t n = d.positions.size() / 3;
                if (n > 0) {
                    float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                    for (std::size_t i = 0; i < n; ++i) {
                        sx += d.positions[i * 3 + 0];
                        sy += d.positions[i * 3 + 1];
                        sz += d.positions[i * 3 + 2];
                    }
                    const float inv = 1.0f / static_cast<float>(n);
                    const float px = (sx * inv - m.center[0]) * m.norm_scale - ex;
                    const float py = (sy * inv - m.center[1]) * m.norm_scale - ey;
                    const float pz = (sz * inv - m.center[2]) * m.norm_scale - ez;
                    // View-space z = dot(p - eye, forward) (R * forward = +Z).
                    depth = px * b.fx + py * b.fy + pz * b.fz;
                }
            }
            blended.push_back({static_cast<int>(slot), depth});
        }
        if (!blended.empty()) {
            std::stable_sort(blended.begin(), blended.end(), [](const Blended& a, const Blended& c) {
                return a.depth > c.depth; // far -> near
            });
            ctx->IASetInputLayout(m.mesh_layout);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(m.mesh_vs, nullptr, 0);
            ctx->PSSetShader(m.mesh_ps, nullptr, 0);
            ctx->OMSetBlendState(m.bs_alpha, blend_factor, 0xFFFFFFFFu);
            ctx->OMSetDepthStencilState(m.ds_ro, 0);
            for (const Blended& item : blended) {
                draw_mesh(m.meshes[static_cast<std::size_t>(item.mesh_slot)]);
            }
        }
    }

    // --- Pass 3: ACT-driven FX (EFF mesh cards / particles / decals) --------------------------
    // Same offscreen target, camera and normalized model space; depth-tested against the scene
    // with depth writes off, alpha/op/additive blending per batch, sorted like the client.
    if (m.fx_system != nullptr && m.show_effects) {
        m.draw_fx(ctx, b, ex, ey, ez, focal, w, h);
    } else {
        m.fx_stats = {};
    }

    // --- Leave state safe for ImGui's DX11 backend: unbind our targets and resources ---------
    ID3D11RenderTargetView* null_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &null_rtv, nullptr);
    ID3D11ShaderResourceView* null_srvs[16] = {};
    ctx->PSSetShaderResources(0, 16, null_srvs);
    ctx->IASetInputLayout(nullptr);
    ctx->VSSetShader(nullptr, nullptr, 0);
    ctx->PSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* null_cbs[3] = {nullptr, nullptr, nullptr};
    ctx->VSSetConstantBuffers(0, 3, null_cbs);
    ctx->PSSetConstantBuffers(0, 3, null_cbs);
}

} // namespace dnt::viewers
