struct PaletteCB_std140_0
{
    @align(16) Count_0 : u32,
    @align(4) Mode_0 : u32,
    @align(8) Pattern_0 : u32,
    @align(4) Cell_0 : u32,
    @align(16) Strength_0 : f32,
    @align(4) Cutoff_0 : f32,
    @align(8) pad_0 : vec2<f32>,
    @align(16) Colors_0 : array<vec4<f32>, i32(48)>,
    @align(16) Noise_0 : array<vec4<u32>, i32(128)>,
};

@binding(3) @group(0) var<uniform> pal_0 : PaletteCB_std140_0;
struct ColorFinishCB_std140_0
{
    @align(16) LutSize_0 : f32,
    @align(4) LutStrength_0 : f32,
    @align(8) VignetteStrength_0 : f32,
    @align(4) VignetteRadius_0 : f32,
    @align(16) GrainStrength_0 : f32,
    @align(4) GrainCell_0 : u32,
    @align(8) Seed_0 : u32,
    @align(4) pad0_0 : f32,
    @align(16) OutSize_0 : vec2<f32>,
    @align(8) pad1_0 : vec2<f32>,
};

@binding(0) @group(0) var<uniform> cf_0 : ColorFinishCB_std140_0;
@binding(1) @group(0) var sceneCopy_0 : texture_2d<f32>;

@binding(2) @group(0) var lutTex_0 : texture_2d<f32>;

var<private> PAL_BAYER_0 : array<f32, i32(16)> = array<f32, i32(16)>( 0.0f, 8.0f, 2.0f, 10.0f, 12.0f, 4.0f, 14.0f, 6.0f, 3.0f, 11.0f, 1.0f, 9.0f, 15.0f, 7.0f, 13.0f, 5.0f );
struct FinishOut_0
{
    @builtin(position) pos_0 : vec4<f32>,
};

@vertex
fn vsColorFinish(@builtin(vertex_index) vid_0 : u32) -> FinishOut_0
{
    var o_0 : FinishOut_0;
    o_0.pos_0 = vec4<f32>(vec2<f32>(f32((((vid_0 << (u32(1)))) & (u32(2)))), f32((vid_0 & (u32(2))))) * vec2<f32>(2.0f, -2.0f) + vec2<f32>(-1.0f, 1.0f), 0.0f, 1.0f);
    return o_0;
}

fn lutTexel_0( n_0 : i32,  r_0 : i32,  g_0 : i32,  b_0 : i32) -> vec3<f32>
{
    var _S1 : vec3<i32> = vec3<i32>(b_0 * n_0 + r_0, g_0, i32(0));
    return (textureLoad((lutTex_0), ((_S1)).xy, ((_S1)).z)).xyz;
}

fn sampleLut_0( c_0 : vec3<f32>) -> vec3<f32>
{
    var n_1 : i32 = i32(cf_0.LutSize_0);
    var s_0 : vec3<f32> = saturate(c_0) * vec3<f32>((cf_0.LutSize_0 - 1.0f));
    var fl_0 : vec3<f32> = floor(s_0);
    var _S2 : vec3<i32> = vec3<i32>(fl_0);
    var _S3 : i32 = n_1 - i32(1);
    var _S4 : vec3<i32> = min(_S2 + vec3<i32>(i32(1), i32(1), i32(1)), vec3<i32>(_S3, _S3, _S3));
    var _S5 : vec3<f32> = s_0 - fl_0;
    const _S6 : vec3<f32> = vec3<f32>(0.0f, 0.0f, 0.0f);
    var corner_0 : i32 = i32(0);
    var sum_0 : vec3<f32> = _S6;
    loop
    {
        if((corner_0 < i32(8)))
        {
        }
        else
        {
            break;
        }
        var hr_0 : bool = ((corner_0 & (i32(1)))) != i32(0);
        var hg_0 : bool = ((corner_0 & (i32(2)))) != i32(0);
        var hb_0 : bool = ((corner_0 & (i32(4)))) != i32(0);
        var _S7 : f32;
        if(hr_0)
        {
            _S7 = _S5.x;
        }
        else
        {
            _S7 = 1.0f - _S5.x;
        }
        var _S8 : f32;
        if(hg_0)
        {
            _S8 = _S5.y;
        }
        else
        {
            _S8 = 1.0f - _S5.y;
        }
        var _S9 : f32 = _S7 * _S8;
        var _S10 : f32;
        if(hb_0)
        {
            _S10 = _S5.z;
        }
        else
        {
            _S10 = 1.0f - _S5.z;
        }
        var w_0 : f32 = _S9 * _S10;
        var _S11 : i32;
        if(hr_0)
        {
            _S11 = _S4.x;
        }
        else
        {
            _S11 = _S2.x;
        }
        var _S12 : i32;
        if(hg_0)
        {
            _S12 = _S4.y;
        }
        else
        {
            _S12 = _S2.y;
        }
        var _S13 : i32;
        if(hb_0)
        {
            _S13 = _S4.z;
        }
        else
        {
            _S13 = _S2.z;
        }
        var sum_1 : vec3<f32> = sum_0 + lutTexel_0(n_1, _S11, _S12, _S13) * vec3<f32>(w_0);
        corner_0 = corner_0 + i32(1);
        sum_0 = sum_1;
    }
    return sum_0;
}

fn grainHash_0( x_0 : u32,  y_0 : u32,  seed_0 : u32) -> u32
{
    var h_0 : u32 = ((((x_0 * u32(2376512323)) ^ ((y_0 * u32(3625334849))))) ^ ((seed_0 * u32(3407524639))));
    var h_1 : u32 = ((h_0 ^ (((h_0 >> (u32(16))))))) * u32(2146121005);
    var h_2 : u32 = ((h_1 ^ (((h_1 >> (u32(15))))))) * u32(2221713035);
    return (h_2 ^ (((h_2 >> (u32(16))))));
}

fn palRank_0( a_0 : vec2<u32>) -> f32
{
    var rank_0 : f32;
    if((pal_0.Pattern_0) == u32(1))
    {
        rank_0 = (PAL_BAYER_0[(((a_0.y) & (u32(3)))) * u32(4) + (((a_0.x) & (u32(3))))] + 0.5f) / 16.0f;
    }
    else
    {
        if((pal_0.Pattern_0) == u32(2))
        {
            var i_0 : u32 = (((a_0.y) & (u32(31)))) * u32(32) + (((a_0.x) & (u32(31))));
            var q_0 : vec4<u32> = pal_0.Noise_0[(i_0 >> (u32(3)))];
            var lane_0 : u32 = (((i_0 >> (u32(1)))) & (u32(3)));
            var word_0 : u32;
            if(lane_0 == u32(0))
            {
                word_0 = q_0.x;
            }
            else
            {
                if(lane_0 == u32(1))
                {
                    word_0 = q_0.y;
                }
                else
                {
                    if(lane_0 == u32(2))
                    {
                        word_0 = q_0.z;
                    }
                    else
                    {
                        word_0 = q_0.w;
                    }
                }
            }
            var index_0 : u32;
            if(((i_0 & (u32(1)))) != u32(0))
            {
                index_0 = (word_0 >> (u32(16)));
            }
            else
            {
                index_0 = (word_0 & (u32(65535)));
            }
            rank_0 = (f32(index_0) + 0.5f) / 1024.0f;
        }
        else
        {
            rank_0 = 0.5f;
        }
    }
    return rank_0;
}

fn palAmount_0() -> f32
{
    var _S14 : f32;
    if((pal_0.Pattern_0) == u32(0))
    {
        _S14 = 0.0f;
    }
    else
    {
        _S14 = pal_0.Strength_0;
    }
    return _S14;
}

fn palTone_0( c_1 : vec3<f32>,  rank_1 : f32) -> vec3<f32>
{
    var luma_0 : f32 = c_1.x * 0.30000001192092896f + c_1.y * 0.55000001192092896f + c_1.z * 0.15000000596046448f;
    var _S15 : bool;
    if((luma_0 <= (pal_0.Cutoff_0)))
    {
        _S15 = true;
    }
    else
    {
        _S15 = ((pal_0.Count_0) < u32(2));
    }
    if(_S15)
    {
        return pal_0.Colors_0[i32(0)].xyz;
    }
    var value_0 : f32 = (luma_0 - pal_0.Cutoff_0) / (1.0f - pal_0.Cutoff_0);
    var low_0 : u32 = u32(0);
    loop
    {
        if((low_0 < (pal_0.Count_0 - u32(2))))
        {
            _S15 = (value_0 > (pal_0.Colors_0[low_0 + u32(1)].w));
        }
        else
        {
            _S15 = false;
        }
        if(_S15)
        {
        }
        else
        {
            break;
        }
        low_0 = low_0 + u32(1);
    }
    var _S16 : u32 = low_0 + u32(1);
    if((((value_0 - pal_0.Colors_0[low_0].w) / (pal_0.Colors_0[_S16].w - pal_0.Colors_0[low_0].w)) >= (0.5f + (rank_1 - 0.5f) * palAmount_0())))
    {
        low_0 = _S16;
    }
    return pal_0.Colors_0[low_0].xyz;
}

fn palDistance_0( a_1 : vec3<f32>,  b_1 : vec3<f32>) -> f32
{
    var d_0 : vec3<f32> = a_1 - b_1;
    var _S17 : f32 = d_0.x;
    var _S18 : f32 = d_0.y;
    var _S19 : f32 = d_0.z;
    return _S17 * _S17 * 0.30000001192092896f + _S18 * _S18 * 0.55000001192092896f + _S19 * _S19 * 0.15000000596046448f;
}

fn palNearest_0( c_2 : vec3<f32>,  rank_2 : f32) -> vec3<f32>
{
    var bestDistance_0 : f32 = 3.40282306073709653e+38f;
    var best_0 : u32 = u32(0);
    var i_1 : u32 = u32(0);
    loop
    {
        if((i_1 < (pal_0.Count_0)))
        {
        }
        else
        {
            break;
        }
        var d_1 : f32 = palDistance_0(c_2, pal_0.Colors_0[i_1].xyz);
        if((d_1 < bestDistance_0))
        {
            bestDistance_0 = d_1;
            best_0 = i_1;
        }
        i_1 = i_1 + u32(1);
    }
    var amount_0 : f32 = palAmount_0();
    var b_2 : vec3<f32> = pal_0.Colors_0[best_0].xyz;
    var _S20 : bool;
    if((amount_0 <= 0.0f))
    {
        _S20 = true;
    }
    else
    {
        _S20 = ((pal_0.Count_0) < u32(2));
    }
    if(_S20)
    {
        _S20 = true;
    }
    else
    {
        _S20 = (rank_2 >= 0.5f);
    }
    if(_S20)
    {
        return b_2;
    }
    var secondDistance_0 : f32 = 3.40282306073709653e+38f;
    var second_0 : u32 = best_0;
    var k_0 : u32 = u32(0);
    loop
    {
        if((k_0 < (pal_0.Count_0)))
        {
        }
        else
        {
            break;
        }
        var d_2 : f32 = palDistance_0(c_2, pal_0.Colors_0[k_0].xyz);
        if(k_0 != best_0)
        {
            _S20 = (d_2 < secondDistance_0);
        }
        else
        {
            _S20 = false;
        }
        if(_S20)
        {
            secondDistance_0 = d_2;
            second_0 = k_0;
        }
        k_0 = k_0 + u32(1);
    }
    var s_1 : vec3<f32> = pal_0.Colors_0[second_0].xyz;
    var w_1 : vec3<f32> = vec3<f32>(0.30000001192092896f, 0.55000001192092896f, 0.15000000596046448f) * (s_1 - b_2);
    var _S21 : f32 = w_1.x;
    var _S22 : f32 = b_2.x;
    var _S23 : f32 = w_1.y;
    var _S24 : f32 = b_2.y;
    var _S25 : f32 = w_1.z;
    var _S26 : f32 = b_2.z;
    var _S27 : vec3<f32>;
    if(((_S21 * (c_2.x - _S22) + _S23 * (c_2.y - _S24) + _S25 * (c_2.z - _S26)) >= ((0.5f + (rank_2 - 0.5f) * amount_0) * (_S21 * (s_1.x - _S22) + _S23 * (s_1.y - _S24) + _S25 * (s_1.z - _S26)))))
    {
        _S27 = s_1;
    }
    else
    {
        _S27 = b_2;
    }
    return _S27;
}

struct pixelOutput_0
{
    @location(0) output_0 : vec4<f32>,
};

@fragment
fn fsColorFinish(@builtin(position) pos_1 : vec4<f32>) -> pixelOutput_0
{
    var _S28 : vec2<u32> = vec2<u32>(pos_1.xy);
    var usePalette_0 : bool;
    if((pal_0.Mode_0) != u32(0))
    {
        usePalette_0 = ((pal_0.Count_0) >= u32(1));
    }
    else
    {
        usePalette_0 = false;
    }
    var _S29 : u32 = max(pal_0.Cell_0, u32(1));
    var _S30 : bool;
    if(usePalette_0)
    {
        _S30 = (_S29 > u32(1));
    }
    else
    {
        _S30 = false;
    }
    var sp_0 : vec2<u32>;
    if(_S30)
    {
        var maxPx_0 : vec2<u32> = vec2<u32>(cf_0.OutSize_0) - vec2<u32>(u32(1), u32(1));
        var _S31 : vec2<u32> = vec2<u32>(_S29);
        var _S32 : vec2<u32> = _S28 / _S31;
        sp_0 = min(_S32 * _S31 + vec2<u32>((_S29 / u32(2))), maxPx_0);
    }
    else
    {
        sp_0 = _S28;
    }
    var _S33 : vec3<i32> = vec3<i32>(vec2<i32>(sp_0), i32(0));
    var src_0 : vec4<f32> = (textureLoad((sceneCopy_0), ((_S33)).xy, ((_S33)).z));
    var c_3 : vec3<f32> = src_0.xyz;
    var c_4 : vec3<f32>;
    if(((cf_0.LutSize_0) >= 2.0f))
    {
        c_4 = c_3 + (sampleLut_0(c_3) - c_3) * vec3<f32>(cf_0.LutStrength_0);
    }
    else
    {
        c_4 = c_3;
    }
    if(((cf_0.VignetteStrength_0) > 0.0f))
    {
        var halfSize_0 : vec2<f32> = cf_0.OutSize_0 * vec2<f32>(0.5f);
        var d_3 : vec2<f32> = vec2<f32>(_S28) + vec2<f32>(0.5f, 0.5f) - halfSize_0;
        c_4 = c_4 * vec3<f32>((1.0f - cf_0.VignetteStrength_0 * smoothstep(cf_0.VignetteRadius_0, 1.0f, sqrt(dot(d_3, d_3)) / sqrt(dot(halfSize_0, halfSize_0)))));
    }
    if(((cf_0.GrainStrength_0) > 0.0f))
    {
        var luma_1 : f32 = dot(c_4, vec3<f32>(0.2125999927520752f, 0.71520000696182251f, 0.072200000286102295f));
        var midtone_0 : f32 = 0.5f + 0.5f * (4.0f * luma_1 * (1.0f - luma_1));
        var _S34 : u32 = max(cf_0.GrainCell_0, u32(1));
        var _S35 : u32 = _S28.x / _S34;
        var _S36 : u32 = _S28.y / _S34;
        c_4 = c_4 + vec3<f32>(((f32(((grainHash_0(_S35, _S36, cf_0.Seed_0)) >> (u32(8)))) * 1.1920928955078125e-07f - 1.0f) * cf_0.GrainStrength_0 * midtone_0));
    }
    var c_5 : vec3<f32> = saturate(c_4);
    if(usePalette_0)
    {
        var _S37 : vec2<u32> = _S28 / vec2<u32>(_S29);
        var rank_3 : f32 = palRank_0(_S37);
        if((pal_0.Mode_0) == u32(2))
        {
            c_4 = palTone_0(c_5, rank_3);
        }
        else
        {
            c_4 = palNearest_0(c_5, rank_3);
        }
    }
    else
    {
        c_4 = c_5;
    }
    var _S38 : pixelOutput_0 = pixelOutput_0( vec4<f32>(c_4, src_0.w) );
    return _S38;
}

