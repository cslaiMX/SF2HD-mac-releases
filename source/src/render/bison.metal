#include <metal_stdlib>
using namespace metal;
#include "light_math.h"

// Bison Thai temple dusk dedicated lighting pipeline (sf2hd/h178-bison-luz-v15-uf/luz.hlsl, v30f).
struct Uniforms { float4 c[96]; };
typedef texture2d<float> Tex;

constant float2 extent = float2(1536, 896);
constant float FEET_Y = 1005.f;
constant float D0 = 900.f;
constant float Z_S1 = -73.69f;
constant float Z_S3 = -271.15f;
constant float3 VIOLET = float3(0.62f, 0.42f, 1.f);
constant float3 HADO_BLUE = float3(0.16f, 0.38f, 1.f);
constant float3 SUN_DIR = float3(-0.6f, 0.3f, -0.7f);
constant float3 SUN_COL = float3(1.f, 0.55f, 0.25f);
constant float3 LAMP_COL = float3(1.f, 0.62f, 0.28f);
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

float2 rowdata(Tex rows, float hy) {
    float rowf = (hy + 0.5f) / 4.f - 0.5f;
    float r0 = clamp(floor(rowf), 0.f, 223.f);
    float r1 = min(r0 + 1.f, 223.f);
    float t = saturate(rowf - r0);
    float4 a = rows.read(uint2(uint(r0), 0));
    float4 b = rows.read(uint2(uint(r1), 0));
    return mix(a.xy, b.xy, t);
}

void lightPar(Tex rows, int i, float4 L, thread float3& col, thread float& R, thread float& DM) {
    float4 lc = lcAt(rows, i);
    float3 own = lc.w > 0.5f ? lc.rgb : HADO_BLUE;
    col = L.w < 0.f ? VIOLET : own;
    R = L.w < 0.f ? 300.f : 170.f;
    DM = L.w < 0.f ? 1100.f : 760.f;
}

float metalOf(float3 alb) {
    float mx = max(alb.r, max(alb.g, alb.b));
    float gold = saturate((alb.r - alb.b) / 0.25f) * saturate(mx / 0.25f);
    return saturate(0.35f + 0.65f * gold);
}

float ownPt(constant Uniforms& u, Tex fg, Tex aux, float2 h, int mat) {
    int m = material(pixel(aux, h));
    int em = int(floor(u.c[0].w + 0.5f));
    bool own = (m == mat) || (u.c[0].w >= 0.f && ((mat == 8 && m == 2 + em) || (m == 8 && mat == 2 + em)));
    return own ? pixel(fg, h).a : 0.f;
}
float ownAlpha(constant Uniforms& u, Tex fg, Tex aux, float2 p, int mat) {
    float2 b = floor(p), t = p - b;
    return mix(mix(ownPt(u, fg, aux, b, mat), ownPt(u, fg, aux, b + float2(1, 0), mat), t.x),
               mix(ownPt(u, fg, aux, b + float2(0, 1), mat), ownPt(u, fg, aux, b + float2(1, 1), mat), t.x), t.y);
}
float edgeSoft(constant Uniforms& u, Tex fg, Tex aux, float2 h, int mat) {
    float2 offsets[] = {float2(2.5f, 0), float2(0, 2.5f), float2(1.8f, 1.8f), float2(1.8f, -1.8f)};
    float sum = 0.f;
    for (int i = 0; i < 4; ++i)
        sum += ownAlpha(u, fg, aux, h + offsets[i], mat) + ownAlpha(u, fg, aux, h - offsets[i], mat);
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

float rimInterior(float3 N, float3 L, float2 grad, float soft, float widthHd, float a) {
    if (a < 0.97f) return 0.f;
    float2 d = float2(L.x, -L.y);
    float nrm = length(d) + 1e-4f;
    d /= nrm;
    float2 ns = length(grad) > 1e-3f ? -normalize(grad) : d;
    float facing = saturate(0.6f * dot(ns, d) + 0.4f * (N.x * d.x + (-N.y) * d.y));
    float dd = (soft - 0.5f) / 0.12f;
    float s = widthHd / 3.2f;
    return pow(facing, 1.5f) * saturate(nrm) * exp(-square((dd - 1.4f * s) / (1.35f * s))) * 1.15f * step(0.38f, soft);
}

float3 topLight(constant Uniforms& u, float3 N) {
    return u.c[26].rgb * saturate(dot(N, u.c[27].xyz));
}
float3 topFill(constant Uniforms& u, float3 E, float3 N) {
    float nu = dot(N, u.c[27].xyz);
    float k = u.c[26].w * smoothstep(u.c[27].w, u.c[28].x, nu);
    return E + max(1.f - E, float3(0.f)) * k + u.c[26].rgb * saturate(nu) * u.c[28].y;
}

float3 shadeFighter(constant Uniforms& u, Tex fg, Tex aux, Tex rows, float3 alb, float3 N, float Z,
                    float X, float Y, float2 h, int mat, float a, bool emitter) {
    float4 cz = float4(ownPt(u, fg, aux, h + float2(3, 0), mat), ownPt(u, fg, aux, h - float2(3, 0), mat),
                       ownPt(u, fg, aux, h + float2(0, 3), mat), ownPt(u, fg, aux, h - float2(0, 3), mat));
    float4 ce = float4(ownPt(u, fg, aux, h + float2(2, 2), mat), ownPt(u, fg, aux, h - float2(2, 2), mat),
                       ownPt(u, fg, aux, h + float2(2, -2), mat), ownPt(u, fg, aux, h - float2(2, -2), mat));
    float2 grad = cz.xz - cz.yw;
    float soft = dot(cz + ce, float4(1.f)) < 7.99f ? edgeSoft(u, fg, aux, h, mat) : 1.f;
    float3 E = u.c[1].rgb + topLight(u, N), spec = float3(0.f);
    float3 L = normalize(SUN_DIR);
    float r = rimInterior(N, L, grad, soft, 2.4f, a) * 2.f;
    E += (saturate((dot(N, L) + 0.25f) / 1.25f) + r) * 0.5f * SUN_COL;
    spec += r * 0.5f * 0.25f * SUN_COL;
    E = topFill(u, E, N);
    int nl = int(u.c[0].z);
    for (int i = 0; i < nl; ++i) {
        float4 lz = lzAt(rows, i);
        if (emitter && lz.w < 0.f) continue;
        float3 col; float R, DM;
        lightPar(rows, i, lz, col, R, DM);
        float3 v = float3(lz.x - X, -(lz.y - Y), 40.f - Z);
        float d = length(v) + 1e-4f;
        float3 lv = v / d;
        float k = attenuation(d, R, DM) * lz.z;
        float rr = rimInterior(N, lv, grad, soft, 2.4f, a);
        E += (saturate((dot(N, lv) + 0.25f) / 1.25f) + rr) * k * col;
        spec += rr * k * 0.12f * col;
    }
    return alb * E + spec;
}

float3 lightStage(constant Uniforms& u, Tex rows, float3 alb, float3 n, float Z, float X, float Y,
                  float kd, float ks, float rimK) {
    float3 acc = float3(0.f);
    int nl = int(u.c[0].z);
    float met = metalOf(alb);
    float mx = max(alb.r, max(alb.g, alb.b));
    for (int i = 0; i < nl; ++i) {
        float4 lz = lzAt(rows, i);
        float3 col; float R, DM;
        lightPar(rows, i, lz, col, R, DM);
        float3 v = float3(lz.x - X, -(lz.y - Y), 40.f - Z);
        float d = length(v) + 1e-4f;
        if (d < DM) {
            float3 lv = v / d;
            float k = attenuation(d, R, DM) * lz.z;
            acc += alb * saturate((dot(n, lv) + 0.1f) / 1.1f) * k * kd * col;
            if (ks > 0.f) {
                float3 H = normalize(lv + float3(0.f, 0.f, 1.f));
                float nh = saturate(dot(n, H));
                acc += (pow(nh, 24.f) * 0.35f + pow(nh, 140.f)) * ks * k * met * (0.6f + 0.4f * alb / max(mx, 1e-3f)) * col;
            }
            if (rimK > 0.f) {
                float2 d2 = float2(lv.x, -lv.y);
                float nrm = length(d2) + 1e-4f;
                float n2 = (n.x * d2.x + (-n.y) * d2.y) / nrm;
                acc += alb * pow(saturate(n2), 3.f) * (1.f - n.z) * k * rimK * col;
            }
        }
    }
    return acc;
}

bool isFighter(float A) { return A >= 1.5f; }
float floorVis(float A) { return A >= 1.5f ? A - 2.f : A; }

struct ComposeOut {
    float4 scene [[color(0)]];
    float4 bg [[color(1)]];
    float4 obj [[color(2)]];
};

fragment ComposeOut composePass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                                Tex fgTex [[texture(0)]], Tex auxTex [[texture(1)]],
                                Tex rows [[texture(2)]], Tex s2Tex [[texture(3)]]) {
    float2 h = floor(pos.xy);
    float hx = h.x, hy = h.y;
    float X = hx * 1.25f, Y = hy * 1.25f - 20.f;
    float2 rd = rowdata(rows, hy);
    float2 us = float2(hx + 4.f * rd.x, hy + 4.f * u.c[0].x);
    float4 s2 = sampleTex(s2Tex, us);
    float3 c = bisonGrade(lin(s2.rgb), u.c[0].y);
    bool floorRow = hy >= 640.f;
    int nl = int(u.c[0].z);
    if (floorRow && nl > 0) {
        float Zf = D0 * (1.f - 1.f / max(rd.y, 0.3f));
        float3 acc = float3(0.f);
        for (int i = 0; i < nl; ++i) {
            float4 lz = lzAt(rows, i);
            float3 col; float R, DM;
            lightPar(rows, i, lz, col, R, DM);
            float3 v = float3(lz.x - X, FEET_Y - lz.y + 8.f, 40.f - Zf);
            float d = length(v) + 1e-4f;
            if (d < DM) acc += c * saturate(v.y / d) * attenuation(d, R, DM) * lz.z * 0.22f * col;
        }
        c += acc;
    }
    float fade = pow(max(u.c[3].x, 0.f), 2.2f);
    c *= fade;
    float3 bgc = c;
    float4 objp = float4(0.f);
    float4 fg = pixel(fgTex, h), ax = pixel(auxTex, h);
    int mat = material(ax);
    float a = fg.a;
    float occ = 0.f;
    bool own = false;
    if (a > 0.f && mat != 1) {
        float3 alb = lin(saturate(fg.rgb / max(a, 1e-3f)));
        float3 N = normalXY(ax.r, ax.g);
        bool emis = ax.b < 0.5f / 255.f;
        if ((mat == 2 || mat == 3) && ax.b < 0.5f / 255.f && ax.g < 0.5f / 255.f)
            a = 1.f - pow(saturate(1.f - a), 2.2f);
        float3 o;
        if (mat == 2 || mat == 3)
            o = emis ? alb * 1.25f : shadeFighter(u, fgTex, auxTex, rows, alb, N, (ax.b - 0.5f) * 70.f, X, Y, h, mat, a, float(mat - 2) == u.c[0].w);
        else if (mat == 8)
            o = emis ? alb * 1.25f : shadeFighter(u, fgTex, auxTex, rows, alb, N, (ax.b - 0.5f) * 70.f, X, Y, h, mat, a, true);
        else if (mat == 5 || mat == 10)
            o = alb;
        else if (mat == 6) {
            float3 g = bisonGrade(alb, u.c[0].y);
            o = g + lightStage(u, rows, g, N, Z_S1, X, Y, 0.5f, 3.2f, 0.f);
        } else if (mat == 7) {
            float3 g = bisonGrade(alb, u.c[0].y);
            o = g + lightStage(u, rows, g, N, Z_S3, X, Y, 0.5f, 3.2f * 0.55f, 0.f);
        } else {
            float3 g = bisonGrade(alb, u.c[0].y);
            o = g + lightStage(u, rows, g, N, Z_S3, X, Y, 0.55f, 0.f, 0.7f);
        }
        if (mat >= 4 && mat != 5 && mat != 8 && mat != 10) o *= fade;
        c = c * (1.f - a) + o * a;
        occ = a;
        own = (mat == 2 || mat == 3 || mat == 5 || mat == 8 || mat == 10) && a > 0.5f;
        if (mat != 2 && mat != 3 && mat != 5 && mat != 8 && mat != 10) objp = float4(o * a, a);
    }
    return {float4(c, (floorRow ? 1.f - occ : 0.f) + (own ? 2.f : 0.f)), float4(bgc, 1.f), objp};
}

fragment float4 axisPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                         Tex rows [[texture(0)]], Tex reflTex [[texture(1)]], Tex objTex [[texture(2)]]) {
    float2 vp = floor(pos.xy);
    float x = vp.x;
    if (vp.y < 1.f) {
        float4 b = float4(-1.f);
        int n = 0;
        float prev = 0.f;
        for (int y = 560; y < 896; ++y) {
            float cv = objTex.read(uint2(uint(x), uint(y))).a;
            if (prev > 0.5f && cv <= 0.5f && n < 4) {
                float e = float(y) - 0.5f;
                if (n == 0) b.x = e;
                else if (n == 1) b.y = e;
                else if (n == 2) b.z = e;
                else b.w = e;
                ++n;
            }
            prev = cv;
        }
        return b;
    }
    float H = 896.f;
    for (int y = 560; y < 896; ++y) {
        float2 rd = rowdata(rows, float(y));
        if (sampleTex(reflTex, float2(x + 4.f * rd.x, float(y) + 4.f * u.c[0].x)).r > 0.05f) {
            H = float(y);
            break;
        }
    }
    return float4(H, 0.f, 0.f, 1.f);
}

struct BlurOut {
    float4 a [[color(0)]];
    float4 b [[color(1)]];
    float4 c [[color(2)]];
};

BlurOut cascada(constant Uniforms& u, float2 posXY, float2 dir, Tex inA, Tex inB, Tex inC) {
    bool pri = u.c[5].w > 0.5f && u.c[5].w < 1.5f;
    float2 P = floor(posXY) + 0.5f;
    if (u.c[5].w > 0.5f && u.c[5].w < 2.5f) P *= 2.f;
    float2 sz = float2(inA.get_width(), inA.get_height());
    float2 lim = sz - 0.5f;
    int N = int(u.c[5].z);
    float4 acc = float4(0.f), acb = float4(0.f), aco = float4(0.f);
    float w = 0.f;
    for (int i = -N; i <= N; ++i) {
        float d = float(i) * u.c[5].y;
        float k = exp(-d * d / (2.f * u.c[5].x * u.c[5].x));
        float2 uv = clamp(P + dir * d, float2(0.5f), lim) / sz;
        float4 sv = inA.sample(bilinear, uv, level(0));
        if (pri) sv.a = isFighter(sv.a) ? 1.f : 0.f;
        acc += sv * k;
        acb += inB.sample(bilinear, uv, level(0)) * k;
        aco += inC.sample(bilinear, uv, level(0)) * k;
        w += k;
    }
    return {acc / w, acb / w, aco / w};
}
fragment BlurOut cascadaHPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                              Tex inA [[texture(0)]], Tex inB [[texture(1)]], Tex inC [[texture(2)]]) {
    return cascada(u, pos.xy, float2(1.f, 0.f), inA, inB, inC);
}
fragment BlurOut cascadaVPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                              Tex inA [[texture(0)]], Tex inB [[texture(1)]], Tex inC [[texture(2)]]) {
    return cascada(u, pos.xy, float2(0.f, 1.f), inA, inB, inC);
}

float4 reflAt(constant Uniforms& u, float hx, float hy, float y0, int which,
              Tex sceneTex, Tex bl1, Tex bl2, Tex bl3,
              Tex bg1, Tex bg2, Tex bg3,
              Tex objTex, Tex obj1, Tex obj2, Tex obj3) {
    float srcy = 2.f * y0 - hy;
    if (srcy < 0.f) return float4(0.f);
    float d = (hy - y0) * 1.25f;
    float t = clamp((d - u.c[3].z) / u.c[3].w, 0.f, 3.f);
    float2 hu = (float2(hx, srcy) + 0.5f) * 0.5f / (extent * 0.5f);
    float2 hq = min((float2(hx, srcy) + 0.5f) * 0.25f, extent * 0.25f - 0.5f) / (extent * 0.25f);
    float4 s0, l1, l2, l3;
    if (which == 1) {
        l1 = bg1.sample(bilinear, hu, level(0));
        s0 = l1;
        l2 = bg2.sample(bilinear, hq, level(0));
        l3 = bg3.sample(bilinear, hq, level(0));
    } else if (which == 2) {
        s0 = objTex.read(uint2(clamp(floor(float2(hx, srcy) + 0.5f), float2(0.f), extent - 1.f)));
        l1 = obj1.sample(bilinear, hu, level(0));
        l2 = obj2.sample(bilinear, hq, level(0));
        l3 = obj3.sample(bilinear, hq, level(0));
    } else {
        s0 = sceneTex.read(uint2(clamp(floor(float2(hx, srcy) + 0.5f), float2(0.f), extent - 1.f)));
        l1 = bl1.sample(bilinear, hu, level(0));
        l2 = bl2.sample(bilinear, hq, level(0));
        l3 = bl3.sample(bilinear, hq, level(0));
        s0.a = isFighter(s0.a) ? 1.f : 0.f;
    }
    float4 V = t < 1.f ? mix(s0, l1, t) : (t < 2.f ? mix(l1, l2, t - 1.f) : mix(l2, l3, t - 2.f));
    float A = which == 1 ? 1.f : V.a;
    return float4(V.rgb * exp(-d / u.c[4].x), A);
}

fragment float4 bisonMainPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
    Tex fgTex [[texture(0)]], Tex auxTex [[texture(1)]], Tex rows [[texture(2)]], Tex bg1 [[texture(3)]],
    Tex reflTex [[texture(4)]], Tex sceneTex [[texture(5)]], Tex axisTex [[texture(6)]],
    Tex bl1 [[texture(7)]], Tex bl2 [[texture(8)]], Tex bl3 [[texture(9)]],
    Tex objTex [[texture(10)]], Tex obj1 [[texture(11)]], Tex obj2 [[texture(12)]], Tex obj3 [[texture(13)]],
    Tex bg2 [[texture(14)]], Tex bg3 [[texture(15)]]) {
    float2 h = floor(pos.xy);
    float hx = h.x, hy = h.y;
    float X = hx * 1.25f, Y = hy * 1.25f - 20.f;
    float4 sc = pixel(sceneTex, h);
    float3 c = sc.rgb;
    float2 rd = rowdata(rows, hy);
    float refl = sampleTex(reflTex, float2(hx + 4.f * rd.x, hy + 4.f * u.c[0].x)).r;
    float fv = floorVis(sc.a);
    if (fv > 0.f) {
        float G = u.c[4].w;
        if (u.c[3].y * refl > 0.f) {
            float H = axisTex.read(uint2(uint(hx), 1)).r;
            float3 R = float3(0.f);
            if (hy > H) R = reflAt(u, hx, hy, H, 1, sceneTex, bl1, bl2, bl3, bg1, bg2, bg3, objTex, obj1, obj2, obj3).rgb;
            float3 Po = float3(0.f);
            float Ao = 0.f;
            for (int q = -3; q <= 3; ++q) {
                float wq = exp(-float(q * q) / 4.5f) / 3.6942f;
                uint axX = uint(clamp(hx + float(q) * 8.f, 0.f, 1535.f));
                float4 bs = axisTex.read(uint2(axX, 0));
                float b = -1.f;
                if (bs.x >= 0.f && bs.x < hy) b = max(b, bs.x);
                if (bs.y >= 0.f && bs.y < hy) b = max(b, bs.y);
                if (bs.z >= 0.f && bs.z < hy) b = max(b, bs.z);
                if (bs.w >= 0.f && bs.w < hy) b = max(b, bs.w);
                if (b >= 0.f) {
                    float4 o = reflAt(u, hx, hy, b, 2, sceneTex, bl1, bl2, bl3, bg1, bg2, bg3, objTex, obj1, obj2, obj3);
                    Po += o.rgb * wq;
                    Ao += saturate(o.a) * exp(-(hy - b) * 1.25f / u.c[4].x) * wq;
                }
            }
            R = R * (1.f - saturate(Ao)) + Po;
            float ax = G, best = 1e9f;
            for (int k = 0; k < 2; ++k) {
                float4 bx = u.c[6 + k];
                if (bx.z > bx.x && bx.w > 0.f && hx >= bx.x - 96.f && hx < bx.z + 96.f) {
                    float dc = abs(hx - 0.5f * (bx.x + bx.z));
                    if (dc < best) { best = dc; ax = bx.w; }
                }
            }
            if (ax > 0.f && hy > ax) {
                float4 r = reflAt(u, hx, hy, ax, 0, sceneTex, bl1, bl2, bl3, bg1, bg2, bg3, objTex, obj1, obj2, obj3);
                R = mix(R, r.rgb, saturate(r.a));
            }
            c += R * u.c[3].y * refl * fv;
        }
        // Lamp specular streaks
        float ytop = 780.f;
        float prof = saturate((Y - ytop) / 25.f) * exp(-max(Y - ytop, 0.f) / 210.f);
        float acc = 0.f;
        int nlp = int(u.c[4].z);
        for (int l = 0; l < 8; ++l) {
            float xl = u.c[30 + l].x - X;
            if (l < nlp && abs(xl) < 30.f) acc += u.c[30 + l].z * exp(-square(xl / 9.f));
        }
        c += prof * acc * LAMP_COL * 0.35f * refl * fv;
        // Psycho Crusher / Hadouken floor reflections
        int nl = int(u.c[0].z);
        float3 st = float3(0.f), dfl = float3(0.f);
        float Gy = (G > 0.f ? G : 820.f) * 1.25f - 20.f;
        for (int i = 0; i < nl; ++i) {
            float4 lz = lzAt(rows, i);
            float3 col; float R2, DM;
            lightPar(rows, i, lz, col, R2, DM);
            float e = lz.z / 13.f, ym = 2.f * Gy - lz.y, hh = max(Gy - lz.y, 0.f);
            st += col * e * exp(-square((X - lz.x) / 85.f) * 0.5f - square((Y - ym) / 150.f) * 0.5f);
            float sx = 150.f + 0.35f * hh, yc = Gy + 25.f, sy = Y < yc ? 90.f + 0.4f * hh : 80.f;
            dfl += col * e * exp(-square((X - lz.x) / sx) * 0.5f - square((Y - yc) / sy) * 0.5f);
        }
        c += (st * 1.1f + dfl * 0.45f) * refl * fv;
    }
    // Lamp halos
    int nlp2 = int(u.c[4].z);
    for (int l = 0; l < 8; ++l) {
        float2 pl = float2(X, Y) - u.c[30 + l].xy;
        float d2 = dot(pl, pl);
        if (l < nlp2 && d2 < 25000.f)
            c += LAMP_COL * u.c[30 + l].z * (0.10f * exp(-d2 / (2.f * 14.f * 14.f)) + 0.04f * exp(-d2 / (2.f * 45.f * 45.f)));
    }
    // Power glow
    int nl2 = int(u.c[0].z);
    float3 gl = float3(0.f);
    for (int i = 0; i < nl2; ++i) {
        float4 lz = lzAt(rows, i);
        float3 col; float R, DM;
        lightPar(rows, i, lz, col, R, DM);
        float d2 = square(X - lz.x) + square(Y - lz.y);
        float e = lz.z / 13.f;
        if (d2 < 150000.f)
            gl += col * e * (0.30f * exp(-d2 / (2.f * 30.f * 30.f)) + 0.16f * exp(-d2 / (2.f * 80.f * 80.f)));
    }
    float4 fg = pixel(fgTex, h), ax = pixel(auxTex, h);
    int mat = material(ax);
    float selfk = (mat == 8 && ax.b >= 0.5f / 255.f) ? 1.f - 0.85f * fg.a : 1.f;
    c += gl * 0.6f * selfk;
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
                o = mix(o, f2.rgb / max(f2.a, 1e-3f), a2 * f2.a);
            }
        }
    }
    if ((mat == 1 || mat == 10) && fg.a > 0.f) o = o * (1.f - fg.a) + fg.rgb;
    return float4(o, 1.f);
}
