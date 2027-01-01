#include <metal_stdlib>
using namespace metal;
#include "light_math.h"

// Guile airbase dedicated lighting pipeline (sf2hd/h171-guile-luz-v9-filo/luz.hlsl, v30f).
struct Uniforms { float4 c[96]; };
typedef texture2d<float> Tex;

constant float2 extent = float2(1536, 896);
constant float GROUND_Y = 982.f;
constant float D0 = 900.f;
constant float Z_PLANE = -295.832f;
constant float Z_FENCE = -73.5017f;
constant float3 LUM = float3(0.2126f, 0.7152f, 0.0722f);
constant float3 HADO_BLUE = float3(0.16f, 0.38f, 1.f);
constant float3 SUN_COL = float3(1.f, 0.62f, 0.30f);
constant float SUN_R = 30.f;
constant float FIELD_RANGE = 12.f;
constant float3 SUN_DIR = float3(0.62f, 0.22f, -0.75f);
constant float3 RIM_COL = float3(1.f, 0.50f, 0.14f);
constant float3 AMB_PROPS = float3(0.36f, 0.30f, 0.42f);
constant float3 SUN_PROPS_COL = float3(1.f, 0.6f, 0.3f);
constant float FONDO = 0.800f;
constant float3 FILO_COL = float3(1.f, 0.66f, 0.30f);
constant float FILO_W = 15.f;
constant float FILO_E = 1.f;
constant float FILO_S = 0.5f;
constant float FILO_IN = 0.01725f;
constexpr sampler bilinear(filter::linear, address::clamp_to_edge);

vertex float4 fullscreen(uint id [[vertex_id]]) {
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
}

float4 pixel(Tex t, float2 h) {
    return t.read(uint2(clamp(floor(h + 0.5f), float2(0.f), extent - 1.f)));
}
float4 sampleTex(Tex t, float2 texel) {
    return t.sample(bilinear, (texel + 0.5f) / float2(t.get_width(), t.get_height()), level(0));
}
int material(float4 aux) { return int(aux.a * 255.f + 0.5f); }
float4 lzAt(Tex rows, int i) { return rows.read(uint2(uint(224 + i), 0)); }
float4 lcAt(Tex rows, int i) { return rows.read(uint2(uint(240 + i), 0)); }
float3 lcolAt(Tex rows, int i) {
    float4 lc = lcAt(rows, i);
    return lc.w > 0.5f ? lc.rgb : HADO_BLUE;
}

float2 rowdata(Tex rows, float hy) {
    float rowf = (hy + 0.5f) / 4.f - 0.5f;
    float r0 = clamp(floor(rowf), 0.f, 223.f);
    float r1 = min(r0 + 1.f, 223.f);
    float t = saturate(rowf - r0);
    float4 a = rows.read(uint2(uint(r0), 0));
    float4 b = rows.read(uint2(uint(r1), 0));
    return mix(a.xy, b.xy, t);
}

float2 planeUV(constant Uniforms& u, Tex planeG2, float hx, float hy) {
    float uu = hx + u.c[6].y;
    float v = hy + 4.f * u.c[0].z;
    float k = u.c[1].w;
    float s = (sampleTex(planeG2, float2(uu, v)).b * 2.f - 1.f) * FIELD_RANGE;
    float u1 = uu + s * k;
    s = (sampleTex(planeG2, float2(u1, v)).b * 2.f - 1.f) * FIELD_RANGE;
    return float2(uu + s * k, v);
}

float frontAlpha(constant Uniforms& u, Tex rows, Tex strip, Tex plane, Tex planeG2, float hx, float hy) {
    float2 rd = rowdata(rows, hy);
    float2 us2 = float2(hx + 4.f * rd.x, hy + 4.f * u.c[0].z);
    float sa = us2.y < 200.f ? sampleTex(strip, us2).a : 0.f;
    float pa = sampleTex(plane, planeUV(u, planeG2, hx, hy)).a;
    return 1.f - (1.f - sa) * (1.f - pa);
}

void bgLight(constant Uniforms& u, Tex rows, thread float3& E, thread float3& Sp, float3 n, float3 P, float spec) {
    int nl = int(u.c[2].w);
    for (int i = 0; i < nl; ++i) {
        float4 lz = lzAt(rows, i);
        float3 v = float3(lz.x - P.x, -(lz.y - P.y), 45.f - P.z);
        float d = length(v) + 1e-4f;
        if (d < 760.f) {
            float3 lv = v / d;
            float att = attenuation(d, 320.f, 760.f);
            float ndl = saturate((dot(n, lv) + 0.15f) / 1.15f);
            float k = att * lz.z * 1.4f;
            float3 lc = lcolAt(rows, i);
            E += ndl * k * lc;
            if (spec > 0.f) {
                float3 H = normalize(lv + float3(0.f, 0.f, 1.f));
                Sp += pow(saturate(dot(n, H)), 24.f) * k * spec * lc;
            }
        }
    }
}

float3 applyBgLight(constant Uniforms& u, Tex rows, float3 alb, float3 n, float3 P, float spec) {
    float3 E = float3(0.f), Sp = float3(0.f);
    bgLight(u, rows, E, Sp, n, P, spec);
    return (alb * E + Sp * (0.3f + alb)) * FONDO;
}

float glintCore(constant Uniforms& u, Tex plane, Tex planeG1, Tex planeG2, float hx, float hy, float X, float Y) {
    float2 uv = planeUV(u, planeG2, hx, hy);
    float4 g1 = sampleTex(planeG1, uv);
    float4 g2 = sampleTex(planeG2, uv);
    float a = sampleTex(plane, uv).a;
    if (a <= 0.f || (g1.a <= 0.01f && g2.r <= 0.01f)) return 0.f;
    float3 rawN = g1.rgb * 2.f - 1.f;
    float nlen = length(rawN);
    float3 N = nlen > 1e-6f ? rawN / nlen : float3(0.f, 0.f, 1.f);
    float3 V = normalize(float3(960.f - X, -(540.f - Y), 2400.f));
    float3 H = normalize(V + normalize(float3(0.8f, 0.3f, 0.3f)));
    float nh = pow(saturate(dot(N, H)), 60.f);
    float t = saturate((nh - 0.22f) / (0.85f - 0.22f));
    float g = g1.a * t * t * (3.f - 2.f * t) * 5.f;
    float ds = g2.g - u.c[6].x;
    float prof = exp(-square(ds / 0.035f)) + 0.55f * exp(-max(-ds, 0.f) / 0.16f) * (ds < 0.f ? 1.f : 0.f);
    return (g + g2.r * prof * 3.2f) * a;
}

float3 sunSky(constant Uniforms& u, float3 c, float X, float Y) {
    float d = length(float2(X, Y) - u.c[2].xy);
    float disc = saturate((SUN_R - d) / 2.f + 0.5f);
    float halo = 0.8f * exp(-square(d / (SUN_R * 2.f)))
               + 0.25f * exp(-square(d / (SUN_R * 6.f)))
               + 0.08f * exp(-square(d / (SUN_R * 14.f)));
    c = c * (1.f - disc) + disc * float3(1.f, 0.93f, 0.78f) * 6.f;
    return c + halo * SUN_COL * 1.1f;
}

float3 sunFlare(constant Uniforms& u, float X, float Y, float vis) {
    if (vis <= 0.002f) return float3(0.f);
    float2 p = float2(X, Y), s = u.c[2].xy;
    float d = length(p - s);
    float3 o = (blurDisc(d, SUN_R, 8.f) * 2.5f + blurDisc(d, SUN_R, 30.f) * 5.f + blurDisc(d, SUN_R, 90.f) * 16.f) * vis * SUN_COL * 0.9f;
    float dy = Y - s.y;
    if (abs(dy) <= 30.f)
        o += exp(-square(dy / 7.f)) * exp(-abs(X - s.x) / 420.f) * 0.55f * vis * float3(1.f, 0.55f, 0.35f);
    float star = 0.f;
    for (int k = 0; k < 3; ++k) {
        float a = float(k) * 1.0471976f;
        float2 dir = float2(cos(a), -sin(a));
        float2 q = p - s;
        float t = dot(q, dir), w = dot(q, float2(-dir.y, dir.x));
        if (abs(t) < 260.f && abs(w) < 260.f)
            star += exp(-abs(t) / 70.f) * 0.75f * exp(-w * w / (2.f * 2.4f * 2.4f));
    }
    o += star * 1.2f * vis * float3(1.f, 0.8f, 0.55f);
    return o;
}

float3 lensFlares(constant Uniforms& u, float X, float Y, float vis) {
    if (u.c[9].x <= 0.f) return float3(0.f);
    float2 s = u.c[2].xy, c = float2(960.f, 540.f), p = float2(X, Y);
    float2 outv = max(float2(0.f) - s, s - float2(1920.f, 1080.f));
    float dout = length(max(outv, float2(0.f)));
    float I = u.c[9].x * max(vis, 0.6f * saturate(dout / 150.f)) * exp(-dout / max(u.c[9].z, 1.f));
    if (I <= 0.002f) return float3(0.f);
    float3 o = float3(0.f);
    float2 q;
    q = p - (s + (c - s) * 0.42f);
    if (u.c[9].y > 0.5f && dot(q, q) < 1549.f) {
        float hd = hexDist(q);
        o += saturate((34.f - hd) / 6.12f) * (0.55f + 0.45f * saturate(hd / 34.f)) * 0.0700f * float3(1.00f, 0.62f, 0.30f);
    }
    q = p - (s + (c - s) * 0.62f);
    if (u.c[9].y > 1.5f && dot(q, q) < 4900.f)
        o += saturate((70.f - length(q)) / 24.50f) * 0.0350f * float3(0.95f, 0.45f, 0.25f);
    q = p - (s + (c - s) * 0.86f);
    if (u.c[9].y > 2.5f && dot(q, q) < 648.6f) {
        float hd = hexDist(q);
        o += saturate((22.f - hd) / 3.96f) * (0.55f + 0.45f * saturate(hd / 22.f)) * 0.0800f * float3(1.00f, 0.78f, 0.45f);
    }
    q = p - (s + (c - s) * 1.18f);
    if (u.c[9].y > 3.5f && dot(q, q) < 3623.4f) {
        float hd = hexDist(q);
        o += saturate((52.f - hd) / 9.36f) * (0.55f + 0.45f * saturate(hd / 52.f)) * 0.0500f * float3(0.75f, 0.50f, 0.70f);
    }
    q = p - (s + (c - s) * 1.36f);
    if (u.c[9].y > 4.5f && dot(q, q) < 20880.f)
        o += exp(-square((length(q) - 120.f) / 7.20f)) * 0.0350f * float3(1.00f, 0.60f, 0.35f);
    q = p - (s + (c - s) * 1.55f);
    if (u.c[9].y > 5.5f && dot(q, q) < 256.f)
        o += saturate((16.f - length(q)) / 5.60f) * 0.0900f * float3(1.00f, 0.85f, 0.55f);
    q = p - (s + (c - s) * 1.78f);
    if (u.c[9].y > 6.5f && dot(q, q) < 10854.f) {
        float hd = hexDist(q);
        o += saturate((90.f - hd) / 16.20f) * (0.55f + 0.45f * saturate(hd / 90.f)) * 0.0300f * float3(0.60f, 0.45f, 0.75f);
    }
    q = p - (s + (c - s) * 2.05f);
    if (u.c[9].y > 7.5f && dot(q, q) < 1600.f)
        o += saturate((40.f - length(q)) / 14.00f) * 0.0450f * float3(1.00f, 0.55f, 0.30f);
    float dy = Y - s.y;
    if (abs(dy) < 32.f)
        o += exp(-square(dy / 10.f)) * exp(-abs(X - s.x) / 650.f) * 0.10f * float3(1.f, 0.6f, 0.35f);
    return o * I;
}

float ownPt(Tex fg, Tex aux, float2 h, int mat) {
    return material(pixel(aux, h)) == mat ? pixel(fg, h).a : 0.f;
}
float ownAlpha(Tex fg, Tex aux, float2 p, int mat) {
    float2 b = floor(p), t = p - b;
    return mix(mix(ownPt(fg, aux, b, mat), ownPt(fg, aux, b + float2(1, 0), mat), t.x),
               mix(ownPt(fg, aux, b + float2(0, 1), mat), ownPt(fg, aux, b + float2(1, 1), mat), t.x), t.y);
}
float edgeSoft(Tex fg, Tex aux, float2 h, int mat) {
    float2 offsets[] = {float2(2.5f, 0), float2(0, 2.5f), float2(1.8f, 1.8f), float2(1.8f, -1.8f)};
    float sum = 0.f;
    for (int i = 0; i < 4; ++i)
        sum += ownAlpha(fg, aux, h + offsets[i], mat) + ownAlpha(fg, aux, h - offsets[i], mat);
    return sum * 0.125f;
}
float fpt(Tex aux, float2 h) { int m = material(pixel(aux, h)); return (m == 2 || m == 3) ? 1.f : 0.f; }
float fcov(Tex aux, float2 p) {
    float2 b = floor(p), t = p - b;
    float4 m = float4(fpt(aux, b), fpt(aux, b + float2(1, 0)),
                      fpt(aux, b + float2(0, 1)), fpt(aux, b + float2(1, 1)));
    float2 x = mix(m.xz, m.yw, t.x);
    return mix(x.x, x.y, t.y);
}
float2 gradf(Tex aux, float2 h) {
    return float2(fpt(aux, h + float2(2, 0)) - fpt(aux, h - float2(2, 0)),
                  fpt(aux, h + float2(0, 2)) - fpt(aux, h - float2(0, 2)));
}

float rimSide(float3 N, float3 L, float2 grad, float soft, float widthHd) {
    float2 d = float2(L.x, -L.y);
    float nrm = length(d) + 1e-4f;
    d /= nrm;
    float2 ns = length(grad) > 1e-3f ? -normalize(grad) : d;
    float nmap = N.x * d.x + (-N.y) * d.y;
    float facing = saturate(0.6f * dot(ns, d) + 0.4f * nmap);
    float dd = (soft - 0.5f) / 0.12f;
    float s = widthHd / 3.2f;
    return pow(facing, 1.5f) * saturate(nrm) * exp(-square((dd - 1.4f * s) / (1.35f * s))) * 1.15f * step(0.38f, soft);
}

float3 topLight(constant Uniforms& u, float3 N, float3 amb) {
    float nu = dot(N, u.c[27].xyz);
    return max(1.f - amb, float3(0.f)) * u.c[26].w * smoothstep(u.c[27].w, u.c[28].x, nu) + u.c[26].rgb * saturate(nu);
}

float2 filoMedio(Tex aux, float2 h, int mat, float3 N, float3 L) {
    float nr = length(L.xy) + 1e-4f;
    float2 d = float2(L.x, -L.y) / nr;
    float s = 0.f;
    float nm = N.x * d.x - N.y * d.y;
    for (int k = 1; k <= 12; ++k) {
        float2 side = float2(-d.y, d.x) * (float(k & 1) - 0.5f) * 0.9f;
        float2 p = floor(h + 0.5f + (d + side) * (float(k) * FILO_W / 12.f));
        s += (13.f - float(k)) * (material(pixel(aux, p)) == mat ? 1.f : 0.f);
    }
    float r = (1.f - s / 78.f) * (0.35f + 0.65f * saturate(nm + 0.35f));
    return float2(r, FILO_IN * pow(saturate(0.6f + 0.4f * nm), 1.5f) * saturate(nr));
}

float3 shadeFighter(constant Uniforms& u, Tex fg, Tex aux, Tex rows, float3 alb, float3 N, float Z,
                    float X, float Y, float2 h, int mat, float3 amb) {
    float4 cz = float4(ownPt(fg, aux, h + float2(3, 0), mat), ownPt(fg, aux, h - float2(3, 0), mat),
                       ownPt(fg, aux, h + float2(0, 3), mat), ownPt(fg, aux, h - float2(0, 3), mat));
    float4 ce = float4(ownPt(fg, aux, h + float2(2, 2), mat), ownPt(fg, aux, h - float2(2, 2), mat),
                       ownPt(fg, aux, h + float2(2, -2), mat), ownPt(fg, aux, h - float2(2, -2), mat));
    float2 grad = cz.xz - cz.yw;
    float soft = (u.c[2].w > 0.5f && dot(cz + ce, float4(1.f)) < 7.99f) ? edgeSoft(fg, aux, h, mat) : 1.f;
    float3 E = amb + topLight(u, N, amb), spec = float3(0.f);
    float3 L = normalize(SUN_DIR);
    float diff = saturate((dot(N, L) + 0.25f) / 1.25f);
    float2 fm = filoMedio(aux, h, mat, N, L);
    E += (diff + fm.y * 4.f) * 0.55f * RIM_COL + fm.x * FILO_E * 2.3f * FILO_COL;
    spec += fm.y * 4.f * 0.55f * 2.f * RIM_COL + fm.x * fm.x * FILO_S * 1.2f * FILO_COL;
    int nl = int(u.c[2].w);
    if (nl > 0) {
        float3 cen = float3(0.f);
        float tot = 0.f;
        for (int j = 0; j < nl; ++j) {
            float4 lz = lzAt(rows, j);
            cen += float3(lz.xy, 45.f) * lz.z;
            tot += lz.z;
        }
        cen /= max(tot, 1e-4f);
        float3 vc = float3(cen.x - X, -(cen.y - Y), cen.z - Z);
        float rc = rimSide(N, normalize(vc), grad, soft, 3.2f);
        for (int i = 0; i < nl; ++i) {
            float4 lz = lzAt(rows, i);
            float3 v = float3(lz.x - X, -(lz.y - Y), 45.f - Z);
            float d = length(v) + 1e-4f;
            float3 lv = v / d;
            float att = attenuation(d, 170.f, 760.f);
            float df = saturate((dot(N, lv) + 0.25f) / 1.25f);
            float k = att * lz.z;
            float3 lc = lcolAt(rows, i);
            E += (df + rc) * k * lc;
            spec += rc * k * 0.12f * lc;
        }
    }
    return alb * E + spec;
}

float3 shadeProp(constant Uniforms& u, Tex fg, Tex aux, Tex rows, float3 alb, float3 N, float Z,
                 float X, float Y, float2 h) {
    float4 cz = float4(ownPt(fg, aux, h + float2(3, 0), 4), ownPt(fg, aux, h - float2(3, 0), 4),
                       ownPt(fg, aux, h + float2(0, 3), 4), ownPt(fg, aux, h - float2(0, 3), 4));
    float4 ce = float4(ownPt(fg, aux, h + float2(2, 2), 4), ownPt(fg, aux, h - float2(2, 2), 4),
                       ownPt(fg, aux, h + float2(2, -2), 4), ownPt(fg, aux, h - float2(2, -2), 4));
    float2 grad = cz.xz - cz.yw;
    float soft = dot(cz + ce, float4(1.f)) < 7.99f ? edgeSoft(fg, aux, h, 4) : 1.f;
    float3 E = AMB_PROPS, spec = float3(0.f);
    float3 L = normalize(SUN_DIR);
    float diff = saturate((dot(N, L) + 0.35f) / 1.35f);
    float r = rimSide(N, L, grad, soft, 2.4f) * 1.6f;
    E += (diff + r) * 0.55f * SUN_PROPS_COL;
    spec += r * 0.55f * 0.08f * SUN_PROPS_COL;
    int nl = int(u.c[2].w);
    for (int i = 0; i < nl; ++i) {
        float4 lz = lzAt(rows, i);
        float3 v = float3(lz.x - X, -(lz.y - Y), 45.f - Z_FENCE - Z);
        float d = length(v) + 1e-4f;
        float3 lv = v / d;
        float att = attenuation(d, 170.f, 760.f);
        float df = saturate((dot(N, lv) + 0.35f) / 1.35f);
        E += df * att * lz.z * 1.4f * FONDO * lcolAt(rows, i);
    }
    return alb * E + spec;
}

float3 fxGlow(constant Uniforms& u, Tex fg, Tex aux, Tex rows, float2 h, float X, float Y, float fxa) {
    float3 o = float3(0.f);
    if (h.x >= u.c[3].x - 24.f && h.x <= u.c[3].z + 24.f &&
        h.y >= u.c[3].y - 24.f && h.y <= u.c[3].w + 24.f) {
        float3 acc = float3(0.f);
        for (int k = 0; k < 12; ++k) {
            float odd = float(k & 1);
            float a = float(k) * 0.5235988f + odd * 0.26f;
            float r = odd > 0.5f ? 13.f : 6.f;
            float2 q = h + float2(cos(a), sin(a)) * r;
            if (material(pixel(aux, q)) == 5) {
                float4 f = pixel(fg, q);
                float3 l = lin(saturate(f.rgb / max(f.a, 1e-3f))) * f.a * f.a;
                float g = (l.r + l.g + l.b) / 3.f;
                acc += max(g + (l - g) * 1.6f, float3(0.f));
            }
        }
        o += (acc / 12.f) * 0.7f;
    }
    int nl = int(u.c[2].w);
    float ownc = 0.f;
    for (int i = 0; i < nl; ++i) {
        float4 lz = lzAt(rows, i);
        float4 lc = lcAt(rows, i);
        ownc = max(ownc, lc.w);
        float d2 = square(X - lz.x) + square(Y - lz.y);
        if (d2 < 120000.f) {
            float E = lz.w * u.c[8].w;
            float3 col = lc.w > 0.5f ? lc.rgb : u.c[8].rgb;
            o += E * (0.9f * exp(-d2 / (2.f * 900.f)) / (6.2831853f * 900.f)
                    + 0.5f * exp(-d2 / (2.f * 4900.f)) / (6.2831853f * 4900.f)) * col;
        }
    }
    return o * (1.f - mix(0.75f, 1.f, saturate(ownc)) * fxa) * u.c[7].y;
}

fragment float4 sunvisPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                           Tex rows [[texture(0)]], Tex strip [[texture(1)]],
                           Tex plane [[texture(2)]], Tex planeG2 [[texture(3)]]) {
    (void)pos;
    float acc = 0.f, wsum = 0.f;
    float2 s = float2(u.c[2].x / 1.25f, (u.c[2].y + 20.f) / 1.25f);
    float rh = SUN_R / 1.25f;
    for (int j = 0; j < 10; ++j)
        for (int i = 0; i < 10; ++i) {
            float2 o = (float2(float(i), float(j)) + 0.5f) / 10.f * 2.f - 1.f;
            float2 p = s + o * (rh + 2.f);
            float d = length(o * (rh + 2.f)) * 1.25f;
            float w = saturate((SUN_R - d) / 2.f + 0.5f);
            if (w <= 0.f) continue;
            float onscreen = (p.y >= 0.f && p.y < 896.f) ? 1.f : 0.f;
            acc += w * onscreen * (1.f - frontAlpha(u, rows, strip, plane, planeG2, p.x, p.y));
            wsum += w;
        }
    return float4(acc / max(wsum, 1e-3f), 0.f, 0.f, 1.f);
}

fragment float4 glintPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                          Tex plane [[texture(0)]], Tex planeG1 [[texture(1)]], Tex planeG2 [[texture(2)]]) {
    float2 h = floor(pos.xy);
    return float4(glintCore(u, plane, planeG1, planeG2, h.x, h.y, h.x * 1.25f, h.y * 1.25f - 20.f), 0.f, 0.f, 1.f);
}

fragment float4 glqPass(float4 pos [[position]], Tex blurIn [[texture(0)]]) {
    float2 P = floor(pos.xy) * 4.f;
    float a = 0.f;
    for (int i = 0; i < 4; ++i) {
        float2 uv = (P + float2((i & 1) ? 3.f : 1.f, i > 1 ? 3.f : 1.f)) / extent;
        a += blurIn.sample(bilinear, uv, level(0)).r;
    }
    return float4(a * 0.25f, a * 0.25f, 0.f, 1.f);
}

float2 glqBlur(Tex blurIn, float2 posXY, float2 dir) {
    float2 P = floor(posXY) + 0.5f;
    float2 sz = float2(blurIn.get_width(), blurIn.get_height());
    float2 lim = sz - 0.5f;
    float a6 = 0.f, w6 = 0.f, a18 = 0.f, w18 = 0.f;
    for (int i = -9; i <= 9; ++i) {
        float d = float(i) * 4.f;
        float2 v = blurIn.sample(bilinear, clamp(P + dir * float(i), float2(0.5f), lim) / sz, level(0)).rg;
        float k18 = exp(-d * d / (2.f * (14.4f * 14.4f - 1.5f)));
        a18 += v.g * k18;
        w18 += k18;
        if (abs(d) <= 16.f) {
            float k6 = exp(-d * d / (2.f * (4.8f * 4.8f - 1.5f)));
            a6 += v.r * k6;
            w6 += k6;
        }
    }
    return float2(a6 / w6, a18 / w18);
}
fragment float4 glqhPass(float4 pos [[position]], Tex blurIn [[texture(0)]]) {
    return float4(glqBlur(blurIn, pos.xy, float2(1.f, 0.f)), 0.f, 1.f);
}
fragment float4 glqvPass(float4 pos [[position]], Tex blurIn [[texture(0)]]) {
    return float4(glqBlur(blurIn, pos.xy, float2(0.f, 1.f)), 0.f, 1.f);
}

fragment float4 guileMainPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
    Tex fgTex [[texture(0)]], Tex auxTex [[texture(1)]], Tex rows [[texture(2)]],
    Tex sky [[texture(3)]], Tex strip [[texture(4)]], Tex floorTex [[texture(5)]], Tex floorN [[texture(6)]],
    Tex plane [[texture(7)]], Tex planeND [[texture(8)]], Tex planeG1 [[texture(9)]], Tex planeG2 [[texture(10)]],
    Tex fence [[texture(11)]], Tex fenceN [[texture(12)]], Tex sunVis [[texture(13)]], Tex glowTex [[texture(14)]]) {
    float2 h = floor(pos.xy);
    float hx = h.x, hy = h.y;
    float X = hx * 1.25f, Y = hy * 1.25f - 20.f;
    float2 rd = rowdata(rows, hy);
    float vis = sunVis.read(uint2(0, 0)).r;
    float fade = pow(max(u.c[1].y, 0.f), 2.2f);

    // 1) Sky (Scroll1)
    float2 us = float2(hx + 4.f * u.c[0].x, clamp(hy + 4.f * u.c[0].y, 0.f, 895.f));
    float3 c = lin(sampleTex(sky, us).rgb);
    // 2) Sun disc + sky halo
    c = sunSky(u, c, X, Y);
    // 3) Cloud strip (Scroll2 top 200 HD rows)
    float2 us2 = float2(hx + 4.f * rd.x, hy + 4.f * u.c[0].z);
    if (us2.y < 200.f) {
        float4 st = sampleTex(strip, us2);
        c = c * (1.f - st.a) + lin(st.rgb) * st.a;
    }
    // 4) Floor (Scroll2 with rowscroll)
    float4 fl = sampleTex(floorTex, us2);
    if (fl.a > 0.f) {
        float3 alb = lin(fl.rgb);
        float3 col = alb;
        if (u.c[2].w > 0.f) {
            float3 n = sampleTex(floorN, us2).rgb * 2.f - 1.f;
            col += applyBgLight(u, rows, alb, n, float3(X, GROUND_Y, D0 * (1.f - 1.f / max(rd.y, 0.3f))), 0.25f);
        }
        c = c * (1.f - fl.a) + col * fl.a;
    }
    // 5) Jet (Scroll2 row 100 + volume shift) with metallic glints
    float2 up = planeUV(u, planeG2, hx, hy);
    float4 pl = sampleTex(plane, up);
    float3 plc = lin(pl.rgb) * pl.a;
    if (pl.a > 0.f && u.c[2].w > 0.f) {
        float4 nd = sampleTex(planeND, up);
        plc += applyBgLight(u, rows, lin(pl.rgb), nd.rgb * 2.f - 1.f, float3(X, Y, Z_PLANE + (nd.a - 0.5f) * 140.f), 0.8f) * pl.a;
    }
    float gcore = glintCore(u, plane, planeG1, planeG2, hx, hy, X, Y);
    plc += gcore * float3(1.f, 0.86f, 0.66f);
    float2 gb = glowTex.sample(bilinear, (h + 0.5f) * 0.25f / float2(glowTex.get_width(), glowTex.get_height()), level(0)).rg;
    plc += (gb.r * 0.9f + gb.g * 0.6f) * float3(1.f, 0.70f, 0.42f);
    c = c * (1.f - pl.a) + plc;
    // 6) Fence (Scroll3)
    float2 uf = float2(hx + 4.f * u.c[0].w, hy + 4.f * u.c[1].x);
    if (uf.x >= 0.f && uf.y >= 0.f && uf.x < float(fence.get_width()) && uf.y < float(fence.get_height())) {
        float4 fe = sampleTex(fence, uf);
        if (fe.a > 0.f) {
            float3 alb = lin(fe.rgb), col = alb;
            if (u.c[2].w > 0.f)
                col += applyBgLight(u, rows, alb, sampleTex(fenceN, uf).rgb * 2.f - 1.f, float3(X, Y, Z_FENCE), 0.3f);
            c = c * (1.f - fe.a) + col * fe.a;
        }
    }
    c *= fade;

    // 7) CPU foreground canvas (premultiplied sRGB)
    float4 fg = pixel(fgTex, h);
    float4 ax = pixel(auxTex, h);
    int mat = material(ax);
    float a = fg.a;
    float3 alb = a > 0.f ? lin(saturate(fg.rgb / max(a, 1e-3f))) : float3(0.f);
    float3 N = normalXY(ax.r, ax.g);
    if (mat == 4 && a > 0.f)
        c = c * (1.f - a) + shadeProp(u, fgTex, auxTex, rows, alb, N, (ax.b - 0.5f) * 30.f, X, Y, h) * a;
    if (Y >= 780.f) {
        float g = exp(-(Y - 780.f) / 260.f) * exp(-square((X - u.c[2].x) / 380.f)) * 0.22f
                * ((mat == 4 && a > 0.f) ? saturate((Y - 780.f) / 60.f) : 1.f);
        c += g * (0.2f + dot(c, LUM)) * SUN_COL;
    }
    if (u.c[7].x > 0.f) {
        float dx = abs(X - u.c[6].w), dy = abs(Y - (GROUND_Y + 10.f));
        float gx = saturate(0.5f + (201.6f - dx) / (2.5f * 26.f));
        float gy = saturate(0.5f + (38.4f - dy) / (2.5f * 26.f));
        float gg = gx * gy * gx * gy * (3.f - 2.f * gx) * (3.f - 2.f * gy);
        float3 c0 = c;
        float I = u.c[7].x, k = saturate(gg * min(I, 1.5f) / 1.5f), lf = dot(c, LUM);
        c = c * (1.f - 0.6f * k) + lf * 0.36f * k;
        float3 pc = float3(0.f);
        float pw = 0.f;
        int npl = int(u.c[2].w);
        for (int q = 0; q < npl; ++q) {
            float4 lz = lzAt(rows, q);
            pc += lcolAt(rows, q) * lz.z;
            pw += lz.z;
        }
        c += gg * (pw > 0.f ? pc / pw : HADO_BLUE) * min(I, 3.f) * (0.08f + 0.8f * lf);
        c = mix(c0, c, FONDO);
    }
    float fxa = 0.f;
    if ((mat == 2 || mat == 3) && a > 0.f) {
        float3 amb = mat == 2 ? u.c[4].rgb : u.c[5].rgb;
        float som = (ax.b < 0.5f / 255.f && ax.g < 0.5f / 255.f) ? 1.f : 0.f;
        float tapa = mix(1.f - a, pow(saturate(1.f - a), 2.2f), som);
        float3 body = shadeFighter(u, fgTex, auxTex, rows, alb, N, (ax.b - 0.5f) * 70.f, X, Y, h, mat, amb);
        body = mix(body, alb, som);
        c = c * tapa + body * (1.f - tapa);
    }
    if (mat == 5 && a > 0.f) {
        c = c * (1.f - a) + alb * a;
        fxa = a;
    }
    if (u.c[2].w > 0.f)
        c += fxGlow(u, fgTex, auxTex, rows, h, X, Y, fxa) * (((mat == 2 || mat == 3 || mat == 5) && a > 0.f) ? 1.f : FONDO);
    c += sunFlare(u, X, Y, vis);
    if (mat != 1)
        c += lensFlares(u, X, Y, vis) * (1.f - 0.6f * ((mat == 2 || mat == 3) ? a : 0.f));
    float3 o = srgb(tonemapHue(c));
    {
        float2 g = float2(0.f);
        if (!((mat == 2 || mat == 3) && fg.a > 0.f) && mat != 5 && mat != 10) g = gradf(auxTex, h);
        if (dot(g, g) > 1e-4f) {
            float S = (fcov(auxTex, h + float2(2.5f, 0)) + fcov(auxTex, h - float2(2.5f, 0))
                     + fcov(auxTex, h + float2(0, 2.5f)) + fcov(auxTex, h - float2(0, 2.5f))
                     + fcov(auxTex, h + float2(1.8f, 1.8f)) + fcov(auxTex, h - float2(1.8f, 1.8f))
                     + fcov(auxTex, h + float2(1.8f, -1.8f)) + fcov(auxTex, h - float2(1.8f, -1.8f))) * 0.125f;
            if (S > 0.5f) {
                float2 n = -normalize(g);
                float a2 = spriteEdgeAlpha(S);
                float4 f2 = pixel(fgTex, h - n * 3.f);
                float neighborA = pixel(fgTex, h - n).a;
                o = mix(o, f2.rgb / max(f2.a, 1e-3f), a2 * f2.a * neighborA);
            }
        }
    }
    if ((mat == 1 || mat == 10) && a > 0.f) o = o * (1.f - a) + fg.rgb;
    return float4(o, 1.f);
}
