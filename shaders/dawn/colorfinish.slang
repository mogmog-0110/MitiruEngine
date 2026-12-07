// 色の仕上げ (LUT・ビネット・フィルムグレイン・palette)。DX12 の DX12_COLOR_FINISH_PS と ColorFinishMath.hpp / PaletteFinishMath.hpp と同じ式。
// 出力のコピーを読み、LUT は 8 隅を整数座標で読んで自前でトライリニアに補間する (ハードウェアの補間は GPU で精度が違い、2D に展開した画像では隣の段へにじむ)。

struct ColorFinishCB
{
    float LutSize;
    float LutStrength;
    float VignetteStrength;
    float VignetteRadius;
    float GrainStrength;
    uint  GrainCell;
    uint  Seed;
    float pad0;
    float2 OutSize;
    float2 pad1;
};

[[vk::binding(0, 0)]] ConstantBuffer<ColorFinishCB> cf;
[[vk::binding(1, 0)]] Texture2D<float4> sceneCopy;
[[vk::binding(2, 0)]] Texture2D<float4> lutTex;

struct PaletteCB
{
    uint  Count;
    uint  Mode;
    uint  Pattern;
    uint  Cell;
    float Strength;
    float Cutoff;
    float2 pad;
    float4 Colors[48];
    uint4 Noise[128];
};

[[vk::binding(3, 0)]] ConstantBuffer<PaletteCB> pal;

struct FinishOut
{
    float4 pos : SV_Position;
};

[shader("vertex")]
FinishOut vsColorFinish(uint vid : SV_VertexID)
{
    FinishOut o;
    float2 t = float2(float((vid << 1u) & 2u), float(vid & 2u));
    o.pos = float4(t * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

uint grainHash(uint x, uint y, uint seed)
{
    uint h = (x * 0x8da6b343u) ^ (y * 0xd8163841u) ^ (seed * 0xcb1ab31fu);
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return h;
}

float3 lutTexel(int n, int r, int g, int b)
{
    return lutTex.Load(int3(b * n + r, g, 0)).rgb;
}

float3 sampleLut(float3 c)
{
    int n = int(cf.LutSize);
    float3 s = saturate(c) * (cf.LutSize - 1.0);
    float3 fl = floor(s);
    int3 lo = int3(fl);
    int3 hi = min(lo + int3(1, 1, 1), int3(n - 1, n - 1, n - 1));
    float3 f = s - fl;
    float3 sum = float3(0.0, 0.0, 0.0);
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

static const float PAL_BAYER[16] = {
    0.0, 8.0, 2.0, 10.0,
    12.0, 4.0, 14.0, 6.0,
    3.0, 11.0, 1.0, 9.0,
    15.0, 7.0, 13.0, 5.0
};

// PaletteFinishMath.hpp の paletteDitherRank と同じ。cell の格子の座標で引く
float palRank(uint2 a)
{
    float rank = 0.5;
    if (pal.Pattern == 1u)
    {
        rank = (PAL_BAYER[(a.y & 3u) * 4u + (a.x & 3u)] + 0.5) / 16.0;
    }
    else if (pal.Pattern == 2u)
    {
        uint i = (a.y & 31u) * 32u + (a.x & 31u);
        uint4 q = pal.Noise[i >> 3u];
        uint lane = (i >> 1u) & 3u;
        uint word = (lane == 0u) ? q.x : ((lane == 1u) ? q.y : ((lane == 2u) ? q.z : q.w));
        uint index = ((i & 1u) != 0u) ? (word >> 16u) : (word & 0xffffu);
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
    return (pal.Pattern == 0u) ? 0.0 : pal.Strength;
}

float3 palNearest(float3 c, float rank)
{
    uint best = 0u;
    float bestDistance = 3.402823e38;
    for (uint i = 0u; i < pal.Count; ++i)
    {
        float d = palDistance(c, pal.Colors[i].rgb);
        if (d < bestDistance) { bestDistance = d; best = i; }
    }
    float amount = palAmount();
    float3 b = pal.Colors[best].rgb;
    if (amount <= 0.0 || pal.Count < 2u || rank >= 0.5) { return b; }
    uint second = best;
    float secondDistance = 3.402823e38;
    for (uint k = 0u; k < pal.Count; ++k)
    {
        float d = palDistance(c, pal.Colors[k].rgb);
        if (k != best && d < secondDistance) { secondDistance = d; second = k; }
    }
    float3 s = pal.Colors[second].rgb;
    float3 w = float3(0.30, 0.55, 0.15) * (s - b);
    float projection = w.x * (c.x - b.x) + w.y * (c.y - b.y) + w.z * (c.z - b.z);
    float segment = w.x * (s.x - b.x) + w.y * (s.y - b.y) + w.z * (s.z - b.z);
    float threshold = 0.5 + (rank - 0.5) * amount;
    return (projection >= threshold * segment) ? s : b;
}

float3 palTone(float3 c, float rank)
{
    float luma = c.x * 0.30 + c.y * 0.55 + c.z * 0.15;
    if (luma <= pal.Cutoff || pal.Count < 2u) { return pal.Colors[0].rgb; }
    float value = (luma - pal.Cutoff) / (1.0 - pal.Cutoff);
    uint low = 0u;
    while (low < pal.Count - 2u && value > pal.Colors[low + 1u].w) { ++low; }
    float share = (value - pal.Colors[low].w) / (pal.Colors[low + 1u].w - pal.Colors[low].w);
    float threshold = 0.5 + (rank - 0.5) * palAmount();
    return pal.Colors[(share >= threshold) ? low + 1u : low].rgb;
}

[shader("fragment")]
float4 fsColorFinish(FinishOut i) : SV_Target
{
    uint2 px = uint2(i.pos.xy);
    bool usePalette = pal.Mode != 0u && pal.Count >= 1u;
    uint cell = max(pal.Cell, 1u);
    uint2 sp = px;
    if (usePalette && cell > 1u)
    {
        uint2 maxPx = uint2(cf.OutSize) - uint2(1u, 1u);
        sp = min((px / cell) * cell + cell / 2u, maxPx);
    }
    float4 src = sceneCopy.Load(int3(int2(sp), 0));
    float3 c = src.rgb;
    if (cf.LutSize >= 2.0)
    {
        c += (sampleLut(c) - c) * cf.LutStrength;
    }
    if (cf.VignetteStrength > 0.0)
    {
        float2 halfSize = cf.OutSize * 0.5;
        float2 d = float2(px) + float2(0.5, 0.5) - halfSize;
        float r = sqrt(dot(d, d)) / sqrt(dot(halfSize, halfSize));
        c *= 1.0 - cf.VignetteStrength * smoothstep(cf.VignetteRadius, 1.0, r);
    }
    if (cf.GrainStrength > 0.0)
    {
        float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
        float midtone = 0.5 + 0.5 * (4.0 * luma * (1.0 - luma));
        uint cell = max(cf.GrainCell, 1u);
        float noise = float(grainHash(px.x / cell, px.y / cell, cf.Seed) >> 8u) * (2.0 / 16777216.0) - 1.0;
        c += noise * cf.GrainStrength * midtone;
    }
    c = saturate(c);
    if (usePalette)
    {
        float rank = palRank(px / cell);
        c = (pal.Mode == 2u) ? palTone(c, rank) : palNearest(c, rank);
    }
    return float4(c, src.a);
}
