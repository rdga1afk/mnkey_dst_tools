#pragma once
// DE-395 R14 arm B: exposure of the one-pass renderer, CPU side. The frame is drawn already exposed; its luminance comes back 1-2 frames later,
// is divided by the exposure that frame was drawn with and adapted by the formula of post/hdrfp4.hlsl AdaptLuminance_fp4.
#include <monkey_dust/render/kenshi_hdr.h>
#include <algorithm>
namespace md {

struct OnepassExposure {
    float adapted = -1.f;   // adapted luminance, < 0 until the first measure
    float used = 0.f;       // exposure of the frame being drawn now
    int settle = 60;        // the first measures adapt at once: the world streams in
};

// measured: luminance of a finished picture; shown: the exposure that picture was drawn with; dt: its frame time, s.
inline void OnepassExposureStep(OnepassExposure& e, float measured, float shown, float dt, float rate, float lo, float hi, float key) {
    const float lum = measured / std::max(shown, 1e-6f);
    const float t = (e.settle > 0 || e.adapted < 0.f) ? 1e4f : dt;
    if (e.settle > 0) --e.settle;
    e.adapted = KenshiAdaptLuminance(e.adapted < 0.f ? lum : e.adapted, lum, t, rate, lo, hi);
    e.used = key / e.adapted;
}

}
