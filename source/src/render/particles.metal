#include <metal_stdlib>
using namespace metal;
#include "light_math.h"

// SF2HD v25h impact particles, special-move sparks and motion trails
// Port of sf2hd/h93-estelas-v1/particulas.hlsl.
typedef texture2d<float> Tex;
constant float2 fxExtent = float2(1536.f, 896.f);
constexpr sampler fxBilinear(filter::linear, address::clamp_to_edge);

struct FxInstance {
    float4 rect; // ax, ay, bx, by (px HD)
    float4 a;    // head xy, tail xy (px HD)
    float4 b;    // radius, intensity, kind (0=spark, 1=arc, >=10=trail+layer), halo/opacity
    float4 c;    // linear rgb, white center weight
};

struct FxOut {
    float4 pos [[position]];
    float4 a;
    float4 b;
    float4 c;
};

struct FxCompUniforms {
    float4 par;    // x=floorY, y=reflMode (0 none, 1 fighters, 2 bison), z=reflStrength, w=ndips
    float4 map;    // x=mapW, y=mapH, z=mapZ (period HD or s2y), w=flags (bit0=acc0, bit1=acc1Rgb, bit2=acc1Alpha)
    float4 dip[4]; // x, y (px HD), strength, 1/radius^2
    float4 rect;   // x0, y0, x1, y1 (px HD bounding box)
};

float4 fxTexel(Tex t, float2 h) {
    return t.read(uint2(clamp(h, float2(0.f), fxExtent - 1.f)));
}

vertex FxOut fx_vs(uint vid [[vertex_id]], uint iid [[instance_id]],
                   constant FxInstance* instances [[buffer(0)]]) {
    FxInstance inst = instances[iid];
    float cx = (vid & 1) ? inst.rect.z : inst.rect.x;
    float cy = (vid & 2) ? inst.rect.w : inst.rect.y;
    FxOut out;
    out.pos = float4(cx / 768.0f - 1.0f, 1.0f - cy / 448.0f, 0.0f, 1.0f);
    out.a = inst.a;
    out.b = inst.b;
    out.c = inst.c;
    return out;
}

vertex float4 fx_comp_vs(uint vid [[vertex_id]], constant FxCompUniforms& u [[buffer(0)]]) {
    float cx = (vid & 1) ? u.rect.z : u.rect.x;
    float cy = (vid & 2) ? u.rect.w : u.rect.y;
    return float4(cx / 768.0f - 1.0f, 1.0f - cy / 448.0f, 0.0f, 1.0f);
}

fragment float4 fx_ps(FxOut in [[stage_in]], Tex aux [[texture(0)]]) {
    float2 h = floor(in.pos.xy);
    float2 p = h + 0.5f;
    float auxMat = 0.0f;
    if (in.b.z > 9.5f && (in.b.z - 10.0f) > 0.5f) {
        auxMat = fxTexel(aux, h).a * 255.0f;
    }
    return fxParticle(p, in.a, in.b, in.c, auxMat);
}

fragment float4 fxb_ps(FxOut in [[stage_in]]) {
    float2 p = floor(in.pos.xy) + 0.5f;
    return float4(0.0f, 0.0f, 0.0f, fxWhiteCenter(p, in.a, in.b, in.c));
}

float2 piso(constant FxCompUniforms& u, Tex rows, Tex map, float2 h) {
    if (u.par.y > 1.5f) {
        float rowf = (h.y + 0.5f) / 4.0f - 0.5f;
        float r0 = clamp(floor(rowf), 0.0f, 223.0f);
        float r1 = min(r0 + 1.0f, 223.0f);
        float t = saturate(rowf - r0);
        float x = mix(rows.read(uint2(uint(r0), 0)).x, rows.read(uint2(uint(r1), 0)).x, t);
        float2 uv = float2(h.x + 4.0f * x, h.y + 4.0f * u.map.z);
        if (uv.x < 0.0f || uv.y < 0.0f || uv.x >= u.map.x || uv.y >= u.map.y) return float2(0.0f);
        return float2(map.sample(fxBilinear, (uv + 0.5f) / u.map.xy, level(0)).r, 0.0f);
    }
    float r = floor(h.y / 4.0f);
    float4 ri = rows.read(uint2(uint(clamp(int(r), 0, 255)), 0));
    if (ri.z < 0.5f) return float2(0.0f);
    float u0 = h.x + 4.0f * ri.x;
    if (u.map.z > 0.0f && u0 >= u.map.z) u0 -= u.map.z;
    float v0 = 4.0f * ri.y + (h.y - 4.0f * r);
    if (u0 < 0.0f || u0 >= u.map.x || v0 < 0.0f || v0 >= u.map.y) return float2(0.0f);
    float3 mk = map.sample(fxBilinear, float2((u0 + 0.5f) / u.map.x, (v0 + 0.5f) / u.map.y), level(0)).rgb;
    return float2(mk.r * mk.b, mk.g);
}

fragment float4 comp_ps(float4 pos [[position]], constant FxCompUniforms& u [[buffer(0)]],
                        Tex litTex [[texture(0)]], Tex acc0Tex [[texture(1)]], Tex acc1Tex [[texture(2)]],
                        Tex rowsTex [[texture(3)]], Tex mapTex [[texture(4)]]) {
    float2 h = floor(pos.xy);
    int flags = int(u.map.w + 0.5f);
    float dipFactor = 1.0f;
    int nd = int(u.par.w + 0.5f);
    for (int k = 0; k < 4; ++k) {
        if (k < nd) {
            float4 dp = u.dip[k];
            float2 q = h + 0.5f - dp.xy;
            dipFactor *= 1.0f - dp.z * exp(-dot(q, q) * dp.w);
        }
    }
    float4 a0 = (flags & 1) ? fxTexel(acc0Tex, h) : float4(0.0f);
    float4 a1 = (flags & 6) ? fxTexel(acc1Tex, h) : float4(0.0f);
    float3 rf = float3(0.0f);
    float2 mk = float2(0.0f);
    if ((flags & 2) && u.par.y > 0.5f && h.y >= u.par.x) {
        mk = piso(u, rowsTex, mapTex, h);
        if (mk.x > 0.0005f) {
            const float W[5] = { 0.1592f, 0.1470f, 0.1156f, 0.0775f, 0.0443f };
            rf = a1.rgb * W[0];
            for (int j = 1; j < 5; ++j) {
                rf += (fxTexel(acc1Tex, h + float2(0.0f, 2.0f * j)).rgb +
                       fxTexel(acc1Tex, h - float2(0.0f, 2.0f * j)).rgb) * W[j];
            }
            rf *= 1.0f / 0.928f;
        }
    }
    float a1a = (flags & 4) ? a1.a : 0.0f;
    float3 litRgb = fxTexel(litTex, h).rgb;
    return float4(fxComposite(litRgb, a0, a1a, rf, mk, u.par.z, dipFactor), 1.0f);
}

kernel void checkFxMath(device const FxProbe* in [[buffer(0)]],
                        device FxResult* out [[buffer(1)]],
                        uint id [[thread_position_in_grid]]) {
    out[id] = evaluateFx(in[id]);
}
