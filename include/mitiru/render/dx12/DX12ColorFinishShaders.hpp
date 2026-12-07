#pragma once

/// @file DX12ColorFinishShaders.hpp
/// @brief 色の仕上げ (LUT・ビネット・フィルムグレイン・palette) の全画面 PS。式は ColorFinishMath.hpp と PaletteFinishMath.hpp と同じ並びで、
///        Dawn の shaders/dawn/colorfinish.slang とも揃える。VS は outline post のフルスクリーン三角形を共用する

namespace mitiru::render
{

inline constexpr const char* DX12_COLOR_FINISH_PS = R"hlsl(
Texture2D<float4> g_scene : register(t0);
Texture2D<float4> g_lut   : register(t1);

cbuffer CbColorFinish : register(b0)
{
    float LutSize;
    float LutStrength;
    float VignetteStrength;
    float VignetteRadius;
    float GrainStrength;
    uint  GrainCell;
    uint  Seed;
    float _pad0;
    float2 OutSize;
    float2 _pad1;
};

cbuffer CbPalette : register(b1)
{
    uint  PalCount;
    uint  PalMode;
    uint  PalPattern;
    uint  PalCell;
    float PalStrength;
    float PalCutoff;
    float2 _palPad;
    float4 PalColors[48];
    uint4 PalNoise[128];
};

static const float PAL_BAYER[16] = {
    0.0, 8.0, 2.0, 10.0,
    12.0, 4.0, 14.0, 6.0,
    3.0, 11.0, 1.0, 9.0,
    15.0, 7.0, 13.0, 5.0
};

struct PSInput
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

uint grainHash(uint x, uint y, uint seed)
{
    uint h = (x * 0x8da6b343u) ^ (y * 0xd8163841u) ^ (seed * 0xcb1ab31fu);
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

float3 lutTexel(int n, int r, int g, int b)
{
    return g_lut.Load(int3(b * n + r, g, 0)).rgb;
}

float3 sampleLut(float3 c)
{
    int n = (int)LutSize;
    float3 s = saturate(c) * (LutSize - 1.0);
    float3 fl = floor(s);
    int3 lo = (int3)fl;
    int3 hi = min(lo + 1, n - 1);
    float3 f = s - fl;
    float3 sum = 0.0;
    [unroll]
    for (int corner = 0; corner < 8; ++corner)
    {
        bool hr = (corner & 1) != 0;
        bool hg = (corner & 2) != 0;
        bool hb = (corner & 4) != 0;
        float w = (hr ? f.x : 1.0 - f.x) * (hg ? f.y : 1.0 - f.y) * (hb ? f.z : 1.0 - f.z);
        sum += lutTexel(n, hr ? hi.x : lo.x, hg ? hi.y : lo.y, hb ? hi.z : lo.z) * w;
    }
    return sum;
}

// PaletteFinishMath.hpp の paletteDitherRank と同じ。cell の格子の座標で引く
float palRank(uint2 a)
{
    float rank = 0.5;
    if (PalPattern == 1u)
    {
        rank = (PAL_BAYER[(a.y & 3u) * 4u + (a.x & 3u)] + 0.5) / 16.0;
    }
    else if (PalPattern == 2u)
    {
        uint i = (a.y & 31u) * 32u + (a.x & 31u);
        uint4 q = PalNoise[i >> 3];
        uint lane = (i >> 1) & 3u;
        uint word = (lane == 0u) ? q.x : ((lane == 1u) ? q.y : ((lane == 2u) ? q.z : q.w));
        uint index = ((i & 1u) != 0u) ? (word >> 16) : (word & 0xffffu);
        rank = (float(index) + 0.5) / 1024.0;
    }
    return rank;
}

float palDistance(float3 a, float3 b)
{
    float3 d = a - b;
    return d.x * d.x * 0.30 + d.y * d.y * 0.55 + d.z * d.z * 0.15;
}

float palAmount()
{
    return (PalPattern == 0u) ? 0.0 : PalStrength;
}

float3 palNearest(float3 c, float rank)
{
    uint best = 0u;
    float bestDistance = 3.402823e38;
    for (uint i = 0u; i < PalCount; ++i)
    {
        float d = palDistance(c, PalColors[i].rgb);
        if (d < bestDistance) { bestDistance = d; best = i; }
    }
    float amount = palAmount();
    float3 b = PalColors[best].rgb;
    if (amount <= 0.0 || PalCount < 2u || rank >= 0.5) { return b; }
    uint second = best;
    float secondDistance = 3.402823e38;
    for (uint k = 0u; k < PalCount; ++k)
    {
        float d = palDistance(c, PalColors[k].rgb);
        if (k != best && d < secondDistance) { secondDistance = d; second = k; }
    }
    float3 s = PalColors[second].rgb;
    float3 w = float3(0.30, 0.55, 0.15) * (s - b);
    float projection = w.x * (c.x - b.x) + w.y * (c.y - b.y) + w.z * (c.z - b.z);
    float segment = w.x * (s.x - b.x) + w.y * (s.y - b.y) + w.z * (s.z - b.z);
    float threshold = 0.5 + (rank - 0.5) * amount;
    return (projection >= threshold * segment) ? s : b;
}

float3 palTone(float3 c, float rank)
{
    float luma = c.x * 0.30 + c.y * 0.55 + c.z * 0.15;
    if (luma <= PalCutoff || PalCount < 2u) { return PalColors[0].rgb; }
    float value = (luma - PalCutoff) / (1.0 - PalCutoff);
    uint low = 0u;
    while (low < PalCount - 2u && value > PalColors[low + 1u].w) { ++low; }
    float share = (value - PalColors[low].w) / (PalColors[low + 1u].w - PalColors[low].w);
    float threshold = 0.5 + (rank - 0.5) * palAmount();
    return PalColors[(share >= threshold) ? low + 1u : low].rgb;
}

float4 PSMain(PSInput input) : SV_TARGET
{
    uint2 px = uint2(input.Position.xy);
    bool palette = PalMode != 0u && PalCount >= 1u;
    uint cell = max(PalCell, 1u);
    uint2 sp = px;
    if (palette && cell > 1u)
    {
        uint2 maxPx = uint2(OutSize) - 1u;
        sp = min((px / cell) * cell + cell / 2u, maxPx);
    }
    float4 src = g_scene.Load(int3(sp, 0));
    float3 c = src.rgb;
    if (LutSize >= 2.0)
    {
        c += (sampleLut(c) - c) * LutStrength;
    }
    if (VignetteStrength > 0.0)
    {
        float2 halfSize = OutSize * 0.5;
        float2 d = float2(px) + 0.5 - halfSize;
        float r = sqrt(dot(d, d)) / sqrt(dot(halfSize, halfSize));
        c *= 1.0 - VignetteStrength * smoothstep(VignetteRadius, 1.0, r);
    }
    if (GrainStrength > 0.0)
    {
        float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
        float midtone = 0.5 + 0.5 * (4.0 * luma * (1.0 - luma));
        uint cell = max(GrainCell, 1u);
        float noise = float(grainHash(px.x / cell, px.y / cell, Seed) >> 8) * (2.0 / 16777216.0) - 1.0;
        c += noise * GrainStrength * midtone;
    }
    c = saturate(c);
    if (palette)
    {
        float rank = palRank(px / cell);
        c = (PalMode == 2u) ? palTone(c, rank) : palNearest(c, rank);
    }
    return float4(c, src.a);
}
)hlsl";

}  // namespace mitiru::render
