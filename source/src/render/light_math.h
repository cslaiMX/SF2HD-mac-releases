#pragma once
// Shared by the fragment shaders, the Metal check kernel and the CPU comparison.
#ifndef __METAL_VERSION__
#include <cmath>
#include <algorithm>
using float2 = float __attribute__((ext_vector_type(2)));
using float3 = float __attribute__((ext_vector_type(3)));
using float4 = float __attribute__((ext_vector_type(4)));
using std::max;
using std::sqrt;
using std::pow;
using std::exp;
using std::floor;
using std::fabs;
inline float saturate(float x) { return std::clamp(x, 0.f, 1.f); }
inline float clampf(float x, float lo, float hi) { return std::clamp(x, lo, hi); }
inline float fractf(float x) { return x - std::floor(x); }
#else
inline float clampf(float x, float lo, float hi) { return clamp(x, lo, hi); }
inline float fractf(float x) { return fract(x); }
#endif

inline float square(float x) { return x * x; }
inline float attenuation(float distance, float radius, float cutoff) {
    return square(saturate(1.f - square(distance / cutoff))) / (1.f + square(distance / radius));
}
inline float3 normalXY(float x, float y) {
    x = x * 2.f - 1.f;
    y = y * 2.f - 1.f;
    return float3{x, y, sqrt(saturate(1.f - x*x - y*y))};
}
inline float linearChannel(float c) {
    return c <= 0.04045f ? c / 12.92f : pow((c + 0.055f) / 1.055f, 2.4f);
}
inline float srgbChannel(float c) {
    c = max(c, 0.f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * pow(c, 1.f / 2.4f) - 0.055f;
}
inline float3 lin(float3 c) { return float3{linearChannel(c.x), linearChannel(c.y), linearChannel(c.z)}; }
inline float3 srgb(float3 c) { return float3{srgbChannel(c.x), srgbChannel(c.y), srgbChannel(c.z)}; }
inline float3 liftReflect(float3 c, float lift, float bright) {
    if (lift == 1.f && bright == 0.f) return c;
    float l = c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
    return c * (lift + bright * clampf((l - 0.15f) / 0.5f, 0.f, 1.2f));
}
inline float4 seaWave(float u, float q, float t, float4 k0, float4 k1, float2 stz) {
    float4 a = u * k0 + q * k1;
    a.x += t * stz.x;
    a.y += t * stz.y;
    a = float4{fractf(a.x), fractf(a.y), fractf(a.z), fractf(a.w)} * 2.f - 1.f;
    return 4.f * a * (1.f - float4{fabs(a.x), fabs(a.y), fabs(a.z), fabs(a.w)});
}
inline float3 reflectLayer(float3 base, float3 reflected, float amount, float shadow) {
    return base * (1.f - amount) + reflected * (amount * shadow);
}
inline float3 addPools(float3 floor, float3 lamps, float gain, float3 power, float intensity, float shadow) {
    floor += floor * lamps * gain;
    return floor + power * intensity * shadow;
}
inline float3 nviColor(float3 c) { return c * 0.8941176f + 0.1058824f; }
inline float3 nvOutColor(float3 c) { return float3{saturate(c.x * 1.1184211f - 0.1184211f), saturate(c.y * 1.1184211f - 0.1184211f), saturate(c.z * 1.1184211f - 0.1184211f)}; }
inline float3 sumaLuzColor(float3 c, float3 l) {
    float3 sc = float3{saturate(c.x), saturate(c.y), saturate(c.z)};
    return c + (1.f - sc) * (1.f - float3{exp(-l.x), exp(-l.y), exp(-l.z)});
}
inline float spriteEdgeAlpha(float smoothCov) {
    return saturate(0.5f + (smoothCov - 0.5f) / 0.12f / 0.9f);
}
inline float3 tonemapHue(float3 c) {
    float m = max(c.x, max(c.y, c.z));
    float excess = max(m - 0.85f, 0.f);
    float peak = m > 0.85f ? 0.85f + excess / (1.f + excess / 0.15f) : m;
    return c * (peak / max(m, 0.000001f));
}
inline float hexDist(float2 q) {
    float ax = fabs(q.x), ay = fabs(q.y);
    return max(ax * 0.8660254f + ay * 0.5f, ay);
}
inline float blurDisc(float d, float r, float s) {
    if (s < r * 0.5f) return saturate(0.5f - (d - r) / (2.5f * s));
    return (1.f - exp(-r * r / (2.f * s * s))) * exp(-d * d / (2.f * s * s + r * r));
}
inline float3 bisonGrade(float3 c, float dip) {
    if (dip <= 0.f) return c;
    float3 p = srgb(c);
    p = float3{saturate(p.x), saturate(p.y), saturate(p.z)};
    float3 s = p * p * (3.f - 2.f * p);
    p = p + dip * 0.65f * (s - p);
    return lin(p) * (1.f - dip * 0.18f);
}
inline float3 overHUD(float3 world, float4 hud) {
    return hud.xyz + world * (1.f - hud.w);
}
inline float3 fxSatura(float3 e) {
    float m = max(e.x, max(e.y, e.z));
    return e * ((1.f - exp(-m)) / max(m, 1e-6f));
}
inline float4 fxParticle(float2 p, float4 a, float4 b, float4 c, float auxMat) {
    float2 p1 = float2{a.x, a.y}, p0 = float2{a.z, a.w}, d = p1 - p0;
    float r = max(b.x, 0.6f);
    float L2 = d.x * d.x + d.y * d.y;
    float t = L2 > 1e-6f ? saturate(((p.x - p0.x) * d.x + (p.y - p0.y) * d.y) / L2) : 1.f;
    float2 q = p - (p0 + t * d);
    float d2 = q.x * q.x + q.y * q.y;
    if (b.z > 9.5f) {
        float capa = b.z - 10.f;
        float ve = 1.f;
        float core = b.y * exp(-d2 / (r * r));
        if (capa > 0.5f) {
            if ((capa < 2.5f && fabs(auxMat - 2.f) < 0.5f) ||
                (capa > 1.5f && fabs(auxMat - 3.f) < 0.5f)) ve = 0.f;
        }
        return float4{core * c.x, core * c.y, core * c.z, core * b.w} * ve;
    }
    float core, halo;
    if (b.z > 0.5f) {
        core = exp(-d2 / (r * r));
        halo = exp(-d2 / (r * r * 13.f));
    } else {
        float rr = r * (0.45f + 0.55f * t);
        core = exp(-d2 / (rr * rr)) * (0.22f + 0.78f * t);
        float2 qh = p - p1;
        halo = exp(-(qh.x * qh.x + qh.y * qh.y) / (r * r * 11.f));
    }
    float emit = b.y * (core + halo * b.w);
    float cmax = max(c.x, max(c.y, c.z));
    float op = (b.y * cmax < 2.5f ? b.y * cmax : 2.5f) * (1.1f * core + 0.65f * b.w * halo);
    return float4{emit * c.x, emit * c.y, emit * c.z, op};
}
inline float fxWhiteCenter(float2 p, float4 a, float4 b, float4 c) {
    float2 p1 = float2{a.x, a.y}, p0 = float2{a.z, a.w}, d = p1 - p0;
    float r = max(b.x, 0.6f);
    float L2 = d.x * d.x + d.y * d.y;
    float t = L2 > 1e-6f ? saturate(((p.x - p0.x) * d.x + (p.y - p0.y) * d.y) / L2) : 1.f;
    float2 q = p - (p0 + t * d);
    float d2 = q.x * q.x + q.y * q.y;
    float cen;
    if (b.z > 0.5f) {
        cen = exp(-d2 / (r * r * 0.22f));
    } else {
        float rr = r * (0.45f + 0.55f * t);
        cen = exp(-d2 / (rr * rr * 0.16f)) * (0.15f + 0.85f * t);
    }
    return b.y * 0.55f * c.w * cen;
}
inline float3 fxComposite(float3 litSrgb, float4 a0, float a1Alpha, float3 reflRgb, float2 mk, float reflStrength, float dipFactor) {
    float3 o = lin(litSrgb) * dipFactor;
    if (mk.x > 0.0005f && reflStrength > 0.f) {
        float3 sat = float3{saturate(o.x), saturate(o.y), saturate(o.z)};
        o += (1.f - sat) * fxSatura(reflRgb * (reflStrength * mk.x * (0.6f + 0.4f * mk.y)));
    }
    o = float3{saturate(o.x), saturate(o.y), saturate(o.z)} * exp(-a0.w);
    o += (1.f - o) * fxSatura(float3{a0.x, a0.y, a0.z});
    o += (1.f - o) * (1.f - exp(-a1Alpha));
    return srgb(o);
}
struct FxProbe {
    float4 pAux;     // x=px, y=py, z=auxMat, w=dipFactor
    float4 a;        // head xy, tail xy
    float4 b;        // r, I, pl, h
    float4 c;        // cr, cg, cb, w
    float4 litRefl;  // lit sRGB xyz, reflStrength
    float4 reflMk;   // reflRgb xyz, mk.x
    float4 extra;    // mk.y, 0, 0, 0
};
struct FxResult {
    float4 particle;
    float4 satWhite; // satura(particle.rgb), whiteCenter
    float4 comp;     // composite sRGB xyz, 0
};
inline FxResult evaluateFx(FxProbe p) {
    float4 pt = fxParticle(float2{p.pAux.x, p.pAux.y}, p.a, p.b, p.c, p.pAux.z);
    float wc = p.b.z > 9.5f ? 0.f : fxWhiteCenter(float2{p.pAux.x, p.pAux.y}, p.a, p.b, p.c);
    float3 sat = fxSatura(float3{pt.x, pt.y, pt.z});
    float3 comp = fxComposite(float3{p.litRefl.x, p.litRefl.y, p.litRefl.z}, pt, wc,
                              float3{p.reflMk.x, p.reflMk.y, p.reflMk.z},
                              float2{p.reflMk.w, p.extra.x}, p.litRefl.w, p.pAux.w);
    return {pt, float4{sat.x, sat.y, sat.z, wc}, float4{comp.x, comp.y, comp.z, 0.f}};
}
struct Probe {
    float4 distance, normal, base, stage, fighter, lamp, pool, hud, lift, wave;
};
struct Result {
    float4 falloff, normal, decoded, encoded, composed, lifted, wave, extra, special;
};
inline Result evaluate(Probe p) {
    float d = p.distance.x;
    float3 n = normalXY(p.normal.x, p.normal.y);
    float3 base = lin(p.base.xyz);
    float3 liftedStage = liftReflect(p.stage.xyz, p.lift.x, p.lift.y);
    float3 liftedFighter = liftReflect(p.fighter.xyz, p.lift.x, p.lift.y);
    float3 floor = reflectLayer(base, liftedStage, p.stage.w, p.base.w);
    floor = reflectLayer(floor, liftedFighter, p.fighter.w, p.base.w);
    floor = addPools(floor, p.lamp.xyz, p.lamp.w, p.pool.xyz, p.pool.w, p.base.w);
    float3 composite = overHUD(srgb(floor), p.hud);
    float4 w = seaWave(p.lift.z, p.lift.w, p.wave.x,
                       float4{0.0011111111f, -0.0019230769f, 0.0009345794f, 0.0006849315f},
                       float4{2.59f, 3.07f, 0.1f, -0.16f}, float2{p.wave.z, p.wave.w});
    float3 nvr = nvOutColor(nviColor(p.base.xyz));
    float3 sl = sumaLuzColor(p.stage.xyz, p.fighter.xyz);
    float aa = spriteEdgeAlpha(p.base.w);
    float3 tm = tonemapHue(p.lamp.xyz * 1.4f);
    float hd = hexDist(float2{p.base.x * 40.f - 20.f, p.base.y * 30.f - 15.f});
    float bd = blurDisc(d * 0.25f, 30.f, 8.f + p.base.w * 82.f);
    float3 bg = bisonGrade(p.stage.xyz, p.base.w);
    return {float4{attenuation(d, 170.f, 760.f), attenuation(d, 240.f, 1080.f),
                   attenuation(d, 300.f, 1100.f), 0},
            float4{n.x, n.y, n.z, 0}, float4{base.x, base.y, base.z, 0},
            float4{srgbChannel(p.base.x), srgbChannel(p.base.y), srgbChannel(p.base.z), 0},
            float4{composite.x, composite.y, composite.z, 0},
            float4{liftedStage.x, liftedStage.y, liftedStage.z, 0}, w,
            float4{nvr.x, sl.x, sl.y, aa},
            float4{tm.x, hd, bd, bg.x}};
}
