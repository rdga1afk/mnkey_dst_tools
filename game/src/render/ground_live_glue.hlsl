// Ground live masked pass glue (ground step 2; ours, no formula of the original). The original vertex program turns a world position and normal into every input of the
// original fragment entry; here both run per pixel in one fragment shader. gw_position / gw_normal come from the G-buffer decode (filled by the caller).
#define TEXTURED
#ifdef GW_ONEPASS   // DE-395 R10: the material's output goes to one colour target; its G-buffer writers keep rgb and normal (the includer takes a file once, so terrainfp4's own include is skipped)
#include "@GB@"
void gwAlbedo(inout GBuffer b, float3 rgb, float2 screenPos) { b.buf0 = float4(rgb, 1.0); }
void gwSkip(inout GBuffer b, float value) {}
static float gwGlossValue = 0.0;
void gwGloss(inout GBuffer b, float value) { gwGlossValue = value; }
#define writeAlbedo gwAlbedo
#define writeMetalness gwSkip
#define writeGloss gwGloss
#endif
#ifdef GW_GRASS   // DE-395 R15: the install's grass program in place of the ground material, shaded by the same light and fog
#define grass_fs gr_orig_fs
#define grass_vs gr_unused_vs
#include "@DIR@deferred/foliage.hlsl"
#endif
#define main_vs ground_orig_vs
#include "@VS@"
#undef main_vs
#ifdef GW_NOWET   // diagnostic only: the original makeWet (common/wet.hlsl) stays defined, the calls of terrainfp4 go to a no-op
#include "@WET@"
#define makeWet makeWetOff
void makeWetOff(inout float4 f, float a, float b, float c = -10.0, float d = 2.0) {}
#endif
#ifndef GW_FAR
#define main_fs ground_orig_fs
#include "@FS@"
#undef main_fs
#else   // the far program (terrain.hlsl simple_fs, already in @VS@) takes its inputs as parameters
sampler2D gw_distant : register(s0);
uniform float4 gw_map;
uniform float3 gw_worldOffset;
uniform float3 cameraPos;
uniform float farClip;
#endif

#ifdef GW_ENGINE   // the engine pass: world position and normal come from our terrain G-buffer (game/src/render/ground_live_gbuf.hlsl), metres -> the original's centred 0.1 m units
#include "@GBUF@"
Texture2D<float4> gbufDepthTex : register(s12);
Texture2D<uint4> gbufPackedTex : register(s13);
uniform float4x4 gw_invVP;
uniform float4 gw_camWs;      // xyz: camera position in metres (world corner origin)
uniform float4 gw_originM;    // x, y: the original's origin of x and z in our metres (14745.6), w: units per metre (10)
#elif defined(GW_BAKE)   // the live-ground cache bake: a target texel = a ring texel; its surface on the world-heightmap lattice (stride 1) the way our terrain vertices build it
Texture2D<float> gwHeightTex : register(s12);   // the world heightmap, R16_UNORM, point loads
uniform float4 gw_bake0;      // xy: world metres (corner origin) of the centre of target texel (0, 0)
uniform float4 gw_bake2;      // xy: world metres per target pixel along x, zw: along y (a strip along z is baked transposed)
uniform float4 gw_bake1;      // x: height min, y: height max (metres), z: world extent (metres), w: resolution (cells)
float GwCellH(int2 c) {
    c = clamp(c, int2(0, 0), int2((int)gw_bake1.w - 1, (int)gw_bake1.w - 1));
    return gw_bake1.x + gwHeightTex.Load(int3(c, 0)).r * (gw_bake1.y - gw_bake1.x);
}
float3 GwCellN(int2 c, float sp) {   // tools/shaders/terrain_quadtree_batched_lod.vert NormalAt: the six-neighbour ring, cross products summed, negated
    const int2 ring[6] = { int2(0, -1), int2(1, -1), int2(1, 0), int2(0, 1), int2(-1, 1), int2(-1, 0) };
    float h0 = GwCellH(c); float3 r[6];
    for (int k = 0; k < 6; ++k) r[k] = float3(float(ring[k].x) * sp, GwCellH(c + ring[k]) - h0, float(ring[k].y) * sp);
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int k = 0; k < 6; ++k) sum += cross(r[k], r[(k + 1) % 6]);
    return -normalize(sum);
}
#endif
uniform float4 gw_position;   // xyz: world position in the original's units
uniform float4 gw_normal;     // xyz: unit world normal
uniform float4x4 gw_wvp;      // the vertex program's matrices: the position is already in world units, so the world matrix is the identity
uniform float4x4 gw_world;
uniform float4 gw_distortion0, gw_distortion1, gw_biomeData, gw_overlayData;   // from the biome record / the map rectangles (re/re_/skyx/ground_packer.md)
uniform float3 gw_cameraPos, gw_cameraDir;

#ifdef GW_ONEPASS_LIGHT   // R11: the install's main light (deferred/deferred.hlsl main_fs, no shadow variant) called in the same program; its buffer reads return the values above, its text is untouched
#include "@DIR@common/constants.hlsl"
#include "@DIR@common/lightingFunctions.hlsl"
#include "@DIR@common/shadowFunctions.hlsl"
#include "@DIR@common/rtwshadows.hlsl"
sampler2D gwAmbientMap : register(s12);
samplerCUBE gwIrradiance : register(s13);
samplerCUBE gwSpecularity : register(s14);
static float4 gwT0, gwT1, gwT2;
static float3 gwAlb;
#ifdef OWN_FOGVOL   // DE-395 F1: the fog atlas of game/src/render/onepass_fogvol.hlsl
Texture2D md_fogVol : register(s15);
uniform float md_fogVolDn; uniform float md_exposure;
#endif
float4 gwTex_gBuf0(float2 uv) { return gwT0; }
float4 gwTex_gBuf1(float2 uv) { return gwT1; }
float4 gwTex_gBuf2(float2 uv) { return gwT2; }
float4 gwTex_ambientMap(float2 uv) { return tex2D(gwAmbientMap, uv); }
#define decodePixel(buf, uv, vpt, pix) gwAlb
#define tex2D(smp, uv) gwTex_##smp(uv)
#define main_fs gwLightFs
#define main_vs gwLightVs
#include "@DIR@deferred/deferred.hlsl"
#undef main_fs
#undef main_vs
#undef tex2D
#undef decodePixel
#endif

#ifdef GW_ONEPASS   // vertex inputs = tools/shaders/terrain_quadtree_batched_lod.vert; light, fog and tonemap = tools/shaders/onepass_common.glsl
uniform float4 gw_camWsOne;   // camera position in metres
uniform float4 gw_white;      // x > 0: the light test's albedo
uniform float4 gw_originM, gw_sun, gw_sunCol, gw_ambCol;   // gw_originM as in the engine branch; gw_sun.xyz: to the sun
// posU: the surface in the original's units, posM: in metres
float4 gwShade(float4 fragCoord, float3 posU, float3 posM, GBuffer buffer)
{
#ifdef GW_ONEPASS_LIGHT   // gw_sunCol = sunColour (w: strength), gw_ambCol = envColour.w, ambientParams.w, world extent
    if (gw_white.x > 0.0) { buffer.buf0.rgb = gw_white.xxx; gwGlossValue = 0.0; writeNormal(buffer, float3(0.0, 1.0, 0.0)); }   // test: one albedo (gw_white.x), up normal
    gwAlb = buffer.buf0.rgb; gwT0 = float4(0.0, 0.0, 0.0, gwGlossValue); gwT1 = float4(buffer.buf1.rgb, 0.0); gwT2 = buffer.buf2;
#if defined(GW_SKIN) || defined(GW_HAIR)   // character.hlsl keeps a second value beside the normal
    gwT1 = buffer.buf1;
#endif
#if defined(GW_GRASS) || defined(GW_SKIN) || defined(GW_HAIR)   // these programs' depth is from metres; the light wants the distance in the original's units
    gwT2.r = length(posU - float3((gw_camWsOne.x - gw_originM.x) * gw_originM.w, gw_camWsOne.y * gw_originM.w, (gw_camWsOne.z - gw_originM.y) * gw_originM.w)) / farClip;
#endif
    float3 camU = float3((gw_camWsOne.x - gw_originM.x) * gw_originM.w, gw_camWsOne.y * gw_originM.w, (gw_camWsOne.z - gw_originM.y) * gw_originM.w);
    float4x4 gwIdent = float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    float gwDepthOut;
    float3 c = gwLightFs(fragCoord, fragCoord.xy * viewport.zw, posU - camU, gwAmbientMap, gwAmbientMap, gwAmbientMap, gwAmbientMap,
        gw_sun.xyz, gw_sunCol, float4(farClip, 0.0, 0.0, 0.0), float4(1.0, 1.0, 1.0, gw_ambCol.x),
        float4(1.0 / gw_ambCol.z, 1.0 / gw_ambCol.z, 0.5, 0.5), float3(camU.x, 0.0, camU.z), viewport, float4(0.0, 0.0, 0.0, 0.0), gwIdent,
        gwIrradiance, gwSpecularity, float4(1.0, 1.0, 1.0, gw_ambCol.y), gwIdent, gwDepthOut).rgb;
#else
    float3 n = buffer.buf1.rgb * 2.0 - 1.0;
    float3 c = buffer.buf0.rgb * (gw_ambCol.rgb + gw_sunCol.rgb * max(dot(n, gw_sun.xyz), 0.0));
#endif
#if defined(GW_ONEPASS_LIGHT) && defined(OWN_FOGVOL)   // 32 slices of 64 x 36 side by side, exponential in the view distance
    float fd = min(length(posU - camU) / farClip, 0.99999) * farClip;
    float ft = saturate(log(fd / md_fogVolDn) / log(farClip / md_fogVolDn)) * 31.0;
    float f0 = floor(ft), f1 = min(f0 + 1.0, 31.0);
    float2 suv = fragCoord.xy * viewport.zw;
    float fu = clamp(suv.x, 0.5 / 64.0, 1.0 - 0.5 / 64.0);
    float4 fa = lerp(md_fogVol.SampleLevel(Linear, float2((f0 + fu) / 32.0, suv.y), 0.0), md_fogVol.SampleLevel(Linear, float2((f1 + fu) / 32.0, suv.y), 0.0), ft - f0);
    return float4((c * (1.0 - fa.a) + fa.rgb) * md_exposure, 1.0);
#else
    float3 p = posM;
    float f = 1.0 - exp(-length(p - gw_camWsOne.xyz) * 0.00035 * exp(-max(posM.y - 100.0, 0.0) * 0.004));
    return float4(1.0 - exp(-lerp(c, float3(0.62, 0.58, 0.50), f) * 1.8), 1.0);
#endif
}
#if defined(GW_SKIN) || defined(GW_HAIR)   // NPC body / hair on the install's character.hlsl (the chain's wrappers: npc_skin_glue.h), shaded here
#ifndef VPOS
#define VPOS SV_Position
#endif
float4 md_border_tex2D(sampler2D s, float2 uv) { float4 c = tex2D(s, uv); return (any(uv < 0.0) || any(uv > 1.0)) ? float4(0.0, 0.0, 0.0, 0.0) : c; }
#define tex2D md_border_tex2D   // tex_address_mode border of the material
#define main_fs ch_orig_fs
#define hair_fs ch_hair_fs
#include "@SKIN@"
#undef main_fs
#undef hair_fs
#undef tex2D
uniform float3 md_cameraPos;   // the camera in the space of the NPC positions
uniform float4 md_shift;       // xyz: NPC position space -> world metres
void gwNpc(float4 fragCoord, float4 worldPos, GBuffer buffer, out float4 gwColour)
{
    float3 posM = worldPos.xyz + md_shift.xyz;
    float3 posU = float3((posM.x - gw_originM.x) * gw_originM.w, posM.y * gw_originM.w, (posM.z - gw_originM.y) * gw_originM.w);
    gwColour = gwShade(fragCoord, posU, posM, buffer);
}
#ifdef GW_SKIN
sampler2D md_s0 : register(s0); sampler2D md_s1 : register(s1); sampler2D md_s2 : register(s2); sampler2D md_s3 : register(s3); sampler2D md_s4 : register(s4);
sampler2D md_s5 : register(s5); sampler2D md_s6 : register(s6); sampler2D md_s7 : register(s7);
uniform float3 md_skintone; uniform float4 md_color; uniform float md_muscleBlend; uniform float md_waterHeightRel; uniform float4 md_bloodColour;
uniform float3 md_hairColor; uniform float4 md_hairMult; uniform float4 md_hairAlpha; uniform float4 md_beardAlpha;
void main(float4 fragCoord : SV_Position, [[vk::location(0)]] float2 texCoord : TEXCOORD0, [[vk::location(1)]] float3 normal : TEXCOORD1, [[vk::location(2)]] float3 binormal : TEXCOORD2,
          [[vk::location(3)]] float3 tangent : TEXCOORD3, [[vk::location(4)]] float3 camDir : TEXCOORD4, [[vk::location(5)]] float4 worldPos : TEXCOORD5, [[vk::location(6)]] float3 wet : TEXCOORD6,
          [[vk::location(7)]] float4 blood : TEXCOORD7, out float4 gwColour : SV_Target0)
{
    GBuffer buffer;
    // hair, beard, vest and blood units (s8..s12) hold the material's defaults here: s2 (nothing) and s4 (flat) stand for them, 16 samplers with the light's
    ch_orig_fs(fragCoord, texCoord, normal, binormal, tangent, camDir, worldPos, wet, blood, md_s0, md_s1, md_s2, md_s3, md_s4, md_s5, md_s6, md_s7, md_s2, md_s2, md_s2, md_s4, md_s2,
               md_skintone, md_color, md_muscleBlend, md_cameraPos, farClip, md_waterHeightRel, md_bloodColour, md_hairColor, md_hairMult, md_hairAlpha, md_beardAlpha, buffer);
    gwNpc(fragCoord, worldPos, buffer, gwColour);
}
#else
sampler2D md_s0 : register(s0); sampler2D md_s1 : register(s1); sampler2D md_s2 : register(s2);
uniform float3 md_hcolor; uniform float4 md_hdiffuse; uniform float4 md_halpha; uniform float3 md_hthreshold; uniform float md_hspec;
void main(float4 fragCoord : SV_Position, [[vk::location(0)]] float2 texCoord : TEXCOORD0, [[vk::location(1)]] float3 normal : TEXCOORD1, [[vk::location(2)]] float3 binormal : TEXCOORD2,
          [[vk::location(3)]] float3 tangent : TEXCOORD3, [[vk::location(4)]] float3 camDir : TEXCOORD4, [[vk::location(5)]] float4 worldPos : TEXCOORD5, out float4 gwColour : SV_Target0)
{
    GBuffer buffer;
    ch_hair_fs(fragCoord, texCoord, normal, binormal, tangent, camDir, worldPos, md_s0, md_s1, md_s2, md_hcolor, md_hdiffuse, md_halpha, md_hthreshold, md_cameraPos, farClip, md_hspec, buffer);
    gwNpc(fragCoord, worldPos, buffer, gwColour);
}
#endif
#elif defined(GW_HUB)   // buildings and feature objects of the one pass: their own textures and cut-outs (onepass_hub.frag / _cut.frag), the ground's light, fog volume and exposure
Texture2DArray md_rock : register(t0); SamplerState md_rockS : register(s0);
Texture2DArray md_veg : register(t1); SamplerState md_vegS : register(s1);
sampler2D md_custom : register(s2);
#ifdef GW_HUBCUT
sampler2D md_nrm : register(s3);
#endif
uniform float md_alphaTest;
void main(float4 fragCoord : SV_Position, [[vk::location(0)]] float3 vNormal : TEXCOORD0, [[vk::location(1)]] float2 uv : TEXCOORD1, [[vk::location(2)]] float vLayer : TEXCOORD2,
          [[vk::location(3)]] float3 vWorld : TEXCOORD3, out float4 gwColour : SV_Target0)
{
#ifdef GW_HUBCUT
    if (tex2D(md_nrm, uv).a < clamp(vLayer - 2.0, 0.0, 1.0)) discard;   // prop_cut.frag: the layer carries 2 + threshold
#endif
    float4 t;
    if (vLayer > 1.5) {
        t = tex2D(md_custom, uv);
#ifndef GW_HUBCUT
        if (md_alphaTest > 0.5 && vLayer > 2.5 && t.a < 0.5) discard;
#endif
    } else if (vLayer > 0.5) t = md_veg.Sample(md_vegS, float3(uv, 0.0));
    else t = md_rock.Sample(md_rockS, float3(uv, 0.0));
    float3 c = t.rgb;
    float3 posU = float3((vWorld.x - gw_originM.x) * gw_originM.w, vWorld.y * gw_originM.w, (vWorld.z - gw_originM.y) * gw_originM.w);
    float3 camU = float3((gw_camWsOne.x - gw_originM.x) * gw_originM.w, gw_camWsOne.y * gw_originM.w, (gw_camWsOne.z - gw_originM.y) * gw_originM.w);
    GBuffer buffer;
    INITIALISE_OUTPUT(buffer);
    writeAlbedo(buffer, c, fragCoord.xy);
    writeGloss(buffer, t.a);   // objects.hlsl: gloss = diffuse alpha
    writeNormal(buffer, normalize(vNormal));
    writeDepth(buffer, length(posU - camU) / farClip);
    gwColour = gwShade(fragCoord, posU, vWorld, buffer);
}
#elif defined(GW_GRASS)
uniform float md_threshold; uniform float3 md_cameraPos; uniform float md_waterHeightRel; uniform float md_wetness;
sampler2D md_s0 : register(s0); sampler2D md_s1 : register(s1); sampler2D md_s2 : register(s2);
void main(float4 fragCoord : SV_Position, [[vk::location(0)]] float4 color : COLOR, [[vk::location(1)]] float2 texCoord : TEXCOORD0, [[vk::location(2)]] float4 worldPos : TEXCOORD1, out float4 gwColour : SV_Target0)
{
#ifdef OWN_GRASS_FLAT   // cost split: the alpha test and a constant
    clip(tex2D(md_s1, texCoord).a - md_threshold);
    gwColour = float4(0.3, 0.25, 0.2, 1.0);
    return;
#endif
    GBuffer buffer;
    gr_orig_fs(fragCoord, color, texCoord, worldPos, md_threshold, farClip, md_cameraPos, viewport, md_s0, md_s1, md_s2, md_waterHeightRel, md_wetness, buffer);
#ifdef OWN_GRASS_TEX   // cost split: the install program, no light, no fog
    gwColour = buffer.buf0;
    return;
#endif
#ifdef OWN_GRASS_FOG   // cost split: the install program and the fog volume, no light
    float3 fogPos = float3((worldPos.x - gw_originM.x) * gw_originM.w, worldPos.y * gw_originM.w, (worldPos.z - gw_originM.y) * gw_originM.w);
    float3 camF = float3((gw_camWsOne.x - gw_originM.x) * gw_originM.w, gw_camWsOne.y * gw_originM.w, (gw_camWsOne.z - gw_originM.y) * gw_originM.w);
    float fd = min(length(fogPos - camF) / farClip, 0.99999) * farClip;
    float ft = saturate(log(fd / md_fogVolDn) / log(farClip / md_fogVolDn)) * 31.0;
    float f0 = floor(ft), f1 = min(f0 + 1.0, 31.0);
    float2 suv = fragCoord.xy * viewport.zw;
    float fu = clamp(suv.x, 0.5 / 64.0, 1.0 - 0.5 / 64.0);
    float4 fa = lerp(md_fogVol.SampleLevel(Linear, float2((f0 + fu) / 32.0, suv.y), 0.0), md_fogVol.SampleLevel(Linear, float2((f1 + fu) / 32.0, suv.y), 0.0), ft - f0);
    gwColour = float4((buffer.buf0.rgb * (1.0 - fa.a) + fa.rgb) * md_exposure, 1.0);
    return;
#endif
    float3 posU = float3((worldPos.x - gw_originM.x) * gw_originM.w, worldPos.y * gw_originM.w, (worldPos.z - gw_originM.y) * gw_originM.w);
    gwColour = gwShade(fragCoord, posU, worldPos.xyz, buffer);
}
#else
void main(float4 fragCoord : SV_Position, float3 vN : TEXCOORD0, float2 vXZ : TEXCOORD1, float vY : TEXCOORD2, out float4 gwColour : SV_Target0)
{
    GBuffer buffer;
    float4 gw_position4 = float4((vXZ.x - gw_originM.x) * gw_originM.w, vY * gw_originM.w, (vXZ.y - gw_originM.y) * gw_originM.w, 1.0), gw_normal4 = float4(normalize(vN), 0.0);
#ifdef GW_BAKED_TILE   // DE-395 D0, cost bound only (not a picture): the material replaced by the two fetches a baked ground tile would need
    float2 tileUv = vXZ / 64.0;
    float4 tileAlbedo = diffuseMaps.Sample(Linear, float3(tileUv, 0.0));
    buffer.buf0 = float4(tileAlbedo.rgb, 1.0); gwGlossValue = tileAlbedo.a; buffer.buf0.a = tileAlbedo.a;
    buffer.buf1 = float4(normalize(gw_normal4.xyz + (normalMaps.Sample(Linear, float3(tileUv, 0.0)).xzy - 0.5) * 0.001) * 0.5 + 0.5, 0.0);
    buffer.buf2 = float4(length(gw_position4.xyz - cameraPos) / farClip, 0.0, 0.0, 0.0);
#else
    float4 oPos; float3 oNormal; float3 oWorld; float3 oTex0; float4 oTex1; float2 uvblend; float4 oTexV;
    ground_orig_vs(float4(gw_position4.xyz, 1.0), gw_normal4.xyz.yzx, gw_normal4.xyz.yzx, oPos, oNormal, oWorld, oTex0, oTex1, uvblend, oTexV,
        gw_wvp, gw_world, 0.0, gw_distortion0, gw_distortion1, gw_biomeData, gw_overlayData, gw_cameraPos, gw_cameraDir);
    ground_orig_fs(fragCoord, oNormal, oWorld, oTex0, oTex1, uvblend, oTexV, buffer);
#endif
    gwColour = gwShade(fragCoord, gw_position4.xyz, float3(vXZ.x, vY, vXZ.y), buffer);
}
#endif
#else
void main(float4 fragCoord : SV_Position, out GBuffer buffer)
{
#ifdef GW_ENGINE
    int2 gpx = int2(fragCoord.xy);
    float gd = gbufDepthTex.Load(int3(gpx, 0)).r;
    int2 gsz; { uint gw_, gh_, gl_; gbufDepthTex.GetDimensions(0, gw_, gh_, gl_); gsz = int2(gw_, gh_); }
    float2 gndc = float2((float(gpx.x) + 0.5) / float(gsz.x) * 2.0 - 1.0, 1.0 - (float(gpx.y) + 0.5) / float(gsz.y) * 2.0);
    float4 grd = mul(gw_invVP, float4(gndc, gd, 1.0));
    float3 gapprox = grd.xyz / grd.w, gpm, gnm; bool gskirt;
    GbufDecode(gbufPackedTex.Load(int3(gpx, 0)), gapprox, length(gw_camWs.xyz - gapprox), gpm, gnm, gskirt);
    float4 gw_position4 = float4((gpm.x - gw_originM.x) * gw_originM.w, gpm.y * gw_originM.w, (gpm.z - gw_originM.y) * gw_originM.w, 1.0), gw_normal4 = float4(gnm, 0.0);
#elif defined(GW_TEST_GRID)   // numeric oracle (ground_fs_rt, MD_GROUND_LIVE=1): x = slope 0..1, y = case row; position in the original's units, centred
    float gs = (fragCoord.x - 0.5) / 127.0, grow = fragCoord.y - 0.5;
    float gny = 1.0 - gs, gh = sqrt(max(0.0, 1.0 - gny * gny));
    float3 gwn = float3(0.8 * gh, gny, 0.6 * gh);
    float3 gwp = float3(-3000.0 + 31.7 * fragCoord.x + 410.0 * grow, 1000.0 + 4.0 * fragCoord.x, 5000.0 + 17.3 * fragCoord.x + 233.0 * grow);
    float4 gw_position4 = float4(gwp, 1.0), gw_normal4 = float4(gwn, 0.0);
#elif defined(GW_BAKE)
    float2 bxz = gw_bake0.xy + (fragCoord.x - 0.5) * gw_bake2.xy + (fragCoord.y - 0.5) * gw_bake2.zw;
    float bsp = gw_bake1.z / (gw_bake1.w - 1.0);   // lattice spacing (cell i at i * spacing)
    float2 bg = bxz / bsp; int2 bc = int2(floor(bg)); float2 bf = bg - float2(bc);
    float bh; float3 bn;   // the lattice triangles share the (1, 0)-(0, 1) diagonal (the normal ring's (1, -1) / (-1, 1) neighbours)
    if (bf.x + bf.y <= 1.0) {
        float h00 = GwCellH(bc), h10 = GwCellH(bc + int2(1, 0)), h01 = GwCellH(bc + int2(0, 1));
        bh = h00 + bf.x * (h10 - h00) + bf.y * (h01 - h00);
        float3 n00 = GwCellN(bc, bsp), n10 = GwCellN(bc + int2(1, 0), bsp), n01 = GwCellN(bc + int2(0, 1), bsp);
        bn = normalize(n00 + bf.x * (n10 - n00) + bf.y * (n01 - n00));
    } else {
        float h11 = GwCellH(bc + int2(1, 1)), h10 = GwCellH(bc + int2(1, 0)), h01 = GwCellH(bc + int2(0, 1));
        bh = h11 + (1.0 - bf.x) * (h01 - h11) + (1.0 - bf.y) * (h10 - h11);
        float3 n11 = GwCellN(bc + int2(1, 1), bsp), n10 = GwCellN(bc + int2(1, 0), bsp), n01 = GwCellN(bc + int2(0, 1), bsp);
        bn = normalize(n11 + (1.0 - bf.x) * (n01 - n11) + (1.0 - bf.y) * (n10 - n11));
    }
    float4 gw_position4 = float4((bxz.x - 14745.6) * 10.0, bh * 10.0, (bxz.y - 14745.6) * 10.0, 1.0), gw_normal4 = float4(bn, 0.0);
#else
    float4 gw_position4 = gw_position, gw_normal4 = gw_normal;
#endif
    float4 oPos; float3 oNormal; float3 oWorld; float3 oTex0; float4 oTex1; float2 uvblend; float4 oTexV;
    ground_orig_vs(float4(gw_position4.xyz, 1.0), gw_normal4.xyz.yzx, gw_normal4.xyz.yzx, oPos, oNormal, oWorld, oTex0, oTex1, uvblend, oTexV,
        gw_wvp, gw_world, 0.0, gw_distortion0, gw_distortion1, gw_biomeData, gw_overlayData, gw_cameraPos, gw_cameraDir);
#ifdef GW_FAR   // a group whose layer arrays are not resident yet: the original's far program (DistantTerrain = Terrain_Far_FP = simple_fs of the same terrain.hlsl, one distant.png fetch)
    simple_fs(fragCoord, oNormal, oWorld, gw_distant, gw_map, gw_worldOffset, cameraPos, farClip, buffer);
#else
    ground_orig_fs(fragCoord, oNormal, oWorld, oTex0, oTex1, uvblend, oTexV, buffer);
#endif
}
#endif
