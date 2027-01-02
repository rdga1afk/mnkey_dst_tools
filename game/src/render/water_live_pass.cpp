#include "water_live_pass.h"
#include <filesystem>

namespace md {
namespace {

// The original waterVP outputs `oPosition : POSITION`, which glslang does not take as the position output: the original is included under another name and a thin entry
// point with SV_Position calls it. The loose uniforms keep the original's names, so the engine fills the block by those names. Vertex input: float4 position, float4 normal.
const char* kVertGlue = R"(#define waterVP waterVP_orig
#include "@VS@"
#undef waterVP
uniform float4 scale, mapBounds, pCameraPos, pFogParams;
uniform float3 worldOffset, sunDirection;
uniform float4x4 pWorldMatrix, pInverseWorldMatrix, pWorldViewProj;
uniform float md_half;   // half-size of the plane in object units
struct VOut { float4 pos : SV_Position; float4 tex : TEXCOORD0; float4 ref : TEXCOORD1; float3 sun : TEXCOORD2; float3 cam : TEXCOORD3; float4 map : TEXCOORD4; float2 spd : TEXCOORD5; };
VOut main(float4 vertex : TEXCOORD6, float4 normal : TEXCOORD7)
{
    VOut o;
    vertex.xz *= md_half;
    waterVP_orig(vertex, normal, o.pos, o.tex, o.ref, o.sun, o.cam, o.map, o.spd, scale, mapBounds, pCameraPos, pFogParams, worldOffset, sunDirection, pWorldMatrix, pInverseWorldMatrix, pWorldViewProj);
    return o;
}
)";
// NO_REFLECTION: we have no reflection target; the original's own branch then takes the reflection factor as 1.
// near variant (11 samplers) + BLEND (blendmap s11, blendChannel); the fragment entry is the original itself.
const char* kFragGlue = "#define NO_REFLECTION\n#define BLEND\n#define waterFP main\n#include \"@FS@\"\n";

// the same entry behind our main, which multiplies the colour by the frame's exposure
const char* kFragExposedGlue = R"(#define NO_REFLECTION
#define BLEND
#define waterFP waterFP_orig
#include "@FS@"
#undef waterFP
uniform float4 sunColour, ambientParams, envColour, FOG_FAR;
uniform float3 GROUND_Colour, sunDirection;
uniform float2 distortion;
uniform float farClip, invStrength, invOpacity, gloss, glow, gameTime, rainAmount, blendChannel, md_exposure;
uniform sampler2D colourmap : register(s0); uniform sampler2D flowmap : register(s1); uniform sampler2D turbulencemap : register(s2); uniform sampler2D depthmap : register(s3);
uniform sampler2D normalmap : register(s4); uniform sampler2D rainmap : register(s5); uniform sampler2D reflection : register(s6); uniform sampler2D scummap : register(s7);
uniform sampler2D scumnormal : register(s8); uniform samplerCUBE irradianceCube : register(s9); uniform samplerCUBE specularityCube : register(s10); uniform sampler2D blendmap : register(s11);
void main(float4 fragCoord : SV_Position, float4 tex : TEXCOORD0, float4 refTex : TEXCOORD1, float3 sun : TEXCOORD2, float3 cam : TEXCOORD3, float4 map : TEXCOORD4, float2 speedMult : TEXCOORD5, out float4 colour : SV_Target0)
{
    waterFP_orig(fragCoord, tex, refTex, sun, cam, map, speedMult, sunColour, GROUND_Colour, ambientParams, sunDirection, envColour, FOG_FAR, farClip, invStrength, invOpacity, distortion, gloss, glow, gameTime, rainAmount,
        colourmap, flowmap, turbulencemap, depthmap, normalmap, rainmap, reflection, scummap, scumnormal, irradianceCube, specularityCube, blendmap, blendChannel, colour);
    colour.rgb *= md_exposure;
}
)";

void Replace(std::string& s, const char* key, const std::string& v) { s.replace(s.find(key), std::string(key).size(), v); }

}   // namespace

// Our own glue (no Kenshi text): scene depth -> distance from the camera / farClip, the quantity the original's deferred pass writes into its depth target.
// uv.y = 0 is the bottom of the screen (clip -1), texture row 0 its top: the depth is read at 1 - uv.y.
const char* const kWaterDepthVert = "struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VO main(uint id : SV_VertexID) { VO o; float2 p = float2((id << 1) & 2, id & 2); o.uv = p; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); return o; }\n";
const char* const kWaterDepthFrag = "uniform float4x4 invVP;\nuniform float4 camFar;\nuniform sampler2D depthTex : register(s0);\n"
    "struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "float4 main(VO i) : SV_Target { float z = tex2D(depthTex, float2(i.uv.x, 1.0 - i.uv.y)).r; float4 w = mul(invVP, float4(i.uv.x * 2.0 - 1.0, i.uv.y * 2.0 - 1.0, z, 1.0));\n"
    "  return float4(length(w.xyz / w.w - camFar.xyz) / camFar.w, 0.0, 0.0, 1.0); }\n";

bool CompileWaterLive(const std::string& kd, WaterLiveShaders& out, std::string& log, bool exposed) {
    const std::string dir = kd + "/data/materials/", orig = dir + "forward/water.hlsl";
    std::string vg = kVertGlue, fg = exposed ? kFragExposedGlue : kFragGlue;
    Replace(vg, "@VS@", orig); Replace(fg, "@FS@", orig);
    std::vector<std::string> deps = { orig };
    for (const char* d : { "common", "deferred", "forward", "post" })
        for (const auto& e : std::filesystem::directory_iterator(dir + d))
            if (e.path().extension() == ".hlsl" && e.path().string() != orig) deps.push_back(e.path().string());
    if (!hlsl::Compile(vg, deps, 'v', out.vs)) { log = "vertex: " + out.vs.log; return false; }
    if (!hlsl::Compile(fg, deps, 'f', out.fs)) { log = "fragment: " + out.fs.log; return false; }
    if (!hlsl::GlobalBlockMembers(out.vs.spv, out.vmem, out.vsz)) { log = "vertex: no $Global block"; return false; }
    if (!hlsl::GlobalBlockMembers(out.fs.spv, out.fmem, out.fsz)) { log = "fragment: no $Global block"; return false; }
    return true;
}

}   // namespace md
