#include <metal_stdlib>
using namespace metal;
#include "light_math.h"

// fighters / v30f, sf2hd/h170-ken-mar-luz-v2-filo/luz.hlsl.
// Specialized per stage features via function constants (matching Windows v30f SfVarPrepara).
constant bool kBlanka [[function_constant(0)]];
constant bool kKen [[function_constant(1)]];
constant bool kHonda [[function_constant(2)]];
constant bool kRefl [[function_constant(3)]];
constant bool kDhCorrige [[function_constant(4)]];
constant bool kZone [[function_constant(5)]];
constant bool kSun [[function_constant(6)]];

struct Uniforms { float4 c[96]; };
typedef texture2d<float> Tex;
constant float3 luma = float3(0.2126, 0.7152, 0.0722);
constant float2 extent = float2(1536, 896);
constant float FILO_W = 15.0f;
constant float FILO_E = 1.0f;
constant float FILO_S = 0.5f;
constant float AY = 1.285714f;
constexpr sampler bilinear(filter::linear, address::clamp_to_edge);

vertex float4 fullscreen(uint id [[vertex_id]]) {
    return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1);
}
float4 pixel(Tex t, float2 h) {
    return t.read(uint2(clamp(h, float2(0), extent - 1)));
}
float4 rowAt(Tex rows, float idx) {
    return rows.read(uint2(uint(clamp(int(floor(idx + 0.5f)), 0, 255)), 0));
}
float4 filtered(Tex t, float2 center) {
    return t.sample(bilinear, center / float2(t.get_width(), t.get_height()), level(0));
}
int material(float4 aux) { return int(aux.a * 255 + 0.5); }
float own(Tex aux, float2 h, int mat) { return material(pixel(aux,h)) == mat ? 1.f : 0.f; }
float coverage(Tex aux, float2 h, int mat) {
    float2 b = floor(h), t = h - b;
    return mix(mix(own(aux,b,mat), own(aux,b+float2(1,0),mat), t.x),
               mix(own(aux,b+float2(0,1),mat), own(aux,b+1,mat), t.x), t.y);
}
float softEdge(Tex aux, float2 h, int mat) {
    float2 offsets[] = {float2(2.5,0), float2(0,2.5), float2(1.8,1.8), float2(1.8,-1.8)};
    float sum = 0;
    for (int i = 0; i < 4; ++i)
        sum += coverage(aux,h+offsets[i],mat) + coverage(aux,h-offsets[i],mat);
    return sum * 0.125;
}

float rim(float3 n, float3 light, float2 gradient, float soft, float widthHd = 3.2f) {
    float2 d = float2(light.x,-light.y);
    float len = length(d) + 0.0001;
    d /= len;
    float2 side = length(gradient) > 0.001 ? -normalize(gradient) : d;
    float facing = saturate(0.6 * dot(side,d) + 0.4 * dot(n.xy,light.xy) / len);
    float dist = (soft - 0.5f) / 0.12f;
    float s = widthHd / 3.2f;
    return pow(facing,1.5f) * saturate(len) * exp(-square((dist - 1.4f * s) / (1.35f * s))) * 1.15f * step(0.38f,soft);
}

float3 steady(constant Uniforms& u, float3 n) {
    return u.c[1].rgb + u.c[26].rgb * saturate(dot(n,u.c[27].xyz))
        + u.c[2].w * u.c[3].rgb * saturate((dot(n,u.c[2].xyz)+0.25)/1.25);
}
float3 rebDir(constant Uniforms& u, float side) {
    return normalize(float3(side, u.c[50].w, u.c[48].w) + float3(0, 0, 1e-4));
}
float3 steadyZone(constant Uniforms& u, float3 n, float s, float side) {
    float3 amb = u.c[1].rgb * mix(float3(1), u.c[47].rgb, s);
    float3 top = u.c[26].rgb * saturate(dot(n, u.c[27].xyz)) * (1.f - u.c[47].w * s) * mix(float3(1), u.c[48].rgb, s);
    float3 sun = (1.f - u.c[46].z * s) * u.c[2].w * u.c[3].rgb * saturate((dot(n, u.c[2].xyz) + 0.25f) / 1.25f);
    float3 sky = s * u.c[51].w * u.c[52].rgb * saturate((dot(n, u.c[51].xyz) + u.c[52].w) / (1.f + u.c[52].w));
    float3 reb = s * u.c[49].z * u.c[50].rgb * saturate((dot(n, rebDir(u, side)) + 0.25f) / 1.25f);
    return amb + top + sun + sky + reb;
}
float3 solAncho(Tex aux, float2 h, int mat, float3 n, float3 l, float width) {
    float2 d = normalize(float2(l.x, -l.y));
    float s = 0;
    for (int k = 1; k <= 8; ++k)
        s += own(aux, floor(h + 0.5f + d * (k * width / 8.f)), mat);
    float r = 1.f - s / 8.f;
    float t = saturate(n.x * d.x - n.y * d.y + 0.3f);
    return float3(r * r * (3.f - 2.f * r) * (0.55f + 0.45f * t), r, t);
}
float3 tone(float3 c) { return tonemapHue(c); }

float3 fighterLight(constant Uniforms& u, Tex aux, float2 h, float4 fg, float4 ax, int mat, float sunVisR) {
    float3 n = normalXY(ax.r,ax.g), diffuse = 2*n;
    float2 x = float2(3,0), y = float2(0,3);
    float4 sides = float4(own(aux,h+x,mat),own(aux,h-x,mat),own(aux,h+y,mat),own(aux,h-y,mat));
    float2 gradient = sides.xz - sides.yw;
    float inside = dot(sides,float4(1));
    float2 offsets[] = {float2(4,0),float2(-4,0),float2(0,4),float2(0,-4),
                        float2(3,3),float2(-3,3),float2(3,-3),float2(-3,-3)};
    for (int i = 0; i < 8; ++i) {
        float4 a = pixel(aux,h+offsets[i]);
        if (material(a) == mat) {
            inside += 1;
            if (a.b > 0) diffuse += normalXY(a.r,a.g);
        }
    }
    diffuse = normalize(diffuse);
    float soft = inside < 11.5 ? softEdge(aux,h,mat) : 1;
    const bool bla = kBlanka && u.c[86].x > 0 && u.c[90].w < 1.5f;
    float zs = kZone ? (mat == 2 ? u.c[46].x : u.c[46].y) : 0.f;
    float zl = kZone ? (mat == 2 ? u.c[49].x : u.c[49].y) : 0.f;
    float3 energy, specular;
    if (kSun && u.c[64].x > 0.f) {
        float fx = mat == 2 ? u.c[66].x : u.c[66].y;
        float ddx = clamp((u.c[64].y - fx) / 480.f, -1.f, 1.f);
        ddx = (ddx < 0.f ? -1.f : 1.f) * max(abs(ddx), 0.35f);
        float3 ls = normalize(float3(ddx, 0.08f, -0.45f));
        float vf = 0.35f + 0.65f * max(sunVisR, 0.25f);
        float k = u.c[2].w * vf;
        float rs = rim(n, ls, gradient, soft, 2.4f);
        energy = u.c[1].rgb + u.c[26].rgb * saturate(dot(diffuse, u.c[27].xyz))
               + (0.12f * saturate(dot(n, ls)) + u.c[3].w * rs) * k * u.c[3].rgb;
        specular = rs * k * 0.30f * u.c[3].rgb;
    } else {
        float3 baseLight = (kZone && zs > 0.f) ? steadyZone(u, diffuse, zs, zl) : steady(u, diffuse);
        energy = baseLight / max(steady(u,float3(0,0,1)),float3(0.05));
        float3 edge = rim(n,u.c[2].xyz,gradient,soft) * u.c[3].w * (kZone ? (1.f - u.c[46].w * zs) : 1.f) * u.c[4].rgb;
        energy += 2 * edge;
        specular = 0.5 * edge;
    }
    if (!bla) {
        float up = dot(diffuse,u.c[27].xyz);
        float fill = u.c[26].w * smoothstep(u.c[27].w,u.c[28].x,up);
        energy += max(1-energy,float3(0)) * fill + u.c[26].rgb * saturate(up) * u.c[28].y;
    }
    if (kZone && zs > 0.f && u.c[49].w > 0.f) {
        float rb = rim(n, rebDir(u, zl), gradient, soft) * u.c[49].w * zs;
        energy += rb * u.c[50].rgb;
        specular += rb * 0.25f * u.c[50].rgb;
    }
    if ((bla || (kZone && zs > 0.f)) && (u.c[53].x != 0.f || u.c[53].y != 0.f || u.c[53].z != 0.f)) {
        float3 m = solAncho(aux, h, mat, n, bla ? u.c[2].xyz : rebDir(u, zl), bla ? u.c[53].w : FILO_W);
        float2 e = bla ? (m.x * (1.35f - 0.35f * zs) * float2(1.2f, 0.05f))
                       : ((m.x * m.y * float2(FILO_E * 1.65f, FILO_S * 0.6f) + (0.01f + 0.021f * m.z) * float2(1.f, 2.f)) * zs);
        float3 c7 = u.c[53].rgb + (u.c[53].r > 0.f && !bla ? 0.2f : 0.f);
        energy += e.x * c7;
        specular += e.y * c7;
    }
    float3 power = 0;
    float2 pos = h * 1.25 - float2(0,20);
    for (int i = 0; i < int(u.c[0].x); ++i) {
        bool fixed = i < int(u.c[8].y);
        float4 light = u.c[10+i], color = u.c[30+i];
        if (!fixed && color.w == 1-mat) continue;
        if (light.z == 0) continue;
        float z = fixed ? (i < 4 ? u.c[5][i] : u.c[6].x) : 45;
        float3 v = float3((light.xy-pos)*float2(1,-1),z-(ax.b-0.5)*70);
        float d = length(v) + 0.0001;
        float3 direction = v / d;
        float k = light.z * attenuation(d, fixed ? color.w / 4.5 : 170, fixed ? color.w : 760);
        float3 lit = saturate((dot(diffuse,direction)+0.25)/1.25) * k * color.rgb;
        if (fixed) {
            energy += lit * (i < 4 ? u.c[7][i] : u.c[8].x);
            if (light.w > 0) {
                float3 highlight = rim(n,direction,gradient,soft) * light.w * k * color.rgb;
                energy += highlight;
                specular += 0.55 * highlight;
            }
        } else power += lit;
    }
    float brightness = dot(power,luma);
    if (brightness > 0.0001)
        power = mix(power,float3(brightness),0.30f) / (1+brightness/1.2);
    return tone(lin(saturate(fg.rgb / max(fg.a,0.001f))) * (energy+power) + specular);
}

fragment float4 axisPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]], Tex aux [[texture(1)]]) {
    int start = int(u.c[56].y);
    for (int y = start; y < min(start+255,896); ++y) {
        int mat = material(aux.read(uint2(uint(pos.x),uint(y))));
        if (mat != 4 && mat != 7) return float4(float(y),0,0,1);
    }
    return float4(4096,0,0,1);
}

struct Mirror { float4 stage [[color(0)]]; float4 actors [[color(1)]]; };
fragment Mirror mirrorPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
    Tex fg [[texture(0)]], Tex aux [[texture(1)]], Tex behind [[texture(2)]],
    Tex rows [[texture(3)]], Tex axis [[texture(5)]]) {
    float2 h = floor(pos.xy);
    Mirror out = {float4(0),float4(0)};
    if (h.y < u.c[56].y) return out;
    float a = axis.read(uint2(uint(h.x),0)).x;
    if (h.y > a && 2*a >= h.y) {
        float2 q = float2(h.x,2*a-h.y);
        float4 b = pixel(behind,q);
        out.stage = float4(lin(b.a > 0 ? b.rgb : pixel(fg,q).rgb),1);
    }
    for (int i = 0; i < 3; ++i) {
        float4 r = u.c[61+i];
        if ((i < 2 && r.w <= 0) || h.y <= r.x) continue;
        float2 q = float2(h.x,floor(2*r.x-h.y+0.5));
        if (q.y < 0) continue;
        float4 ax = pixel(aux,q);
        int m = material(ax);
        if (i == 2 ? (m != 5 && m != 10) : (m != 2 + i)) continue;
        float4 f = pixel(fg,q);
        float3 color = i < 2 && ax.b > 0 ? fighterLight(u,aux,q,f,ax,m,0.f) : lin(f.rgb);
        float alpha = exp(-(h.y-r.x)/u.c[59].x);
        out.actors = float4(color*alpha,alpha) + out.actors * (1-alpha);
    }
    return out;
}

fragment Mirror blurPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                         Tex stage [[texture(14)]], Tex actors [[texture(15)]]) {
    float4 b = u.c[54], params = u.c[55];
    float2 center = pos.xy * params.z;
    float2 limit = extent * params.y - 0.5;
    Mirror out = {float4(0),float4(0)};
    float sum = 0;
    for (int i = -int(b.w); i <= int(b.w); ++i) {
        float offset = i * b.z;
        float weight = exp(-0.5 * square(offset/params.x));
        float2 p = clamp((center+b.xy*offset)*params.y,float2(0.5),limit);
        out.stage += filtered(stage,p) * weight;
        out.actors += filtered(actors,p) * weight;
        sum += weight;
    }
    return {out.stage/sum,out.actors/sum};
}

float4 reflection(Tex full, Tex halfRes, Tex quarter, Tex large, float2 h, float t, bool stage) {
    float2 p = h+0.5;
    float4 a,b;
    if (t < 1) {
        float2 offset = float2(0,1.3);
        a = 0.5*filtered(full,p) + 0.25*(filtered(full,p+offset)+filtered(full,p-offset));
        b = filtered(halfRes,p*0.5);
    } else if (t < 2) {
        a = filtered(halfRes,p*0.5);
        b = filtered(quarter,p*0.25);
    } else {
        a = filtered(quarter,p*0.25);
        b = filtered(large,p*0.25);
    }
    float fraction = t - min(floor(t),2.f);
    if (!stage) return mix(a,b,fraction);
    float3 value = mix(a.rgb/max(a.a,0.0001f),b.rgb/max(b.a,0.0001f),fraction);
    return float4(value,t < 1 ? a.a : pixel(full,h).a);
}

float shadowRatio(float3 current, float4 behind) {
    float base = dot(lin(behind.rgb),luma);
    return behind.a > 0 && base > 0.001 ? saturate(dot(current,luma)/base) : 1;
}

float3 nvi(float3 c) { return nviColor(c); }
float3 nvOut(float3 c) { return nvOutColor(c); }
struct DhState { float f; float x; float3 c; };
float dhDx(Tex rows, float2 h, bool hon) {
    float r = floor(h.y / 4.f);
    float4 a = rowAt(rows, r);
    if (a.z < 0.5f) return 0.f;
    float q = min(r + 216.f - a.y, 223.f);
    float k = 0.009613f;
    float4 b = rowAt(rows, q);
    float d = b.x - 235.f;
    if (abs(b.y - 216.f) > 0.5f) d = (d + 0.5f) / (1.f + k * (b.y - 216.f));
    float f = a.y + (h.y - 4.f * r + 0.5f) / 4.f;
    float K = 1.f + k * (f - 216.5f);
    if (hon) {
        if (a.y < 48.f) K = 0.9245f - 0.0096031f * (f - 16.f);
        else if (a.y >= 136.f && a.y < 155.f) K = 0.6172f + 0.0072947f * (f - 136.f);
        else if (a.y < 176.f) return 0.f;
    }
    return d == 0.f ? 0.f : 4.f * (235.f + d * K - a.x);
}
float4 dhBeh(Tex behind, float2 q, bool hon) {
    float4 b = pixel(behind, q);
    if (hon && dot(b.rgb, float3(1)) < 0.02f) b.a = 0.f;
    return b;
}
float4 dhEn(Tex fg, Tex aux, Tex behind, float2 q, bool hon) {
    int m = material(pixel(aux, q));
    float4 b = dhBeh(behind, q, hon);
    return (b.a > 0.f && (m == 6 || m == 1)) ? float4(b.rgb, 1.f)
         : ((m == 6 || (hon && m == 1)) ? float4(pixel(fg, q).rgb, 1.f) : float4(0));
}
DhState dhCorrige(Tex fg, Tex aux, Tex behind, Tex rows, float2 h, int mat, bool hon,
                  thread float4& f, thread float4& ax) {
    DhState st = {0.f, 0.f, float3(0)};
    float s = 1.f, dx = dhDx(rows, h, hon);
    if (mat == 1) {
        for (int i = 1; i <= 14; ++i) {
            int m = material(pixel(aux, h - float2(0, 4.f * i)));
            if (m >= 4 && m != 5) { s = (m == 6) ? 1.f : 0.f; break; }
        }
    }
    float x = clamp(h.x + dx, 0.f, 1534.f);
    float x0 = floor(x), t = x - x0;
    float2 p0 = float2(x0, h.y), p1 = float2(x0 + 1.f, h.y);
    float4 a = dhEn(fg, aux, behind, p0, hon) * (1.f - t) + dhEn(fg, aux, behind, p1, hon) * t;
    if (dx == 0.f || s == 0.f || a.a < 0.01f) return st;
    st.f = 1.f;
    st.x = dx;
    st.c = a.rgb / a.a;
    float4 bh = dhBeh(behind, h, hon);
    f.rgb = st.c * (bh.a > 0.f ? saturate(dot(f.rgb, float3(1)) / max(dot(bh.rgb, float3(1)), 0.004f)) : 1.f);
    if (mat == 6) {
        float4 a2 = pixel(aux, p0), a3 = pixel(aux, p1);
        if (abs(a2.a - ax.a) + abs(a3.a - ax.a) < 0.002f) ax = mix(a2, a3, t);
    }
    return st;
}

float3 stageLight(constant Uniforms& u, Tex aux, float2 h, float4 fg, float4 ax, float4 behind,
                  bool floorPixel, bool hasRefl, DhState dh, float nv, bool hon, bool bla) {
    float shadow = 1;
    int mat = material(ax);
    bool isShadow = mat == 1;
    if (isShadow) {
        float4 bh = behind;
        if (kDhCorrige && dh.f > 0.f) bh.rgb = dh.c;
        if (kHonda) bh.rgb = mix(bh.rgb, nvi(bh.rgb), nv);
        shadow = shadowRatio(lin(fg.rgb), bh);
        fg = float4(bh.rgb,1);
        ax = float4(128,128,148,6)/255;
        for (int i = 1; i <= 8; ++i) {
            float2 delta = float2(0,8*i);
            float4 up = pixel(aux,h-delta), down = pixel(aux,h+delta);
            if (material(up) == 6) { ax = up; break; }
            if (material(down) == 6) { ax = down; break; }
        }
        mat = 6;
    }
    float3 bytes = round(ax.rgb*255);
    bool flat = all(bytes == float3(128,128,179));
    float z = -420+2.1*bytes.b;
    float2 pos = h*1.25-float2(0,20);
    int first = int(u.c[8].y), end = int(u.c[0].x);
    bool noReflFloor = !hasRefl && mat == 6 && end > first;
    if (!flat && !isShadow && !noReflFloor) {
        bool anyHit = false;
        for (int i = first; i < end; ++i) {
            float4 light = u.c[10+i];
            float3 v = float3((light.xy-pos)*float2(1,-1),45-z);
            if (length(v)+0.0001 < 760) { anyHit = true; break; }
        }
        if (!anyHit) {
            if (!floorPixel && fg.a == 1.f) return fg.rgb;
            return srgb(lin(saturate(fg.rgb/max(fg.a,0.001f))))*fg.a;
        }
    }
    float3 albedo = lin(saturate(fg.rgb/max(fg.a,0.001f)));
    float3 n = normalXY(ax.r,ax.g);
    float wide = flat ? saturate((bytes.b-60)/140) * saturate(1.2-1.2*n.y) : 0;
    float3 sum = 0;
    for (int i = first; i < end; ++i) {
        float4 light = u.c[10+i];
        float3 v = float3((light.xy-pos)*float2(1,-1),(flat ? 90 : 45)-z);
        float d = length(v)+0.0001;
        if (!flat && d >= 760) continue;
        float falloff = attenuation(d,flat ? 300 : 170,flat ? 1100 : 760);
        float wash = flat ? exp(-dot(v.xy,v.xy)/(2*420*420)) * wide : 0.f;
        float diffuse = saturate((dot(n,v/d)+0.1)/1.1) * falloff * mix(1.f,0.2f,saturate(n.y*1.4));
        float3 color = mix(u.c[30+i].rgb,float3(1),0.15f);
        sum += albedo * (diffuse+0.30*wash) * light.z * 0.5 * color;
    }
    if (hon) sum /= 1.f + max(sum.r, max(sum.g, sum.b));
    if (mat != 6 && u.c[2].y == u.c[2].z && u.c[1].b > u.c[1].r) {
        float H = 1.f - max(albedo.r, max(albedo.g, albedo.b)) + u.c[1].b - u.c[1].r;
        sum *= H / (H + max(sum.r, max(sum.g, sum.b)));
    }
    if (bla && h.y + 4.f * (u.c[86].z - u.c[89].y) < 704.f) sum *= flat ? 0.35f : 1.9f;
    if (noReflFloor) {
        float gy = u.c[6].y > 0.f ? u.c[6].y * 1.25f - 20.f : pos.y;
        float3 pool = 0;
        for (int i = first; i < end; ++i) {
            float4 light = u.c[10+i];
            float height = max(gy - light.y, 0.f);
            float2 offset = (pos - float2(light.x, gy + 25.f)) / float2(150.f + 0.35f * height, 80.f + 0.3f * height);
            pool += u.c[30+i].rgb * (light.z / 13.f) * exp(-0.5f * dot(offset, offset));
        }
        sum += pool * 0.15f * saturate(n.y * 1.5f) * (bla ? saturate(0.42f + 2.2f * albedo) : float3(1.f));
    }
    return srgb((albedo+sum)*shadow)*fg.a;
}

float3 floorLight(constant Uniforms& u, float2 h, float3 current, float4 behind, DhState dh, float nv,
                  Tex rows, Tex mask, Tex axis, Tex stage, Tex actors,
                  Tex s1, Tex f1, Tex s2, Tex f2, Tex s3, Tex f3) {
    float4 r0 = u.c[56], r1 = u.c[57], r2 = u.c[58], r3 = u.c[59];
    float4 row = rows.read(uint2(uint(h.y)/4,0));
    float2 uv = float2(h.x + 4*row.x + (kDhCorrige ? dh.x : 0.f), h.y + 4*row.y - floor(h.y/4)*4);
    if (r0.z > 0 && uv.x >= r0.z) uv.x -= r0.z;
    if (row.z < 0.5 || any(uv < 0) || any(uv >= u.c[60].xy)) return current;
    float3 mk = filtered(mask,uv+0.5).rgb;
    float rf = mk.r*mk.b;
    if (rf <= 0.0005) return current;
    float4 bh = behind;
    if (kDhCorrige && dh.f > 0.f) bh.rgb = dh.c;
    if (kHonda) bh.rgb = mix(bh.rgb, nvi(bh.rgb), nv);
    float shadow = shadowRatio(current,bh);
    float3 color = current;
    if (r0.w > 0) {
        float d = h.y-axis.read(uint2(uint(h.x),0)).x;
        if (d > 0) {
            float t = clamp(d/r1.x*(1-r2.x*mk.g*mk.b),0.f,3.f);
            float4 s = reflection(stage,s1,s2,s3,h,t,true);
            if (kHonda) s.rgb += nv * 0.04045f;
            if (s.a > 0.5) {
                float amount = clamp(r0.w*rf*exp(-d/r1.y),0.f,r1.w);
                color = reflectLayer(color,liftReflect(s.rgb,r2.y,r1.z),amount,shadow);
            }
        }
    }
    float ground = u.c[63].x, best = 1e9;
    for (int i = 0; i < 2; ++i) {
        float4 r = u.c[61+i];
        if (r.w > 0 && h.x >= r.y-24 && h.x <= r.z+24) {
            float distance = abs(h.x-0.5*(r.y+r.z));
            if (distance < best) { best = distance; ground = r.x; }
        }
    }
    if (r2.z > 0 && h.y > ground) {
        float4 f = reflection(actors,f1,f2,f3,h,clamp((h.y-ground)/r2.w,0.f,3.f),false);
        if (f.a > 0.001)
            color = reflectLayer(color,liftReflect(f.rgb/f.a,r2.y,r1.z),clamp(f.a*r2.z*rf,0.f,r3.y),shadow);
    }
    float2 pos = h*1.25-float2(0,20);
    float3 lamps = 0, pool = 0;
    int fixedCount = int(u.c[8].y), totalCount = int(u.c[0].x);
    if (r3.w > 0) {
        for (int i = 0; i < fixedCount; ++i) {
            float4 light = u.c[10+i];
            float3 rgb = u.c[30+i].rgb;
            float2 offset = (pos-float2(light.x,(r0.y+8)*1.25-20))/float2(243,60);
            lamps += (1-smoothstep(0.45f,1.55f,length(offset)))*rgb;
        }
    }
    for (int i = fixedCount; i < totalCount; ++i) {
        float4 light = u.c[10+i];
        float3 rgb = u.c[30+i].rgb;
        float gy = u.c[63].x*1.25-20, height = max(gy-light.y,0.f);
        float2 offset = (pos-float2(light.x,gy+25))/float2(150+0.35*height,80+0.3*height);
        pool += rgb*light.z/13*exp(-0.5*dot(offset,offset));
    }
    return addPools(color,lamps,r3.w,pool,r3.z*saturate(rf*1.6),shadow);
}

float3 seaColor(constant Uniforms& u, float2 h, float3 o, Tex rows, Tex mask, Tex ray) {
    float4 k0 = u.c[30], k1 = u.c[31], k2 = u.c[32], k3 = u.c[33], k4 = u.c[34];
    float4 cStZ = u.c[5], cFloor = u.c[6], cStD = u.c[7], cMisc = u.c[8];
    float4 r0 = u.c[56];
    float4 y0 = u.c[86], y1 = u.c[87], y2 = u.c[88], y3 = u.c[89], y4 = u.c[90];
    float r = floor(h.y / 4.f);
    float4 ri = rows.read(uint2(uint(r), 0));
    float2 p = float2(h.x + 4.f * ri.x, 4.f * ri.y + h.y - 4.f * r) + 0.5f;
    if (r0.z > 0 && p.x >= r0.z) p.x -= r0.z;
    float2 m = filtered(mask, p).rg;
    if (m.x + m.y > 0) {
        float t = y1.x / 256.f, uu = p.x, d = max(p.y - cStD.x, 0.5f);
        float s = d * cStD.y + cStD.z, q = log2(s), v = fract(uu * k3.x * 2.f);
        float4 a = seaWave(uu, q, t, k0, k1, cStZ.xy);
        float w = dot(a.xy, k2.xy) * saturate(d * k4.w);
        float2 f = fract(dot(a.zw, k2.zw) + 2.f * t + float2(0.f, 0.5f));
        float2 W = 1.f - abs(2.f * f - 1.f);
        float2 x = fract((uu + s * y1.w * a.y - y1.y * f * float2(1.f, -0.5f)) * k3.x + float2(0.f, k3.z)) * 2.f;
        float2 k = floor(x);
        float2 y = clamp((d + y1.w * s * w) * (k3.y - y1.z * f), 0.f, cStD.w) + k * cStD.w;
        x -= k;
        float3 c1 = ray.sample(bilinear, float2(x.x, y.x), level(0)).rgb;
        float3 c2 = ray.sample(bilinear, float2(x.y, y.y), level(0)).rgb;
        k = W * (float2(c1.g * c1.g, c2.g * c2.g) + k4.w);
        float3 c = mix(c2, c1, k.x / (k.x + k.y)) * (y4.y + y2.x * w);
        float g = ray.sample(bilinear, float2(v, fract(q * 0.25f) * k4.y), level(0)).a;
        c += y2.y * (0.25f + saturate(1.f - 8.f * abs(fract(g + k4.z * t) - 0.5f)))
             * saturate(c.r * 4.f + 0.5f * w - y3.y);
        o = mix(o, c, m.x);
        if (m.y > 0) {
            float4 e = ray.sample(bilinear, float2(v, m.y * k4.x + k4.y + y3.x * (1.f + a.x)), level(0));
            o = mix(o, e.rgb, e.a);
            float2 z = float2(uu * 0.00390625f + u.c[10].w, p.y * u.c[11].w - u.c[12].w);
            float n = floor(z.x);
            z = float2(z.x - n - 0.5f, max(z.y, -3.f * z.y));
            float2 E = y3.zw - n * k2.zw - t * cStZ.xy;
            float2 j = floor(E), A = (E - j) * cMisc.x;
            float2 id = fract(j / cStZ.xy + n * k2.w + k4.w);
            float2 S = cFloor.x * (1.f - 0.75f * id);
            S.y *= 0.5f;
            float2 B = A * (2.f - A) * S, invB = 1.f / B;
            A *= A;
            float2 X = (floor(id * 4.f) + cStZ.zw + clamp((z.x + k2.w - 0.125f * id) * 1.5f / (B + 0.25f), -0.5f, 0.5f)) * 0.125f;
            float2 Y = 1.f - 0.25f * saturate((z.y + A * S) * invB);
            float4 s1 = ray.sample(bilinear, float2(X.x, Y.x), level(0));
            float4 s2 = ray.sample(bilinear, float2(X.y, Y.y), level(0));
            float b = (y0.z - u.c[13].w - (p.y - h.y) * 0.25f) * 0.125f;
            k = float2(s1.a, s2.a);
            k = saturate((k * float2(1.f + b, 1.f - b) - A) * 3.f + 0.5f * k * saturate(1.f - A));
            o = mix(mix(o, s1.rgb, k.x), s2.rgb, k.y);
        }
    }
    return o;
}

float hexd(float2 q) { return hexDist(q); }
float3 sumaLuz(float3 C, float3 l) { return sumaLuzColor(C, l); }
float3 destellos(float2 h, float2 S) {
    float2 Cc = float2(768.f, 448.f) - S;
    float3 fl = 0;
    float4 qs[5] = {float4(0.40f, 30.f, 1.f, 0.12f), float4(0.70f, 13.f, 0.f, 0.17f),
                    float4(1.12f, 44.f, 1.f, 0.065f), float4(1.46f, 20.f, 0.f, 0.12f),
                    float4(1.90f, 70.f, 1.f, 0.045f)};
    float3 cs[5] = {float3(1.f, 0.62f, 0.24f), float3(1.f, 0.88f, 0.58f),
                    float3(1.f, 0.66f, 0.26f), float3(1.f, 0.60f, 0.30f),
                    float3(1.f, 0.74f, 0.44f)};
    for (int e = 0; e < 5; ++e) {
        float4 q = qs[e];
        float2 p = h + 0.5f - (S + Cc * q.x);
        p.y *= AY;
        float hd = q.z > 0.5f ? hexd(p) : length(p);
        fl += saturate((q.y - hd) / (q.y * (q.z > 0.5f ? 0.14f : 0.40f)))
            * (0.35f + 0.65f * square(saturate(hd / q.y))) * q.w * 1.35f * cs[e];
    }
    return fl;
}
float4 hm(Tex ray, float u, float v) { return ray.sample(bilinear, fract(float2(u, v)), level(0)); }
float um(float v, float a) { v = saturate((v - a) * 2.f); return v * v * (3.f - 2.f * v); }
float3 sqa(float3 c) { return c * c + 0.05f; }
float3 hcr(constant Uniforms& u, Tex fg, Tex aux, float2 h, float2 q, int mat) {
    q = floor(h + q + 0.5f);
    q.x = clamp(q.x, 0.f, u.c[31].w);
    return material(pixel(aux, q)) == mat ? sqa(nvi(pixel(fg, q).rgb)) / sqa(nvi(pixel(fg, h).rgb)) : float3(1.f);
}
float2 solHonda(constant Uniforms& u) {
    return float2(u.c[32].x - 0.4f * u.c[86].y, u.c[10].y * 0.8f - u.c[32].y);
}
void hondaEffect(constant Uniforms& u, Tex fg, Tex aux, Tex ray, float2 h, int mat, float prof,
                 float3 fl, float sF, thread float3& C, thread float3& outL) {
    float4 pm = u.c[30];
    float3 ag = u.c[31].rgb;
    float4 lc2 = u.c[32], lc3 = u.c[33], lc4 = u.c[34];
    float4 stZ = u.c[5], stD = u.c[7];
    float4 y0 = u.c[86], y1 = u.c[87], y2 = u.c[88], y3 = u.c[89];
    float t = y1.x * pm.x;
    float x = h.x - u.c[10].x * 0.8f;
    float y = h.y - (u.c[10].y + 20.f) * 0.8f;
    float ph = 6.2831853f * t;
    float s6 = mat == 6 ? 1.f : 0.f;
    float m4 = mat == 4 ? 1.f : 0.f;
    float s4 = (y < 27.f || prof > -0.01f) ? m4 : 0.f;
    float4 of = float4(0);
    float3 su = float3(0);
    float den = um(hm(ray, x * pm.w, 0.25f).a + 0.05f * sin(ph + x * lc2.z), 0.5f);
    float g = 0.25f + lc2.w * den;
    float pie = saturate(-0.05f * x);
    if (y > -lc3.x && y < 0.f && s6 > 0.f) {
        float w = saturate((y + lc3.x) * 0.25f) * saturate((lc3.y * y - lc3.z - x) * 0.25f);
        float p = 1.f + y * lc2.z;
        float2 uv = float2(x * pm.y, y * pm.x) / p;
        float a = hm(ray, uv.x + t, uv.y + t).g;
        float b = hm(ray, uv.x - t, uv.y + 0.5f + t).g;
        of = float4(float2(a - b, 0.5f * (a + b - 1.f)) * lc3.w * p, 0.f, w);
        su = w * (0.3f * um(a * b * 1.5f, lc4.x) + 0.1f * a) * ag;
    }
    if (y >= 0.f && y < lc4.y && s4 > 0.f && x < 0.f) {
        float f = sqrt(y * lc4.z + 0.05f);
        float o = (hm(ray, x * pm.x, y * pm.x - 2.f * t).a - 0.5f) * 0.05f * y;
        float lf = saturate(y * 0.1f - 1.5f);
        float a = hm(ray, (x + o) * pm.y, f * 0.25f - 3.f * t).b;
        float b = hm(ray, (x - o) * pm.y + 0.5f, f * 0.25f - 2.f * t).b;
        of = float4((a - b) * lc3.w * g, 0.f, 0.25f * g * lf, 1.f);
        su = pie * g * (um(lc4.w * (a + b), 0.5f - 0.25f * den) * (0.25f + 0.25f * den) * (0.5f + 0.5f * lf)
                        + 0.25f * a * saturate(1.f - 0.25f * abs(y - 6.f))) * ag;
    }
    if (of.w > 0.f)
        C = mix(C * mix(float3(1.f), hcr(u, fg, aux, h, of.xy, mat), of.w), lc4.w * ag, of.z) + su;
    if (s4 + s6 > 0.f || mat == 1) {
        if (y > stZ.x) {
            float q = hm(ray, x * pm.x, y * pm.x + t).a;
            float r = hm(ray, x * pm.x, y * pm.x - 2.f * t).g;
            float d = y - stZ.y;
            float e = pie * exp(-square(d / (stZ.z + stZ.w * den))) * um(lc4.w * (q + r), lc4.x - 0.25f * den);
            float k = pie * saturate(0.25f * d) * exp(-d / (stD.x + stD.y * den)) * (1.f - s4);
            float z = hm(ray, x * pm.y, d * pm.x * 2.f - t).g * hm(ray, x * pm.y + 0.5f, d * pm.x * 2.f - 2.f * t).g;
            C = mix(C * (1.f - 0.25f * k) + k * (0.5f * um(z, stD.z) + 0.05f) * ag, stD.w * ag, y1.y * e);
        }
    }
    float va = um(lc4.w * (hm(ray, x * pm.z, y * pm.y + t).a + hm(ray, x * pm.z + 0.5f, y * pm.x + t).a), y1.z)
             * saturate(0.25f - y1.w * y) * exp(min(y, 0.f) * y2.x) * saturate(0.5f - y2.y * x)
             * (1.f - sF) * (mat == 5 ? 0.25f : 1.f) * (1.f - m4 * step(y, -1.f));
    C = mix(C, y1.y * ag, lc4.w * va);
    float b = ray.sample(bilinear, float2((h.x + 4.f * y0.y) * y3.x, (y + y3.y) * pm.z), level(0)).r;
    b *= b * exp(-h.x * pm.z * 1.5f) * (y3.z + 0.05f * sin(ph + x * lc2.z) + lc4.w * va);
    b *= (1.f - lc2.w * sF) * (1.f - lc4.w * m4 * step(y, -1.f));
    float2 D = h - solHonda(u);
    D.y *= AY;
    float r = length(D);
    float ang = r > 1e-6f ? atan2(D.y, D.x) : 0.f;
    float v = 1.f - lc2.w * sF;
    float lScalar = 0.5f * b + v * (exp(-square(r * y3.w)) + (0.4f + 0.3f * square(square(sin(ang * 3.f + 0.5f)))) * exp(-r * y2.x));
    C *= 1.f + stD.w * b;
    outL = lScalar * float3(1.f, 0.90f, 0.70f) + fl * (4.5f - 3.f * sF);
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
float4 pisoEn(Tex fg, Tex aux, float x, float y) {
    float2 q = float2(x, y);
    int m = material(pixel(aux, q));
    return (m == 6 || m == 1) ? float4(lin(pixel(fg, q).rgb), 1.f) : float4(0);
}
float pisoDx(constant Uniforms& u, float2 h) {
    float v = h.y + 4.f * (u.c[86].z - u.c[89].y);
    float fila = floor(v / 4.f);
    float d = u.c[86].w - 235.f;
    return fila >= 176.f ? 4.f * (d * 0.0096f * ((v + 0.5f) / 4.f - 200.5f) - 0.5f - floor(d * 0.0096f * (fila - 200.f) + 0.001f)) : 0.f;
}
float3 pisoAmanecer(constant Uniforms& u, Tex fg, Tex aux, float2 h, float3 c0) {
    float v = h.y + 4.f * (u.c[86].z - u.c[89].y);
    float dx = pisoDx(u, h);
    float3 c = c0;
    if (dx != 0.f) {
        float x = h.x + dx, x0 = floor(x), t = x - x0;
        float4 a = pisoEn(fg, aux, clamp(x0, 0.f, 1535.f), h.y);
        float4 b = pisoEn(fg, aux, clamp(x0 + 1.f, 0.f, 1535.f), h.y);
        float w = a.a * (1.f - t) + b.a * t;
        if (w > 0.01f) c = (a.rgb * (1.f - t) + b.rgb * t) / w;
    }
    float e = v - 810.f;
    if (e > 0.f) {
        float H = e / 0.27f;
        float y = h.y - e - H;
        float x = h.x + 1.05f * e;
        float rx = 3.f + 0.05f * H, ry = 4.f + 0.09f * H;
        float s = 0;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) {
                float2 q = floor(float2(x + i * rx, y + j * ry) + 0.5f);
                if (q.y >= 0.f && q.x >= 0.f && q.x < 1536.f)
                    s += fpt(aux, q) * (i == 0 ? 1.4f : 0.8f) / 9.f;
            }
        float l = dot(c, luma);
        c *= 1.f - saturate(s) * (0.50f + 0.28f * smoothstep(0.04f, 0.22f, l)) * exp(-H / 700.f) * float3(1.f, 0.97f, 0.90f);
    }
    return c;
}
float2 solXY(constant Uniforms& u) { return float2(u.c[10].x, u.c[10].y + 20.f) * 0.8f; }
void amanecerEffect(constant Uniforms& u, Tex aux, Tex ray, float2 h, int mat, float3 fl0, float sF,
                    thread float3& C, thread float3& outL) {
    float2 S = solXY(u);
    float2 D = float2(h.x + 0.5f - S.x, (h.y + 0.5f - S.y) * AY);
    float dlen = length(D);
    float r = dlen + 0.001f;
    float2 uvDir = D / r;
    float2 fs = max(float2(0), max(-S, S - float2(1536.f, 896.f)));
    float fuera = length(fs);
    float an = dlen > 1e-6f ? atan2(uvDir.x, uvDir.y) : 0.f;
    float3 tb = ray.sample(bilinear, float2(an / 3.44f + 0.5f, (u.c[86].w - 235.f) / 386.f + 0.5f), level(0)).rgb;
    float izq = smoothstep(1250.f, 1600.f, h.x + 4.f * (u.c[86].y - u.c[89].x));
    float vis = tb.g * exp(-fuera / 300.f);
    float v = h.y + 4.f * (u.c[86].z - u.c[89].y);
    float ph = 6.2831853f * u.c[87].x / 256.f;
    float ob = mat == 7 ? 1.f : 0.f;
    float fx = mat == 5 ? 1.f : 0.f;
    float ge = mat == 4 ? 1.f : 0.f;
    float pi_ = (v >= 704.f && (mat == 6 || mat == 1)) ? 1.f : 0.f;
    float ta = 1.5707963f - an + 0.012f * sin(ph);
    float pa = 0.5f + 0.25f * sin(ta * 13.f + 0.6f) + 0.15f * sin(ta * 27.f + 2.1f + ph) + 0.10f * sin(ta * 49.f + 4.f - ph);
    float hueco = izq * mix(tb.b, tb.r, smoothstep(40.f, 190.f, r)) * smoothstep(-0.12f, 0.30f, uvDir.y)
                * smoothstep(20.f, 120.f, r) * exp(-max(r - 80.f, 0.f) / 640.f) * exp(-fuera / 420.f);
    float rayAmt = hueco * (0.22f + 0.78f * smoothstep(0.30f, 0.72f, pa));
    float kf = 1.f - sF;
    float kr = (1.f - ob) * (1.f - 0.75f * fx) * (1.f - 0.78f * ge);
    float lu = dot(C, luma);
    float agua = (mat == 6 && v > 486.f && v < 704.f)
               ? exp(-square(D.x / (60.f + 0.35f * (v - 486.f)))) * (0.25f + 0.75f * vis) : 0.f;
    C *= 1.f - 0.16f * saturate(hueco - rayAmt) * kr * kf * (1.f - pi_);
    C *= 1.f + kf * (kr * rayAmt * mix(1.25f, 2.4f, pi_) + agua * (0.35f + 5.f * lu)) * float3(1.f, 0.86f, 0.60f);
    outL = rayAmt * (kr * kf * mix(0.62f, 0.24f, pi_) + 0.05f * sF) * float3(1.f, 0.73f, 0.35f);
    if (sF > 0.f && ob == 0.f) {
        float2 d = -float2(uvDir.x, uvDir.y / AY);
        float dl = length(d);
        if (dl > 1e-6f) d /= dl;
        float c = 0;
        for (int j = 1; j <= 7; ++j) c += fpt(aux, floor(h + 0.5f + d * (j * 2.6f)));
        c = 1.f - c / 7.f;
        c = c * c * sF * saturate(2.4f * hueco);
        C *= 1.f + 2.8f * c * float3(1.f, 0.74f, 0.40f);
        outL += 0.22f * c * float3(1.f, 0.70f, 0.30f);
    }
    float kb = (1.f - 0.60f * sF) * (1.f - 0.6f * fx);
    float fo = 0.20f + 0.80f * vis;
    outL += kb * fo * (2.f * exp(-square(r / 36.f)) * float3(1.f, 0.86f, 0.56f)
                     + 1.25f * exp(-square(r / 86.f)) * float3(1.f, 0.60f, 0.22f)
                     + 0.5f * exp(-r / 150.f) * (1.f - 0.45f * ob) * float3(1.f, 0.58f, 0.22f));
    float f = 2.1f * vis * (1.f - 0.55f * sF);
    if (f > 0.002f) {
        float3 fl = fl0 + exp(-square((r - 235.f) / 7.f)) * 0.055f * float3(1.f, 0.72f, 0.42f);
        outL += fl * f;
    }
}

// v24s: Sagat Buddha sun (cS0..cS2, sol_src_ps / sol_rays_ps / sol_vis_ps / sun_disc / sun_effects).
constant float SUN_PI = 3.14159265f;
float2 sunmap(constant Uniforms& u, Tex sunMapTex, float2 h) {
    float2 uv = h + 0.5f + u.c[65].xy;
    if (uv.x < 0.f || uv.y < 0.f || uv.x >= u.c[65].z || uv.y >= u.c[65].w) return float2(0.f);
    return sunMapTex.sample(bilinear, uv / u.c[65].zw, level(0)).rg;
}
float libreAt(constant Uniforms& u, Tex aux, Tex sunMapTex, float2 h) {
    int m = material(pixel(aux, h));
    return (m == 7 || (m <= 1 && h.y < 600.f)) ? sunmap(u, sunMapTex, h).r : 0.f;
}
float2 angpat(Tex sunLut, float th) {
    return sunLut.sample(bilinear, float2(fract((th + SUN_PI) / (2.f * SUN_PI)), 0.5f), level(0)).rg;
}
fragment float4 solSrcPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                           Tex aux [[texture(0)]], Tex sunMapTex [[texture(1)]], Tex sunLut [[texture(2)]]) {
    float2 q = floor(pos.xy);
    float2 hb = q * 4.f;
    float lib = 0.25f * (libreAt(u, aux, sunMapTex, hb) + libreAt(u, aux, sunMapTex, hb + float2(2, 0))
                       + libreAt(u, aux, sunMapTex, hb + float2(0, 2)) + libreAt(u, aux, sunMapTex, hb + float2(2, 2)));
    float rz = 0.40f + 0.60f * sunmap(u, sunMapTex, hb + 2.f).g;
    float2 s = u.c[64].yz / 4.f;
    float2 dq = q - s;
    float th = (dq.x == 0.f && dq.y == 0.f) ? 0.f : atan2(dq.y, dq.x);
    float rr = length(dq) * 4.f;
    float2 g = angpat(sunLut, th);
    float patron = 0.20f + 0.80f * g.x * g.x;
    float largo = 448.f * (0.65f + 0.70f * g.y);
    float nucleo = 1.f - 0.55f * saturate(1.2f - rr / u.c[64].w);
    float arriba = 0.35f + 0.65f * saturate(dq.y * 4.f / 70.4f + 0.6f);
    return float4(lib * exp(-rr / largo) * patron * rz * nucleo * arriba, lib * rz, 0.f, 1.f);
}
fragment float4 solVisPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                           Tex aux [[texture(0)]], Tex sunMapTex [[texture(1)]]) {
    (void)pos;
    float2 S = u.c[64].yz;
    float r = u.c[64].w;
    float vis = 0.f, n = 0.f;
    bool inside = S.x >= 0.f && S.y >= 0.f && S.x < 1536.f && S.y < 896.f;
    if (inside) {
        for (int j = -6; j <= 6; ++j)
            for (int i = -6; i <= 6; ++i) {
                float2 o = float2(float(i), float(j)) * r / 6.f;
                if (dot(o, o) < r * r) {
                    float2 p = floor(S + o);
                    if (p.x >= 0.f && p.y >= 0.f && p.x < 1536.f && p.y < 896.f) {
                        vis += libreAt(u, aux, sunMapTex, p);
                        n += 1.f;
                    }
                }
            }
    } else {
        float2 b = clamp(floor(S), float2(0.f), float2(1535.f, 895.f));
        for (int j = -2; j <= 2; ++j)
            for (int i = -4; i <= 4; ++i) {
                float2 p = clamp(b + float2(float(i * 8), float(j * 8)), float2(0.f), float2(1535.f, 895.f));
                vis += libreAt(u, aux, sunMapTex, p);
                n += 1.f;
            }
    }
    vis = n > 0.f ? vis / n : 0.f;
    float dout = length(max(float2(0.f), max(-S, S - float2(1536.f, 896.f))));
    float f = dout <= 0.f ? vis : max(vis, 0.6f * min(1.f, dout / 120.f)) * exp(-dout / 720.f);
    return float4(vis, f, 0.f, 1.f);
}
fragment float4 solRaysPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
                            Tex sunLut [[texture(0)]], Tex sunSrc [[texture(1)]]) {
    float2 q = floor(pos.xy);
    float2 s = u.c[64].yz / 4.f;
    float2 st = (s - q) / 128.f;
    float acc = 0.f, vis = 0.f, w = 1.f, tot = 0.f;
    for (int i = 0; i < 128; ++i) {
        float2 p = q + st * float(i);
        float2 v = (p.x < 0.f || p.y < 0.f || p.x > 383.f || p.y > 223.f)
                 ? float2(0.f) : filtered(sunSrc, p + 0.5f).rg;
        acc += v.x * w;
        vis += v.y;
        tot += w;
        w *= 0.985f;
    }
    acc /= tot;
    vis /= 128.f;
    float2 dq = q - s;
    float th = (dq.x == 0.f && dq.y == 0.f) ? 0.f : atan2(dq.y, dq.x);
    float rr = length(dq) * 4.f;
    float2 g = angpat(sunLut, th);
    float patron = 0.20f + 0.80f * g.x * g.x;
    float frente = patron * exp(-rr / 720.f) * saturate(vis * 2.5f) * saturate(dq.y / 24.f);
    return float4((acc + frente * 0.22f / 0.90f) * 0.90f, 0.f, 0.f, 1.f);
}
float hexmask(float2 d, float r) {
    float dd = length(d);
    float ang = dd > 1e-6f ? atan2(d.y, d.x) : 0.f;
    float k = cos(SUN_PI / 6.f) / cos(fmod(ang + SUN_PI / 6.f + 2.f * SUN_PI, SUN_PI / 3.f) - SUN_PI / 6.f);
    return saturate((r * k - dd) / 2.4f);
}
float4 sunDisc(constant Uniforms& u, float2 h) {
    float r = u.c[64].w;
    float2 d0 = (h + 0.5f - u.c[64].yz) / r;
    float uu = d0.x, v = d0.y;
    float u2 = uu + 0.018f * sin(v * 19.f + 1.3f) * saturate(v / 0.4f);
    float v2 = v > 0.f ? v / 0.92f : v;
    float d = sqrt(u2 * u2 + v2 * v2);
    float disco = saturate((1.f - d) * r / 3.2f + 0.5f);
    float t = square(saturate(d));
    float3 col = float3(1.f, 0.88f, 0.45f) * 2.8f * (1.f - t) + float3(1.f, 0.52f, 0.04f) * 1.5f * t;
    float b = saturate((v - 0.10f) / 0.90f);
    col *= (1.f - b) + b * float3(1.f, 0.58f, 0.38f) * 0.60f;
    float K5 = 41.1f / 88.f;
    float banda = (1.f - 0.11f * exp(-square((v - 0.42f) * r / (3.f * K5 * 0.8f))))
                * (1.f - 0.18f * exp(-square((v - 0.60f) * r / (5.f * K5 * 0.8f))))
                * (1.f - 0.21f * exp(-square((v - 0.79f) * r / (4.f * K5 * 0.8f))));
    return float4(col * banda, disco);
}
float3 sunEffects(constant Uniforms& u, Tex sunRays, Tex sunVis, float2 h, float lib, float occ) {
    float K = 0.8f, K5 = 41.1f / 88.f;
    float r = u.c[64].w;
    float2 S = u.c[64].yz;
    float2 dv = h + 0.5f - S;
    float dp = length(dv);
    float2 vf = sunVis.read(uint2(0, 0)).rg;
    float vis = vf.x, f = vf.y;
    float vh = 0.35f + 0.65f * vis;
    float3 c = float3(0.f);
    float ry = filtered(sunRays, (h + 0.5f) * 0.25f).r;
    c += ry * (1.f - 0.94f * occ) * float3(1.f, 0.68f, 0.36f);
    float halo = 0.28f * exp(-dp * dp / (2.f * square(1.f * r)))
               + 0.10f * exp(-dp * dp / (2.f * square(2.2f * r)))
               + 0.03f * exp(-dp * dp / (2.f * square(5.f * r)));
    float est = 0.10f * K5 * exp(-dv.x * dv.x / (2.f * square(380.f * K5 * K)) - dv.y * dv.y / (2.f * square(4.f * K)));
    c += ((halo * (0.35f + 0.65f * lib) + est) * vh) * (1.f - 0.88f * occ) * float3(1.f, 0.60f, 0.30f);
    if (f >= 0.01f) {
        float FI = 2.24f * K5 * 1.30f;
        float2 C = float2(768.f, 448.f);
        float3 fl = float3(0.f);
        float ts[8] = {0.30f, 0.55f, 0.80f, 1.05f, 1.30f, 1.55f, 1.85f, 2.20f};
        float rads[8] = {26.f, 44.f, 16.f, 70.f, 120.f, 36.f, 90.f, 24.f};
        float Is[8] = {0.20f, 0.14f, 0.16f, 0.09f, 0.07f, 0.12f, 0.06f, 0.14f};
        int tipos[8] = {0, 1, 0, 1, 2, 1, 0, 1};
        float3 cols[8] = {
            float3(1.f, 0.70f, 0.40f), float3(0.95f, 0.55f, 0.30f), float3(0.70f, 0.85f, 1.f), float3(0.80f, 0.50f, 0.90f),
            float3(1.f, 0.65f, 0.35f), float3(0.55f, 0.90f, 0.80f), float3(1.f, 0.55f, 0.30f), float3(1.f, 0.85f, 0.60f)
        };
        for (int e = 0; e < 8; ++e) {
            float rad = rads[e] * K5 * K;
            float2 P = S + (C - S) * ts[e];
            float2 d = h + 0.5f - P;
            float dd = length(d);
            float m;
            if (tipos[e] == 1) m = hexmask(d, rad) * (0.6f + 0.4f * dd / rad);
            else if (tipos[e] == 2) m = exp(-square((dd - rad) / (5.f * K)));
            else m = saturate((rad - dd) / (4.f * K)) * (0.5f + 0.5f * square(dd / rad));
            fl += m * Is[e] * FI * f * cols[e];
        }
        fl += exp(-dv.x * dv.x / (2.f * square(420.f * K5 * K)) - dv.y * dv.y / (2.f * square(5.f * K))) * 0.21f * K5 * f * float3(1.f, 0.78f, 0.42f);
        c += fl * (1.f - 0.6f * occ);
    }
    if (vis > 0.01f) {
        float uu = dp / r;
        float bl = 0.50f * exp(-max(uu - 1.f, 0.f) / 0.45f) * square(min(uu, 1.f)) + 0.06f * exp(-uu * uu / (2.f * square(2.4f)));
        c += bl * vis * (1.f - 0.6f * occ) * float3(1.f, 0.66f, 0.34f);
    }
    return c;
}

fragment float4 lightPass(float4 pos [[position]], constant Uniforms& u [[buffer(0)]],
    Tex fg [[texture(0)]], Tex aux [[texture(1)]], Tex behind [[texture(2)]],
    Tex rows [[texture(3)]], Tex mask [[texture(4)]], Tex axis [[texture(5)]],
    Tex stage [[texture(6)]], Tex actors [[texture(7)]], Tex s1 [[texture(8)]], Tex f1 [[texture(9)]],
    Tex s2 [[texture(10)]], Tex f2 [[texture(11)]], Tex s3 [[texture(12)]], Tex f3 [[texture(13)]],
    Tex ray [[texture(14)]]) {
    float2 h = floor(pos.xy);
    float4 f = pixel(fg,h), ax = pixel(aux,h), b = kRefl ? pixel(behind,h) : float4(0);
    int mat = material(ax);
    float fc0 = (mat == 2 || mat == 3) ? 1.f : 0.f;
    const bool hasRefl = kRefl && u.c[56].x > 0.f;
    const bool bla = kBlanka && u.c[86].x > 0.f && u.c[90].w < 1.5f;
    const bool hon = kHonda && u.c[86].x > 0.f && u.c[90].w >= 1.5f && u.c[90].w < 2.5f;
    const bool sea = kKen && u.c[86].x > 0 && u.c[90].w > 2.5f;
    DhState dh = {0.f, 0.f, float3(0)};
    if (kDhCorrige && hasRefl && abs(u.c[58].x - 0.777f) < 0.001f &&
        (hon || h.y >= u.c[56].y) && (mat == 6 || mat == 1) && f.a > 0.f)
        dh = dhCorrige(fg, aux, behind, rows, h, mat, hon, f, ax);
    float nv = (hon && (mat == 1 || mat == 4 || mat == 6 || mat == 7)) ? 1.f : 0.f;
    if (kHonda) f.rgb = mix(f.rgb, nvi(f.rgb), nv);
    if (bla && (mat == 6 || mat == 1) && f.a > 0.f && h.y + 4.f * (u.c[86].z - u.c[89].y) >= 704.f) {
        f.rgb = srgb(pisoAmanecer(u, fg, aux, h, lin(f.rgb)));
        if (mat == 6 && u.c[0].x > u.c[8].y) {
            float x = h.x + pisoDx(u, h), x0 = floor(x);
            float4 a2 = pixel(aux, float2(clamp(x0, 0.f, 1535.f), h.y));
            float4 a3 = pixel(aux, float2(clamp(x0 + 1.f, 0.f, 1535.f), h.y));
            if (abs(a2.a - ax.a) + abs(a3.a - ax.a) < 0.002f) ax = mix(a2, a3, x - x0);
        }
        if (mat == 1 && u.c[0].x > u.c[8].y) {
            mat = 6;
            ax = float4(108.f, 214.f, 176.f + 0.36f * (h.y + 4.f * (u.c[86].z - u.c[89].y) - 704.f), 6.f) / 255.f;
        }
    }
    if (sea && hasRefl && mat == 6 && h.y < u.c[56].y)
        f.rgb = seaColor(u,h,f.rgb,rows,mask,ray);
    float3 color = f.rgb;
    bool floorPixel = hasRefl && h.y >= u.c[56].y;
    if ((mat == 2 || mat == 3) && f.a > 0 && ax.b > 0)
        color = srgb(fighterLight(u,aux,h,f,ax,mat, kSun ? s2.read(uint2(0, 0)).r : 0.f))*f.a;
    else if (u.c[0].x > u.c[8].y && (((mat == 4 || mat == 6 || mat == 7) && f.a > 0)
             || (mat == 1 && floorPixel && b.a > 0)))
        color = stageLight(u,aux,h,f,ax,b,floorPixel,hasRefl,dh,nv,hon,bla);
    { // v24w/v26e: fighter silhouette edge antialiasing (skips interior/background when gradf == 0)
        float2 g = gradf(aux, h);
        if (dot(g, g) > 1e-4f) {
            float S = (fcov(aux, h + float2(2.5f, 0.f)) + fcov(aux, h - float2(2.5f, 0.f))
                     + fcov(aux, h + float2(0.f, 2.5f)) + fcov(aux, h - float2(0.f, 2.5f))
                     + fcov(aux, h + float2(1.8f, 1.8f)) + fcov(aux, h - float2(1.8f, 1.8f))
                     + fcov(aux, h + float2(1.8f, -1.8f)) + fcov(aux, h - float2(1.8f, -1.8f))
                     + 2.f * fc0) * 0.1f;
            if (S > 0.02f && S < 0.98f) {
                float2 n = -normalize(g);
                float a = spriteEdgeAlpha(S);
                bool isF = (mat == 2 || mat == 3) && f.a > 0.f;
                if (isF && a < 1.f)
                    color = mix(pixel(fg, floor(h + n * 3.f + 0.5f)).rgb, color, a);
                else if (!isF && a > 0.f && mat != 5 && mat != 10) {
                    float4 f2 = pixel(fg, floor(h - n * 3.f + 0.5f));
                    float3 f2c = kHonda ? mix(f2.rgb, nvi(f2.rgb), nv) : f2.rgb;
                    color = mix(color, f2c, a * f2.a);
                }
            }
        }
    }
    if (kRefl && floorPixel && (mat == 6 || mat == 1 || mat == 0))
        color = srgb(floorLight(u,h,lin(color),b,dh,nv,rows,mask,axis,stage,actors,s1,f1,s2,f2,s3,f3));
    if (kSun && u.c[64].x > 0.f && mat != 9 && mat != 10 && !(mat == 1 && h.y < 600.f) && !(mat == 0 && h.y < 600.f)) {
        float3 c = lin(color);
        float2 sm = sunmap(u, s1, h);
        float lib = mat == 7 ? sm.r : 0.f;
        if (mat == 7) {
            float4 sd = sunDisc(u, h);
            float dc = sd.a * sm.r;
            c = c * (1.f - dc) + sd.rgb * dc;
        }
        float occ = (mat == 2 || mat == 3) ? 1.f : 0.f;
        color = srgb(tone(c + sunEffects(u, f1, s2, h, lib, occ)));
    }
    if ((hon || bla) && mat != 9 && mat != 10) {
        float3 C = lin(color), l = float3(0);
        float2 sl = hon ? solHonda(u) : solXY(u);
        float3 fl0 = destellos(h, sl);
        if (hon) hondaEffect(u, fg, aux, ray, h, mat, f.b - f.r, fl0, fc0, C, l);
        else amanecerEffect(u, aux, ray, h, mat, fl0, fc0, C, l);
        color = srgb(sumaLuz(C, l));
        if (kHonda) color = mix(color, nvOut(color), nv);
    }
    return float4(color,1);
}

fragment float4 hudPass(float4 pos [[position]], Tex world [[texture(0)]], Tex hud [[texture(1)]]) {
    uint2 p = uint2(pos.xy);
    return float4(overHUD(world.read(p).rgb,hud.read(p)),1);
}

kernel void checkMath(constant Probe* input [[buffer(0)]], device Result* output [[buffer(1)]],
                      uint index [[thread_position_in_grid]]) {
    output[index] = evaluate(input[index]);
}
