#pragma once
#include "light_math.h"
#include <array>
#include <stdexcept>
#include <string>

namespace render {
inline std::array<Probe, 8> probes() {
    std::array<Probe, 8> cases{};
    const float distances[] = {0, 50, 170, 240, 759, 760, 1080, 1100};
    const float values[] = {0, 0.0031308f, 0.00314f, 0.04045f, 0.04046f, 0.18f, 0.5f, 1};
    for (int i = 0; i < 8; ++i) {
        auto& p = cases[i];
        p.distance.x = distances[i];
        p.normal = {i / 7.f, i % 2 ? 0.5f : 0.9f, 0, 0};
        p.base = {values[i], values[7-i], 0.3f, i / 7.f};
        p.stage = {0.4f, 0.2f, 0.1f, 0.55f};
        p.fighter = {0.1f, 0.5f, 0.9f, 0.8f};
        p.lamp = {1.f, 0.62f, 0.3f, 1.21f};
        p.pool = {0.05f, 0.47f, 1.f, 0.35f};
        p.hud = {0.2f, 0.15f, 0.05f, 0.25f};
        p.lift = {i % 2 ? 0.35f : 1.0f, i % 2 ? 0.9f : 0.0f, 320.f + i * 273.5f, -2.f + i * 0.45f};
        p.wave = {i / 8.f, 0, -2.f, -3.f};
    }
    return cases;
}

inline double compare(const Result* results) {
    auto input = probes();
    double error = 0;
    auto check = [&](float actual, double reference) {
        if (!std::isfinite(actual)) throw std::runtime_error("Non-finite shader result");
        error = std::max(error, std::abs(actual-reference));
    };
    auto decode = [](double x) { return x <= 0.04045 ? x/12.92 : std::pow((x+0.055)/1.055, 2.4); };
    auto encode = [](double x) { return x <= 0.0031308 ? 12.92*x : 1.055*std::pow(x,1/2.4)-0.055; };
    auto lift = [](double r, double g, double b, double base, double bright) {
        if (base == 1.0 && bright == 0.0) return 1.0;
        double l = r * 0.2126 + g * 0.7152 + b * 0.0722;
        return base + bright * std::clamp((l - 0.15) / 0.5, 0.0, 1.2);
    };
    const double k0[] = {0.0011111111, -0.0019230769, 0.0009345794, 0.0006849315};
    const double k1[] = {2.59, 3.07, 0.1, -0.16};
    for (size_t i = 0; i < input.size(); ++i) {
        auto& p = input[i];
        auto& r = results[i];
        const double radii[] = {170,240,300}, cutoffs[] = {760,1080,1100};
        double d = p.distance.x;
        double x = p.normal.x*2.0-1, y = p.normal.y*2.0-1;
        check(r.normal.x,x);
        check(r.normal.y,y);
        check(r.normal.z,std::sqrt(std::max(0.,1-x*x-y*y)));
        double stageGain = lift(p.stage.x, p.stage.y, p.stage.z, p.lift.x, p.lift.y);
        double fighterGain = lift(p.fighter.x, p.fighter.y, p.fighter.z, p.lift.x, p.lift.y);
        for (int k = 0; k < 3; ++k) {
            double falloff = std::max(0.,1-d*d/(cutoffs[k]*cutoffs[k]));
            check(r.falloff[k],falloff*falloff*radii[k]*radii[k]/(radii[k]*radii[k]+d*d));
            double base = decode(p.base[k]);
            check(r.decoded[k],base);
            check(r.encoded[k],encode(p.base[k]));
            double ls = p.stage[k] * stageGain;
            double lf = p.fighter[k] * fighterGain;
            check(r.lifted[k], ls);
            double stage = base + p.stage.w*(ls*p.base.w-base);
            double fighter = stage + p.fighter.w*(lf*p.base.w-stage);
            double floor = fighter*(1+p.lamp[k]*p.lamp.w) + p.pool[k]*p.pool.w*p.base.w;
            check(r.composed[k],encode(floor)*(1-p.hud.w)+p.hud[k]);
        }
        for (int k = 0; k < 4; ++k) {
            double a = double(p.lift.z) * k0[k] + double(p.lift.w) * k1[k] +
                       (k < 2 ? double(p.wave.x) * (k == 0 ? p.wave.z : p.wave.w) : 0.0);
            a = (a - std::floor(a)) * 2.0 - 1.0;
            check(r.wave[k], 4.0 * a * (1.0 - std::abs(a)));
        }
        double nviX = double(p.base.x) * 0.8941176 + 0.1058824;
        check(r.extra.x, std::clamp(nviX * 1.1184211 - 0.1184211, 0.0, 1.0));
        check(r.extra.y, double(p.stage.x) + (1.0 - std::clamp(double(p.stage.x), 0.0, 1.0)) * (1.0 - std::exp(-double(p.fighter.x))));
        check(r.extra.z, double(p.stage.y) + (1.0 - std::clamp(double(p.stage.y), 0.0, 1.0)) * (1.0 - std::exp(-double(p.fighter.y))));
        check(r.extra.w, std::clamp(0.5 + (double(p.base.w) - 0.5) / 0.12 / 0.9, 0.0, 1.0));
        double lx = double(p.lamp.x) * 1.4, ly = double(p.lamp.y) * 1.4, lz = double(p.lamp.z) * 1.4;
        double mx = std::max(lx, std::max(ly, lz));
        double over = std::max(mx - 0.85, 0.0);
        double peak = mx > 0.85 ? 0.85 + over / (1.0 + over / 0.15) : mx;
        check(r.special.x, lx * (peak / std::max(mx, 1e-6)));
        double hqx = std::abs(double(p.base.x) * 40.0 - 20.0), hqy = std::abs(double(p.base.y) * 30.0 - 15.0);
        check(r.special.y, std::max(hqx * 0.8660254 + hqy * 0.5, hqy));
        double bd = d * 0.25, bs = 8.0 + double(p.base.w) * 82.0;
        double bRef = bs < 15.0 ? std::clamp(0.5 - (bd - 30.0) / (2.5 * bs), 0.0, 1.0)
                                : (1.0 - std::exp(-900.0 / (2.0 * bs * bs))) * std::exp(-bd * bd / (2.0 * bs * bs + 900.0));
        check(r.special.z, bRef);
        double dip = double(p.base.w);
        double bgRef = double(p.stage.x);
        if (dip > 0.0) {
            double sp = std::clamp(encode(bgRef), 0.0, 1.0);
            double sc = sp * sp * (3.0 - 2.0 * sp);
            bgRef = decode(sp + dip * 0.65 * (sc - sp)) * (1.0 - dip * 0.18);
        }
        check(r.special.w, bgRef);
    }
    if (error > 0.00002) throw std::runtime_error("Light math mismatch: " + std::to_string(error));
    return error;
}

inline std::array<FxProbe, 12> fxProbes() {
    std::array<FxProbe, 12> cases{};
    // 0..5: Motion trails (estelas, pl >= 10), covering front / behind P1 / behind both / behind P2
    cases[0] = {{410.5f, 520.5f, 2.f, 1.0f}, {420.f, 520.f, 380.f, 520.f}, {5.0f, 1.35f, 10.f, 1.1f}, {0.95f, 0.85f, 0.72f, 0.f}, {0.42f, 0.35f, 0.30f, 0.f}, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}};
    cases[1] = {{410.5f, 520.5f, 2.f, 1.0f}, {420.f, 520.f, 380.f, 520.f}, {5.0f, 1.35f, 11.f, 1.1f}, {0.95f, 0.85f, 0.72f, 0.f}, {0.42f, 0.35f, 0.30f, 0.f}, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}};
    cases[2] = {{410.5f, 522.5f, 3.f, 1.0f}, {420.f, 520.f, 380.f, 520.f}, {5.0f, 1.35f, 11.f, 1.1f}, {0.95f, 0.85f, 0.72f, 0.f}, {0.42f, 0.35f, 0.30f, 0.f}, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}};
    cases[3] = {{405.5f, 521.5f, 3.f, 1.0f}, {420.f, 520.f, 380.f, 520.f}, {4.5f, 1.20f, 12.f, 0.9f}, {0.20f, 0.55f, 0.95f, 0.f}, {0.25f, 0.30f, 0.40f, 0.f}, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}};
    cases[4] = {{405.5f, 521.5f, 2.f, 1.0f}, {420.f, 520.f, 380.f, 520.f}, {4.5f, 1.20f, 13.f, 0.9f}, {0.20f, 0.55f, 0.95f, 0.f}, {0.25f, 0.30f, 0.40f, 0.f}, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}};
    cases[5] = {{405.5f, 521.5f, 3.f, 1.0f}, {420.f, 520.f, 380.f, 520.f}, {4.5f, 1.20f, 13.f, 0.9f}, {0.20f, 0.55f, 0.95f, 0.f}, {0.25f, 0.30f, 0.40f, 0.f}, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}};
    // 6..8: Sparks (chispas, pl = 0): head, tapered mid-tail, degenerate zero-length & clamped radius
    cases[6] = {{701.5f, 601.5f, 0.f, 0.78f}, {700.f, 600.f, 660.f, 620.f}, {4.5f, 2.40f, 0.f, 0.46f}, {0.10f, 0.52f, 1.00f, 1.0f}, {0.30f, 0.35f, 0.45f, 1.0f}, {0.15f, 0.40f, 0.90f, 0.65f}, {0.50f, 0.f, 0.f, 0.f}};
    cases[7] = {{678.5f, 613.5f, 0.f, 0.85f}, {700.f, 600.f, 660.f, 620.f}, {6.0f, 1.85f, 0.f, 0.46f}, {1.00f, 0.65f, 0.12f, 0.8f}, {0.50f, 0.45f, 0.38f, 1.0f}, {0.60f, 0.35f, 0.08f, 0.40f}, {0.25f, 0.f, 0.f, 0.f}};
    cases[8] = {{500.5f, 501.0f, 0.f, 0.92f}, {500.f, 500.f, 500.f, 500.f}, {0.2f, 1.50f, 0.f, 0.46f}, {0.85f, 0.25f, 0.95f, 0.6f}, {0.18f, 0.22f, 0.28f, 0.f}, {0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}};
    // 9..11: Arcs (arcos / shock rings / lightning, pl = 1): saturated opacity, halo tail, full floor reflection + dip
    cases[9] = {{820.5f, 540.5f, 0.f, 0.72f}, {840.f, 540.f, 800.f, 540.f}, {3.2f, 3.20f, 1.f, 0.40f}, {0.12f, 0.50f, 1.00f, 0.8f}, {0.60f, 0.58f, 0.52f, 1.0f}, {0.25f, 0.60f, 1.20f, 0.80f}, {0.90f, 0.f, 0.f, 0.f}};
    cases[10] = {{820.5f, 548.5f, 0.f, 0.88f}, {840.f, 540.f, 800.f, 540.f}, {4.0f, 1.60f, 1.f, 0.46f}, {1.00f, 0.82f, 0.14f, 1.0f}, {0.22f, 0.20f, 0.18f, 1.0f}, {0.50f, 0.42f, 0.10f, 0.30f}, {0.0f, 0.f, 0.f, 0.f}};
    cases[11] = {{905.5f, 760.5f, 0.f, 0.65f}, {900.f, 755.f, 870.f, 770.f}, {3.5f, 2.10f, 1.f, 0.35f}, {0.75f, 0.35f, 0.98f, 0.9f}, {0.15f, 0.16f, 0.24f, 1.0f}, {0.80f, 0.40f, 1.10f, 0.55f}, {0.70f, 0.f, 0.f, 0.f}};
    return cases;
}

inline double compareFx(const FxResult* results) {
    auto input = fxProbes();
    double error = 0;
    auto check = [&](float actual, double reference) {
        if (!std::isfinite(actual)) throw std::runtime_error("Non-finite fx shader result");
        error = std::max(error, std::abs(actual - reference));
    };
    auto decode = [](double x) { return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
    auto encode = [](double x) { x = std::max(x, 0.0); return x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1.0 / 2.4) - 0.055; };
    auto satura = [](double er, double eg, double eb, double& or_, double& og, double& ob) {
        double m = std::max(er, std::max(eg, eb));
        double k = (1.0 - std::exp(-m)) / std::max(m, 1e-6);
        or_ = er * k; og = eg * k; ob = eb * k;
    };
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& p = input[i];
        const auto& res = results[i];
        double px = p.pAux.x, py = p.pAux.y, auxMat = p.pAux.z, dipFactor = p.pAux.w;
        double x1 = p.a.x, y1 = p.a.y, x0 = p.a.z, y0 = p.a.w;
        double dx = x1 - x0, dy = y1 - y0;
        double r = std::max<double>(p.b.x, 0.6), I = p.b.y, pl = p.b.z, hq = p.b.w;
        double cr = p.c.x, cg = p.c.y, cb = p.c.z, cw = p.c.w;
        double L2 = dx * dx + dy * dy;
        double t = L2 > 1e-6 ? std::clamp(((px - x0) * dx + (py - y0) * dy) / L2, 0.0, 1.0) : 1.0;
        double qx = px - (x0 + t * dx), qy = py - (y0 + t * dy);
        double d2 = qx * qx + qy * qy;
        double pr = 0, pg = 0, pb = 0, pa = 0, wc = 0;
        if (pl > 9.5) {
            double capa = pl - 10.0, ve = 1.0;
            double core = I * std::exp(-d2 / (r * r));
            if (capa > 0.5) {
                if ((capa < 2.5 && std::abs(auxMat - 2.0) < 0.5) ||
                    (capa > 1.5 && std::abs(auxMat - 3.0) < 0.5)) ve = 0.0;
            }
            pr = core * cr * ve; pg = core * cg * ve; pb = core * cb * ve; pa = core * hq * ve;
            wc = 0.0;
        } else {
            double core = 0, halo = 0, cen = 0;
            if (pl > 0.5) {
                core = std::exp(-d2 / (r * r));
                halo = std::exp(-d2 / (r * r * 13.0));
                cen = std::exp(-d2 / (r * r * 0.22));
            } else {
                double rr = r * (0.45 + 0.55 * t);
                core = std::exp(-d2 / (rr * rr)) * (0.22 + 0.78 * t);
                double qhx = px - x1, qhy = py - y1;
                halo = std::exp(-(qhx * qhx + qhy * qhy) / (r * r * 11.0));
                cen = std::exp(-d2 / (rr * rr * 0.16)) * (0.15 + 0.85 * t);
            }
            double emit = I * (core + halo * hq);
            double cmax = std::max(cr, std::max(cg, cb));
            pr = emit * cr; pg = emit * cg; pb = emit * cb;
            pa = std::min(I * cmax, 2.5) * (1.1 * core + 0.65 * hq * halo);
            wc = I * 0.55 * cw * cen;
        }
        check(res.particle.x, pr);
        check(res.particle.y, pg);
        check(res.particle.z, pb);
        check(res.particle.w, pa);
        double sr, sg, sb;
        satura(pr, pg, pb, sr, sg, sb);
        check(res.satWhite.x, sr);
        check(res.satWhite.y, sg);
        check(res.satWhite.z, sb);
        check(res.satWhite.w, wc);
        double o[3] = { decode(p.litRefl.x) * dipFactor, decode(p.litRefl.y) * dipFactor, decode(p.litRefl.z) * dipFactor };
        double mkx = p.reflMk.w, mky = p.extra.x, reflStrength = p.litRefl.w;
        if (mkx > 0.0005 && reflStrength > 0.0) {
            double k = reflStrength * mkx * (0.6 + 0.4 * mky);
            double rr, rg, rb;
            satura(p.reflMk.x * k, p.reflMk.y * k, p.reflMk.z * k, rr, rg, rb);
            double rf[3] = { rr, rg, rb };
            for (int c = 0; c < 3; ++c) o[c] += (1.0 - std::clamp(o[c], 0.0, 1.0)) * rf[c];
        }
        double a0[3] = { sr, sg, sb };
        double ea = std::exp(-pa), ew = 1.0 - std::exp(-wc);
        for (int c = 0; c < 3; ++c) {
            o[c] = std::clamp(o[c], 0.0, 1.0) * ea;
            o[c] += (1.0 - o[c]) * a0[c];
            o[c] += (1.0 - o[c]) * ew;
            check(res.comp[c], encode(o[c]));
        }
    }
    if (error > 0.00002) throw std::runtime_error("FX math mismatch: " + std::to_string(error));
    return error;
}
}
