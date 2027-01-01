#include "compare.h"
#include <cstdio>

int main() {
    auto inputs = render::probes();
    std::array<Result, inputs.size()> results;
    for (size_t i = 0; i < inputs.size(); ++i) results[i] = evaluate(inputs[i]);
    // Verify Ryu identity (lift=1, bright=0) is bit-exact.
    for (size_t i = 0; i < inputs.size(); i += 2) {
        auto& s = inputs[i].stage;
        auto& l = results[i].lifted;
        if (l.x != s.x || l.y != s.y || l.z != s.z) {
            fprintf(stderr, "Identity liftReflect altered input at probe %zu\n", i);
            return 1;
        }
    }
    printf("%zu probes, 240 comparisons, max absolute error %.9g\n", inputs.size(), render::compare(results.data()));
    auto mustReject = [&](const char* label, auto mutate) {
        auto altered = results;
        mutate(altered);
        try {
            render::compare(altered.data());
        } catch (const std::runtime_error&) {
            printf("Negative control: rejected %s\n", label);
            return true;
        }
        fprintf(stderr, "Negative control FAILED for %s\n", label);
        return false;
    };
    if (!mustReject("altered HUD composite", [](auto& r) { r[0].composed.x += 0.01f; })) return 1;
    if (!mustReject("altered reflection lift", [](auto& r) { r[1].lifted.x += 0.01f; })) return 1;
    if (!mustReject("altered sea wave", [](auto& r) { r[1].wave.x += 0.01f; })) return 1;
    if (!mustReject("altered NVI/NV roundtrip", [](auto& r) { r[2].extra.x += 0.01f; })) return 1;
    if (!mustReject("altered sumaLuz", [](auto& r) { r[3].extra.y += 0.01f; })) return 1;
    if (!mustReject("altered sprite edge AA", [](auto& r) { r[4].extra.w += 0.01f; })) return 1;
    if (!mustReject("altered tonemapHue", [](auto& r) { r[5].special.x += 0.01f; })) return 1;
    if (!mustReject("altered blurDisc", [](auto& r) { r[6].special.z += 0.01f; })) return 1;
    if (!mustReject("altered bisonGrade", [](auto& r) { r[7].special.w += 0.01f; })) return 1;

    auto fxInputs = render::fxProbes();
    std::array<FxResult, fxInputs.size()> fxResults;
    for (size_t i = 0; i < fxInputs.size(); ++i) fxResults[i] = evaluateFx(fxInputs[i]);
    // Verify trail occlusion is exact zero on occluded fighter materials.
    for (size_t idx : {size_t(1), size_t(3), size_t(5)}) {
        auto& pt = fxResults[idx].particle;
        if (pt.x != 0.f || pt.y != 0.f || pt.z != 0.f || pt.w != 0.f) {
            fprintf(stderr, "Expected occluded trail probe %zu to be zero\n", idx);
            return 1;
        }
    }
    printf("%zu fx probes (trails/sparks/arcs), 132 comparisons, max absolute error %.9g\n",
           fxInputs.size(), render::compareFx(fxResults.data()));
    auto mustRejectFx = [&](const char* label, auto mutate) {
        auto altered = fxResults;
        mutate(altered);
        try {
            render::compareFx(altered.data());
        } catch (const std::runtime_error&) {
            printf("Negative control (fx): rejected %s\n", label);
            return true;
        }
        fprintf(stderr, "Negative control (fx) FAILED for %s\n", label);
        return false;
    };
    if (!mustRejectFx("altered trail front emission", [](auto& r) { r[0].particle.x += 0.01f; })) return 1;
    if (!mustRejectFx("altered trail occlusion", [](auto& r) { r[1].particle.w += 0.01f; })) return 1;
    if (!mustRejectFx("altered spark head", [](auto& r) { r[6].particle.z += 0.01f; })) return 1;
    if (!mustRejectFx("altered spark taper/white center", [](auto& r) { r[7].satWhite.w += 0.01f; })) return 1;
    if (!mustRejectFx("altered arc halo", [](auto& r) { r[10].particle.y += 0.01f; })) return 1;
    if (!mustRejectFx("altered fx composite", [](auto& r) { r[11].comp.z += 0.01f; })) return 1;
    return 0;
}
