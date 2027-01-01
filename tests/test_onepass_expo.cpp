// DE-395 R14: the CPU exposure of the one-pass renderer against the install's adaptation program.
#include "../game/src/render/onepass_expo.h"
#include <gtest/gtest.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
constexpr float kRate = 0.5f, kLo = 0.1f, kHi = 10.f, kKey = 0.55f, kDt = 1.f / 60.f;
}

// The formula below was written from this program. Only a hash of it is kept here: if the install's text changes, the CPU copy must be read again.
TEST(OnepassExposure, InstallAdaptProgramIsTheOneTheFormulaWasReadFrom) {
    const char* dir = std::getenv("KENSHI_DIR");
    if (!dir) GTEST_SKIP() << "KENSHI_DIR not set";
    FILE* f = std::fopen((std::string(dir) + "/data/materials/post/hdrfp4.hlsl").c_str(), "rb");
    ASSERT_NE(f, nullptr);
    std::string s; char buf[4096]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    std::fclose(f);
    const size_t a = s.find("float4 AdaptLuminance_fp4(");
    ASSERT_NE(a, std::string::npos);
    const size_t b = s.find("\n}", a);
    ASSERT_NE(b, std::string::npos);
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = a; i < b + 2; ++i) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        h = (h ^ (unsigned char)c) * 0x100000001b3ull;
    }
    EXPECT_EQ(h, 0xe6f9919d5c5ab6c5ull);
}

TEST(OnepassExposure, OneStepIsTheProgramsFormulaWithTheClamp) {
    md::OnepassExposure e; e.settle = 0; e.adapted = 1.f;
    md::OnepassExposureStep(e, 2.f, 1.f, kDt, kRate, kLo, kHi, kKey);
    EXPECT_FLOAT_EQ(e.adapted, 1.f + (2.f - 1.f) * (1.f - std::exp(-kDt * kRate)));
    EXPECT_FLOAT_EQ(e.used, kKey / e.adapted);
    e.adapted = 0.9f;
    md::OnepassExposureStep(e, 100.f, 1.f, 1e4f, kRate, 0.8f, 0.96f, kKey);
    EXPECT_FLOAT_EQ(e.adapted, 0.96f);
}

// A step of light, read back two frames late: every measure is divided by the exposure of its own frame, so the result follows the light without swinging.
TEST(OnepassExposure, StepOfLightWithTwoFramesDelayConvergesWithoutSwing) {
    md::OnepassExposure e; e.settle = 0; e.adapted = 1.f; e.used = kKey;
    float shown[2] = { kKey, kKey }, measured[2] = { 1.f * kKey, 1.f * kKey };
    float prev = e.adapted;
    for (int frame = 0; frame < 2000; ++frame) {
        const float light = 2.f;
        const int k = frame % 2;
        md::OnepassExposureStep(e, measured[k], shown[k], kDt, kRate, kLo, kHi, kKey);
        EXPECT_GE(e.adapted, prev - 1e-6f) << "frame " << frame;
        EXPECT_LE(e.adapted, 2.f + 1e-5f);
        prev = e.adapted;
        shown[k] = e.used; measured[k] = light * e.used;
    }
    EXPECT_NEAR(e.adapted, 2.f, 0.01f);
}

TEST(OnepassExposure, FirstMeasureSettlesAtOnce) {
    md::OnepassExposure e;
    md::OnepassExposureStep(e, 0.55f * 3.f, 0.55f, kDt, kRate, kLo, kHi, kKey);
    EXPECT_NEAR(e.adapted, 3.f, 1e-4f);
}
