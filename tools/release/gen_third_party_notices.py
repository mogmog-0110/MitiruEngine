#!/usr/bin/env python3
"""配布物に同梱する第三者ライセンス表記 THIRD_PARTY_NOTICES.txt を作る。

ライセンス本文は external/ の各ライブラリが持つ LICENSE (無いものはソース内の表記) から
そのまま写す。手で写すとバージョンが上がったときに古い本文が残るので、表 LIBRARIES だけを手で保つ。

使い方:
    python tools/release/gen_third_party_notices.py          # リポジトリ直下に書く
    python tools/release/gen_third_party_notices.py --check  # 書かれた内容が最新か調べる (差があれば 1)

SDL3 は on-demand で置かれる (tools/fetch_sdl3.py か configure) ので、それが無い環境では作れない。
配布物を作る機械で実行する。

ゲームの配布物には、そのビルドが実際に link した物と exe の隣に置いた物だけを書く。mitiru_host を
ビルドすると cmake/MitiruShipAssets.cmake がこの形で呼び、host の隣に THIRD_PARTY_NOTICES.txt を置く:
    python tools/release/gen_third_party_notices.py --features <定義の一覧> --sources <ソースの一覧> --deploy-dir <host の dir> --out <file>
<定義の一覧> は link した target の compile definitions (1 行 1 つ、MITIRU_HAS_JOLT=1 など)。
<ソースの一覧> は target ごとに 1 行の "SOURCE_DIR|ソース;ソース"。EnTT のような header だけの物は、
ゲームのソースが include したときだけ載せる。
"""

from __future__ import annotations

import argparse
import glob
import re
import sys
from dataclasses import dataclass
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
OUTPUT = REPO / "THIRD_PARTY_NOTICES.txt"

FREETYPE_CREDIT = (
    "Portions of this software are copyright (c) The FreeType Project "
    "(www.freetype.org). All rights reserved."
)

MIT_BODY = """Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE."""

BSD3_BODY = """Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. Neither the name of {owner} nor the names of its contributors may be used
   to endorse or promote products derived from this software without specific
   prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE."""

MPLUS_LICENSE = """Copyright (C) 2002-2013 M+ FONTS PROJECT

These fonts are free software.
Unlimited permission is granted to use, copy, and distribute them, with
or without modification, either commercially or noncommercially.
THESE FONTS ARE PROVIDED "AS IS" WITHOUT WARRANTY."""


LUMINA_SFX_MIT = """MIT License

Copyright (c) 2026 LuminaBench contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE."""


@dataclass(frozen=True)
class Library:
    name: str
    version: str  # 手で保つ。"{dir:<ファイルの glob>}" ならそのファイルのあるディレクトリ名から取る
    license: str
    url: str
    # ("file", パス) / ("excerpt", パス, 開始文字列, 終了文字列) / ("text", 本文)
    source: tuple
    # 配布物に載せる条件。"def:<定義>" は link した target にその定義がある時、"file:<glob>" は host の
    # dir にその file がある時、"include:<接頭辞>" は target のソースがその接頭辞で始まる名前を include する時
    # (header だけの物は定義を残さないので、読んだかどうかで決める)。どれか 1 つが合えば載せる。空なら常に載せる
    when: tuple = ()


SECTIONS: list[tuple[str, list[Library]]] = [
    ("Compiled into mitiru_host and game modules", [
        Library("FreeType", "2.14.3", "FreeType License (FTL)", "https://freetype.org",
                ("file", "external/freetype/docs/FTL.TXT")),
        Library("RmlUi", "6.3", "MIT", "https://github.com/mikke89/RmlUi",
                ("file", "external/rmlui/LICENSE.txt"),
                when=("def:MITIRU_HAS_RMLUI",)),
        Library("Third-party code inside RmlUi Core (robin-hood-hashing and others)", "", "MIT", "https://github.com/mikke89/RmlUi",
                ("file", "external/rmlui/Include/RmlUi/Core/Containers/LICENSE.txt"),
                when=("def:MITIRU_HAS_RMLUI",)),
        Library("HarfBuzz", "14.5.1", "MIT (\"Old MIT\")", "https://github.com/harfbuzz/harfbuzz",
                ("file", "external/harfbuzz/COPYING")),
        Library("msdfgen", "1.13", "MIT", "https://github.com/Chlumsky/msdfgen",
                ("file", "external/msdfgen/LICENSE.txt")),
        Library("msdf-atlas-gen", "1.4", "MIT", "https://github.com/Chlumsky/msdf-atlas-gen",
                ("file", "external/msdf-atlas-gen/LICENSE.txt")),
        Library("Dawn (WebGPU)", "v20261016.190333", "BSD-3-Clause", "https://dawn.googlesource.com/dawn",
                ("text", "Copyright The Dawn & Tint Authors\n\n" + BSD3_BODY.format(owner="the copyright holder") +
                 "\n\nDawn の webgpu_dawn.lib には、次の第三者のコードが入っている。Dawn の DEPS (このバージョンの 67d4d6e) が指すバージョンの"
                 "ライセンスを以下に載せる。Tint は Dawn と同じライセンス。"),
                when=("def:MITIRU_HAS_DAWN",)),
        Library("abseil-cpp (inside Dawn)", "", "Apache-2.0",
                "https://chromium.googlesource.com/chromium/src/third_party/abseil-cpp (af5aede14a0b)",
                ("file", "tools/release/licenses/dawn_abseil_cpp.txt"), when=("def:MITIRU_HAS_DAWN",)),
        Library("SPIRV-Tools (inside Dawn)", "", "Apache-2.0 (上の abseil-cpp と同じ全文)",
                "https://github.com/KhronosGroup/SPIRV-Tools (c7045209570a)",
                ("text", "Copyright (c) The Khronos Group Inc. and the SPIRV-Tools contributors (AUTHORS / CONTRIBUTORS of SPIRV-Tools)"),
                when=("def:MITIRU_HAS_DAWN",)),
        Library("SPIRV-Headers (inside Dawn, compiled into SPIRV-Tools)", "", "MIT-style (Khronos)",
                "https://github.com/KhronosGroup/SPIRV-Headers (86f980c731e6)",
                ("file", "tools/release/licenses/dawn_spirv_headers.txt"), when=("def:MITIRU_HAS_DAWN",)),
        Library("Jolt Physics", "5.x", "MIT", "https://github.com/jrouwe/JoltPhysics",
                ("file", "external/jolt/LICENSE"),
                when=("def:MITIRU_HAS_JOLT",)),
        Library("Box2D", "3.2.0", "MIT", "https://github.com/erincatto/box2d",
                ("file", "external/box2d/LICENSE"),
                when=("def:MITIRU_HAS_BOX2D",)),
        Library("Zstandard", "1.6.0", "BSD-3-Clause (dual BSD / GPLv2, used under BSD)",
                "https://github.com/facebook/zstd", ("file", "external/zstd/LICENSE"),
                when=("def:MITIRU_HAS_ZSTD",)),
        Library("D3D12 Memory Allocator", "3.2.0", "MIT",
                "https://github.com/GPUOpen-LibrariesAndSDKs/D3D12MemoryAllocator",
                ("file", "external/D3D12MemoryAllocator/LICENSE.txt")),
        Library("xxHash", "0.8.3", "BSD-2-Clause", "https://github.com/Cyan4973/xxHash",
                ("file", "external/xxhash/LICENSE")),
        Library("cpp-httplib", "0.58.0", "MIT", "https://github.com/yhirose/cpp-httplib",
                ("file", "external/httplib/LICENSE")),
        Library("fpng", "", "Unlicense (public domain)", "https://github.com/richgel999/fpng",
                ("excerpt", "external/fpng/fpng.cpp",
                 "This is free and unencumbered software released into the public domain.",
                 "For more information, please refer to <http://unlicense.org/>")),
        Library("efsw", "1.7.2", "MIT", "https://github.com/SpartanJ/efsw",
                ("file", "external/efsw/LICENSE"),
                when=("def:MITIRU_HAS_EFSW",)),
        Library("Taskflow", "4.1.0", "MIT", "https://github.com/taskflow/taskflow",
                ("file", "external/taskflow/LICENSE"),
                when=("def:MITIRU_HAS_TASKFLOW",)),
        Library("bc7enc_rdo (bc7enc / rgbcx / bc7decomp)", "", "MIT or public domain",
                "https://github.com/richgel999/bc7enc_rdo", ("file", "external/bc7enc_rdo/LICENSE")),
        Library("tinyexr (tinyexr.h)", "v3.2.0", "BSD-3-Clause", "https://github.com/syoyo/tinyexr",
                ("file", "external/tinyexr/LICENSE")),
        Library("miniz (inside tinyexr)", "11.0.2", "MIT", "https://github.com/richgel999/miniz",
                ("file", "external/tinyexr/deps/miniz/LICENSE")),
        Library("Basis Universal (transcoder)", "v2_50", "Apache-2.0", "https://github.com/BinomialLLC/basis_universal",
                ("file", "external/basis_universal/LICENSE")),
        Library("Basis Universal NOTICE (Apache-2.0 section 4(d))", "", "Apache-2.0",
                "https://github.com/BinomialLLC/basis_universal",
                ("file", "external/basis_universal/NOTICE")),
        Library("Zstandard header inside Basis Universal (zstd/zstd.h; the compiled zstd is the Zstandard entry above)", "1.5.x",
                "BSD-3-Clause", "https://github.com/facebook/zstd",
                ("file", "external/basis_universal/zstd/LICENSE")),
        Library("NVIDIA FLIP", "", "BSD-3-Clause", "https://github.com/NVlabs/flip",
                ("file", "external/flip/LICENSE"),
                when=("def:MITIRU_HAS_FLIP",)),
        Library("Recast & Detour", "1.6.0", "zlib", "https://github.com/recastnavigation/recastnavigation",
                ("file", "external/recastnavigation/License.txt"),
                when=("def:MITIRU_HAS_DETOUR", "def:MITIRU_HAS_RECAST")),
        Library("GekkoNet (only with MITIRU_WITH_GEKKONET)", "", "BSD-2-Clause", "https://github.com/HeatXD/GekkoNet",
                ("file", "external/GekkoNet/LICENSE"),
                when=("def:MITIRU_HAS_GEKKONET",)),
        Library("zpp_bits (inside GekkoNet)", "", "MIT", "https://github.com/eyalz800/zpp_bits",
                ("file", "external/GekkoNet/GekkoLib/thirdparty/zpp/LICENSE"),
                when=("def:MITIRU_HAS_GEKKONET",)),
        Library("meshoptimizer", "1.0", "MIT", "https://github.com/zeux/meshoptimizer",
                ("file", "external/meshoptimizer/LICENSE.md")),
        Library("MikkTSpace", "3e895b49 (2020-03-25)", "zlib-style (notice in mikktspace.h)", "https://github.com/mmikk/MikkTSpace",
                ("excerpt", "external/mikktspace/mikktspace.h", " *  Copyright (C) 2011 by Morten S. Mikkelsen",
                 " *  3. This notice may not be removed or altered from any source distribution.")),
        Library("cgltf", "", "MIT", "https://github.com/jkuhlmann/cgltf",
                ("excerpt", "external/cgltf/cgltf.h", "cgltf is distributed under MIT license:", " * SOFTWARE.")),
        Library("jsmn (inside cgltf)", "", "MIT", "https://github.com/zserge/jsmn",
                ("excerpt", "external/cgltf/cgltf.h", "Copyright (c) 2010 Serge A. Zaitsev", " * THE SOFTWARE.")),
        Library("ufbx", "0.23.1", "MIT or public domain", "https://github.com/ufbx/ufbx",
                ("file", "external/ufbx/LICENSE")),
        Library("tinyobjloader", "1.x", "MIT", "https://github.com/tinyobjloader/tinyobjloader",
                ("excerpt", "external/tiny_obj_loader.h", "The MIT License (MIT)", "THE SOFTWARE.")),
        Library("stb_image / stb_image_write / stb_vorbis", "", "MIT or public domain", "https://github.com/nothings/stb",
                ("excerpt", "external/stb/stb_image.h",
                 "This software is available under 2 licenses",
                 "WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.")),
        Library("miniaudio", "0.11.25", "Public domain or MIT No Attribution", "https://miniaud.io",
                ("excerpt", "external/miniaudio.h",
                 "This software is available as a choice of the following licenses.",
                 "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\nSOFTWARE.")),
        Library("JSON for Modern C++ (nlohmann/json)", "3.11.3", "MIT", "https://github.com/nlohmann/json",
                ("file", "external/nlohmann/LICENSE.MIT")),
        Library("GLM", "1.1.0", "MIT", "https://github.com/g-truc/glm",
                ("text", "Copyright (c) 2005 - G-Truc Creation\n\n" + MIT_BODY)),
        Library("EnTT", "3.13.2", "MIT", "https://github.com/skypjack/entt",
                ("file", "external/vendored/entt/LICENSE"),
                when=("include:entt/", "include:mitiru/ecs/EnttBridge.hpp")),
        # クリップの圧縮 (animation/AnimCompress.hpp) を読んだ物だけに載せる。RTM は ACL の数学
        Library("ACL (Animation Compression Library)", "2.1.0", "MIT", "https://github.com/nfrechette/acl",
                ("file", "external/vendored/acl/LICENSE"),
                when=("include:acl/", "include:mitiru/animation/AnimCompress.hpp")),
        Library("Realtime Math (RTM, used by ACL)", "2.2.0 (d7982f2)", "MIT", "https://github.com/nfrechette/rtm",
                ("file", "external/vendored/rtm/LICENSE"),
                when=("include:rtm/", "include:mitiru/animation/AnimCompress.hpp")),
        # 効果音のレシピの仕上げ・形・検査の式 (audio/synth/) は lumina-sfx の engine/ と qa/ (MIT) に倣った。音の素材 (recipes/) は使っていない
        Library("lumina-sfx (engine and QA code only, not its sound library)", "1.1.0", "MIT", "https://github.com/LuminaBench/lumina-sfx",
                ("text", LUMINA_SFX_MIT),
                when=("include:mitiru/audio/synth/",)),
        # renderdoc.dll は配らない。--renderdoc-capture が読む API の宣言 (header) だけが host に入る
        Library("RenderDoc in-application API (renderdoc_app.h)", "1.41", "MIT", "https://github.com/baldurk/renderdoc",
                ("file", "external/vendored/renderdoc/LICENSE.md"),
                when=("include:renderdoc/", "include:mitiru/debug/RenderDocLoad.hpp")),
        # 日本語の文節の表 (ja.json) を C++ の表に写した物。表を引く header を読んだ物だけに載せる
        Library("BudouX (Japanese phrase model and scoring, ported to C++)", "0.9.3 (25946bb)", "Apache-2.0",
                "https://github.com/google/budoux", ("file", "external/budoux/LICENSE"),
                when=("include:mitiru/i18n/PhraseBreak.hpp", "include:mitiru/i18n/detail/BudouxJaData.hpp",
                      "include:mitiru/ui_rml/RmlPhraseElement.hpp", "def:MITIRU_HAS_RMLUI")),
        Library("FastNoiseLite", "1.1.1 (7ccfbc1)", "MIT", "https://github.com/Auburn/FastNoiseLite",
                ("file", "external/FastNoiseLite/LICENSE"),
                when=("include:mitiru/math/Noise.hpp", "include:FastNoiseLite/")),
        # DMath (float の sin / cos / pow など) は openlibm (FreeBSD msun、FDLIBM) の float 用を C++ の header に移した物。
        # 本文は openlibm の LICENSE.md の FDLIBM と FreeBSD msun の節。取得元は master 5fe39974 (2026-09-02)
        Library("openlibm (float functions of FreeBSD msun / FDLIBM, ported to C++ headers)", "master 5fe39974", "FDLIBM notice + BSD-2-Clause",
                "https://github.com/JuliaMath/openlibm", ("file", "tools/release/licenses/openlibm.txt"),
                when=("include:mitiru/math/DMath.hpp", "include:mitiru/math/detail/")),
        Library("ymfm (inside MitiruMML)", "", "BSD-3-Clause", "https://github.com/aaronsgiles/ymfm",
                ("file", "external/mml/external/ymfm/LICENSE")),
        Library("emu76489 (SN76489 emulator, inside MitiruMML)", "c0fa097", "MIT", "https://github.com/digital-sound-antiques/emu76489",
                ("file", "external/mml/external/emu76489/LICENSE")),
        # zlib の条件 2 (変更したソースは変更したと明記する)。取得したままではノイズと三角波が鳴らなかったので 2 か所を直してある
        Library("vgsound_emu NES APU (inside MitiruMML, noise and triangle fixed: modified source)", "c75c046", "zlib License",
                "https://gitlab.com/cam900/vgsound_emu", ("file", "external/mml/external/vgsound_emu/LICENSE")),
        Library("XeGTAO", "1.30 (a5b1686c)", "MIT", "https://github.com/GameTechDev/XeGTAO",
                ("file", "external/XeGTAO/LICENSE")),
        Library("Signalsmith Stretch", "1.4.0 (a670068)", "MIT", "https://github.com/Signalsmith-Audio/signalsmith-stretch",
                ("file", "external/signalsmith-stretch/LICENSE.txt")),
        Library("Signalsmith Linear (DSP library used by Signalsmith Stretch)", "0.6.4 (de55e6a)", "MIT", "https://github.com/Signalsmith-Audio/linear",
                ("file", "external/signalsmith-linear/LICENSE.txt")),
        Library("SMAA", "", "MIT", "https://github.com/iryoku/smaa",
                ("file", "external/SMAA/LICENSE")),
        Library("pl_mpeg (MPEG-1 video decoder, only with MITIRU_WITH_VIDEO)", "c871f2b (2025-12-30)", "MIT", "https://github.com/phoboslab/pl_mpeg",
                ("text", "Copyright (c) Dominic Szablewski (https://phoboslab.org)\n\n" + MIT_BODY
                 + "\n\nUpstream declares the license as SPDX-License-Identifier: MIT in pl_mpeg.h and \"MIT licensed\" in its README; "
                 "it ships no separate LICENSE file, so the standard MIT text is given here."),
                when=("def:MITIRU_HAS_VIDEO",)),
        Library("dav1d (AV1 video decoder, only with MITIRU_WITH_VIDEO and MITIRU_VIDEO_AV1)", "1.5.4", "BSD-2-Clause", "https://code.videolan.org/videolan/dav1d",
                ("file", "external/dav1d/COPYING"), when=("def:MITIRU_HAS_VIDEO_AV1",)),
        Library("libwebm mkvparser (WebM reader, only with MITIRU_WITH_VIDEO and MITIRU_VIDEO_AV1)", "1.0.0.32", "BSD-3-Clause", "https://github.com/webmproject/libwebm",
                ("file", "external/libwebm/LICENSE.TXT"), when=("def:MITIRU_HAS_VIDEO_AV1",)),
        Library("Additional IP Rights Grant (Patents) for libwebm", "", "WebM Project patent grant", "https://github.com/webmproject/libwebm",
                ("file", "external/libwebm/PATENTS.TXT"), when=("def:MITIRU_HAS_VIDEO_AV1",)),
        Library("Manifold (mesh booleans for the mitiru_shape tool, only with MITIRU_WITH_MANIFOLD)", "3.5.5", "Apache-2.0",
                "https://github.com/elalish/manifold",
                ("file", "external/manifold/LICENSE"), when=("def:MITIRU_HAS_MANIFOLD",)),
        Library("3x3 SVD inside Manifold (src/svd.h)", "", "MIT", "https://github.com/elalish/manifold",
                ("text", "Copyright (c) 2019 wi-re\n\n" + MIT_BODY), when=("def:MITIRU_HAS_MANIFOLD",)),
        Library("SVT-AV1 (AV1 encoder for the mitiru_av1 tool, only with MITIRU_WITH_AV1_ENCODE)", "4.3.0", "BSD-3-Clause-Clear",
                "https://gitlab.com/AOMediaCodec/SVT-AV1",
                ("file", "external/svt-av1/LICENSE.md"), when=("def:MITIRU_HAS_AV1_ENCODE",)),
        Library("SVT-AV1 patent license (Alliance for Open Media Patent License 1.0)", "4.3.0", "AOM Patent License 1.0",
                "https://gitlab.com/AOMediaCodec/SVT-AV1",
                ("file", "external/svt-av1/PATENTS.md"), when=("def:MITIRU_HAS_AV1_ENCODE",)),
        Library("libaom-derived code inside SVT-AV1 (third_party/aom, aom_dsp)", "", "BSD-2-Clause",
                "https://gitlab.com/AOMediaCodec/SVT-AV1",
                ("file", "external/svt-av1/LICENSE-BSD2.md"), when=("def:MITIRU_HAS_AV1_ENCODE",)),
        Library("FAST corner detector inside SVT-AV1 (third_party/fastfeat)", "", "BSD-3-Clause",
                "https://gitlab.com/AOMediaCodec/SVT-AV1",
                ("file", "external/svt-av1/third_party/fastfeat/LICENSE"), when=("def:MITIRU_HAS_AV1_ENCODE",)),
        Library("safestringlib inside SVT-AV1 (third_party/safestringlib)", "", "MIT",
                "https://github.com/intel/safestringlib",
                ("file", "external/svt-av1/third_party/safestringlib/LICENSE"), when=("def:MITIRU_HAS_AV1_ENCODE",)),
        Library("ThorVG (Lottie renderer for RmlUi, only with MITIRU_WITH_LOTTIE)", "1.1.4", "MIT", "https://github.com/thorvg/thorvg",
                ("file", "external/thorvg/LICENSE"), when=("def:MITIRU_HAS_LOTTIE",)),
        Library("RapidJSON (inside ThorVG's Lottie loader, only with MITIRU_WITH_LOTTIE)", "", "MIT", "https://github.com/Tencent/rapidjson",
                ("file", "external/thorvg/src/modules/lottie/rapidjson/LICENSE"), when=("def:MITIRU_HAS_LOTTIE",)),
        Library("lunasvg (SVG renderer for RmlUi, only with MITIRU_WITH_SVG)", "", "MIT", "https://github.com/sammycage/lunasvg",
                ("file", "external/lunasvg/LICENSE"), when=("def:MITIRU_HAS_SVG",)),
        Library("plutovg (inside lunasvg, only with MITIRU_WITH_SVG)", "", "MIT", "https://github.com/sammycage/plutovg",
                ("file", "external/lunasvg/plutovg/LICENSE"), when=("def:MITIRU_HAS_SVG",)),
        Library("Windows Media Foundation (H.264 / MP4 decoding, only with MITIRU_WITH_VIDEO_MF)", "OS component", "Microsoft Windows",
                "https://learn.microsoft.com/windows/win32/medfound/microsoft-media-foundation-sdk",
                ("text", "The H.264 decoder is the one that ships with the player's Windows; this software does not include or redistribute it.\n\n"
                 "H.264 (AVC) is covered by patents licensed through patent pools such as Via LA. Whether a game that plays H.264 video needs "
                 "a licence is for its publisher to confirm. A Windows N edition has no Media Foundation until the Media Feature Pack is "
                 "installed; the video then does not play and the game says so once."),
                when=("def:MITIRU_HAS_VIDEO_MF",)),
        Library("Effekseer", "", "MIT", "https://github.com/effekseer/Effekseer",
                ("file", "external/Effekseer/LICENSE"), when=("def:MITIRU_HAS_EFFEKSEER",)),
        Library("LLGI (inside Effekseer)", "", "MIT", "https://github.com/altseed/LLGI",
                ("file", "external/Effekseer/Dev/Cpp/3rdParty/LLGI/LICENSE"), when=("def:MITIRU_HAS_EFFEKSEER",)),
        Library("spdlog", "1.17.0", "MIT", "https://github.com/gabime/spdlog",
                ("file", "external/vendored/spdlog/LICENSE"), when=("def:MITIRU_HAS_SPDLOG",)),
        Library("{fmt} (inside spdlog)", "", "MIT", "https://github.com/fmtlib/fmt",
                ("text", "Copyright (c) 2012 - present, Victor Zverovich and {fmt} contributors\n\n" + MIT_BODY
                 + "\n\n--- Optional exception to the license ---\n\n"
                 "As an exception, if, as a result of your compiling your source code, portions\n"
                 "of this Software are embedded into a machine-executable object form of such\n"
                 "source code, you may redistribute such embedded portions in such object form\n"
                 "without including the above copyright and permission notices."),
                when=("def:MITIRU_HAS_SPDLOG",)),
        Library("Tracy Profiler", "", "BSD-3-Clause", "https://github.com/wolfpld/tracy",
                ("file", "external/tracy/LICENSE"), when=("def:MITIRU_HAS_TRACY",)),
        Library("sentry-native", "", "MIT", "https://github.com/getsentry/sentry-native",
                ("text", "Copyright (c) 2019 Sentry (https://sentry.io) and individual contributors.\n\n" + MIT_BODY),
                when=("def:MITIRU_HAS_SENTRY",)),
        Library("Breakpad (inside sentry-native)", "", "BSD-3-Clause", "https://chromium.googlesource.com/breakpad/breakpad",
                ("text", "Copyright 2006 Google LLC\n\n" + BSD3_BODY.format(owner="Google LLC")),
                when=("def:MITIRU_HAS_SENTRY",)),
        Library("GameNetworkingSockets", "", "BSD-3-Clause", "https://github.com/ValveSoftware/GameNetworkingSockets",
                ("file", "external/GameNetworkingSockets/LICENSE"), when=("def:MITIRU_HAS_GNS",)),
        Library("Protocol Buffers (with GameNetworkingSockets)", "", "BSD-3-Clause", "https://github.com/protocolbuffers/protobuf",
                ("file", "external/protobuf/LICENSE"), when=("def:MITIRU_HAS_GNS",)),
        Library("libsodium (with GameNetworkingSockets)", "", "ISC", "https://github.com/jedisct1/libsodium",
                ("file", "external/libsodium/LICENSE"), when=("def:MITIRU_HAS_GNS",)),
        Library("Live2D Cubism Core", "", "Live2D Proprietary Software License", "https://www.live2d.com/sdk/",
                ("text", "Live2D Cubism Core is used under the Live2D Proprietary Software License Agreement.\n"
                         "https://www.live2d.com/eula/live2d-proprietary-software-license-agreement_en.html"),
                when=("def:MITIRU_HAS_CUBISM_CORE",)),
        Library("Live2D Cubism Native Framework", "", "Live2D Open Software License", "https://github.com/Live2D/CubismNativeFramework",
                ("text", "Live2D Cubism Native Framework is used under the Live2D Open Software License Agreement.\n"
                         "https://www.live2d.com/eula/live2d-open-software-license-agreement_en.html"),
                when=("def:MITIRU_HAS_CUBISM_FRAMEWORK",)),
        Library("AMD FidelityFX SDK (FSR 3.1)", "1.1.4", "MIT", "https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK",
                ("text", "Copyright (c) 2023-2024 Advanced Micro Devices, Inc. All rights reserved.\n\n" + MIT_BODY),
                when=("def:MITIRU_HAS_FSR3",)),
    ]),
    ("Runtime files shipped next to mitiru_host.exe", [

        Library("SDL3", "{dir:external/sdl3/SDL3-*/LICENSE.txt}", "zlib", "https://libsdl.org",
                ("file", "external/sdl3/SDL3-*/LICENSE.txt"),
                when=("file:SDL3.dll",)),
        Library("ONNX Runtime (only when onnxruntime.dll is present)", "", "MIT",
                "https://github.com/microsoft/onnxruntime",
                ("text", "Copyright (c) Microsoft Corporation\n\n" + MIT_BODY),
                when=("file:onnxruntime.dll",)),
        Library("DirectML (only when DirectML.dll is present)", "", "Microsoft Software License Terms",
                "https://www.nuget.org/packages/Microsoft.AI.DirectML",
                ("text", "DirectML.dll is redistributed under the Microsoft Software License Terms\n"
                         "for the Microsoft.AI.DirectML package."),
                when=("file:DirectML.dll",)),
        Library("AccessKit (only when accesskit.dll is present)", "0.23.2", "MIT OR Apache-2.0 (MIT で使う)",
                "https://github.com/AccessKit/accesskit-c",
                ("file", "external/accesskit/LICENSE-MIT"),
                when=("file:accesskit.dll",)),
        Library("Chromium UI Automation code (inside AccessKit)", "", "BSD-3-Clause",
                "https://github.com/AccessKit/accesskit-c",
                ("file", "external/accesskit/LICENSE.chromium"),
                when=("file:accesskit.dll",)),
        Library("Rust crates compiled into accesskit.dll", "", "MIT / Apache-2.0 / BSD-3-Clause / Zlib / Unicode-DFS-2016 ほか",
                "https://github.com/AccessKit/accesskit-c (Cargo.lock)",
                ("file", "tools/release/licenses/accesskit_crates.txt"),
                when=("file:accesskit.dll",)),
        Library("Microsoft Visual C++ runtime", "14.x", "Microsoft Software License Terms",
                "https://visualstudio.microsoft.com",
                ("text", "vcruntime140*.dll / msvcp140*.dll are redistributable code under the\n"
                         "Microsoft Software License Terms for Microsoft Visual Studio.")),
    ]),
    ("Fonts (assets/fonts)", [
        Library("M PLUS Rounded 1c / IBM Plex Mono / Pacifico", "", "SIL Open Font License 1.1",
                "https://scripts.sil.org/OFL", ("file", "assets/fonts/OFL.txt")),
        Library("PixelMplus", "", "M+ FONT LICENSE", "http://itouhiro.hatenablog.com/entry/20130602/font",
                ("text", MPLUS_LICENSE),
                when=("file:assets/fonts/PixelMplus*.ttf",)),
    ]),
]


def _resolve(pattern: str) -> Path:
    hits = sorted(glob.glob(str(REPO / pattern)))
    if not hits:
        raise SystemExit(f"license source not found: {pattern} "
                         "(SDL3 は tools/fetch_sdl3.py で置いてから実行する)")
    return Path(hits[-1])


def _strip_comment(lines: list[str]) -> str:
    out = []
    for line in lines:
        s = line.rstrip()
        for prefix in (" * ", " *", "\t"):
            if s.startswith(prefix):
                s = s[len(prefix):]
                break
        out.append(s)
    return "\n".join(out)


def license_text(source: tuple) -> str:
    kind = source[0]
    if kind == "text":
        return source[1]
    path = _resolve(source[1])
    text = path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
    if kind == "file":
        return text.strip("\n﻿")
    start = text.index(source[2])
    end = text.index(source[3], start) + len(source[3])
    return _strip_comment(text[start:end].split("\n"))


def version_of(lib: Library) -> str:
    """バージョンの表記。"{dir:<ファイルの glob>}" はそのファイルが置かれたディレクトリ名を使う (バージョンを手で書き換え忘れないように)。"""
    if lib.version.startswith("{dir:") and lib.version.endswith("}"):
        return _resolve(lib.version[5:-1]).parent.name
    return lib.version


def read_features(path: Path) -> set[str]:
    """compile definitions の一覧 (1 行 1 つ、";" 区切りも可) から、定義の名前の組を作る。値が 0 の定義は外す。"""
    names = set()
    for item in re.split(r"[;\n]", path.read_text(encoding="utf-8")):
        item = item.strip()
        if not item:
            continue
        name, _, value = item.partition("=")
        if value.strip() not in ("0", "OFF"):
            names.add(name.strip())
    return names


INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)
SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".inc", ".ipp")


def read_sources(path: Path) -> list[Path]:
    """target ごとの "SOURCE_DIR|ソース;ソース" の行から、C / C++ のソースの絶対パスを並べる。"""
    files = []
    for line in path.read_text(encoding="utf-8").splitlines():
        base, _, sources = line.partition("|")
        for item in sources.split(";"):
            item = item.strip()
            if item and item.lower().endswith(SOURCE_SUFFIXES):
                p = Path(item)
                files.append(p if p.is_absolute() else Path(base) / p)
    return files


def collect_includes(sources: list[Path]) -> set[str]:
    """ソースと、そこから "..." で読むヘッダをたどり、include した名前をすべて集める。<...> の先はたどらない。"""
    names: set[str] = set()
    seen: set[Path] = set()
    pending = [p.resolve() for p in sources]
    while pending:
        path = pending.pop()
        if path in seen or not path.is_file():
            continue
        seen.add(path)
        for quote, name in INCLUDE_RE.findall(path.read_text(encoding="utf-8", errors="replace")):
            names.add(name.replace("\\", "/"))
            if quote == '"':
                pending.append((path.parent / name).resolve())
    return names


def shipped(lib: Library, features: set[str] | None, deploy_dir: Path | None,
            includes: set[str] | None = None) -> bool:
    """features が None (リポジトリの全部入りの表) なら常に載せる。"""
    if features is None or not lib.when:
        return True
    for c in lib.when:
        kind, _, arg = c.partition(":")
        if kind == "def" and arg in features:
            return True
        if kind == "file" and deploy_dir is not None and any(deploy_dir.glob(arg)):
            return True
        if kind == "include" and includes is not None and any(name.startswith(arg) for name in includes):
            return True
    return False


def render(features: set[str] | None = None, deploy_dir: Path | None = None,
           includes: set[str] | None = None) -> str:
    parts = [
        "MitiruEngine - third-party notices",
        "==================================",
        "",
        "This distribution contains the following third-party software.",
        "",
        FREETYPE_CREDIT,
        "",
    ]
    for title, all_libs in SECTIONS:
        libs = [lib for lib in all_libs if shipped(lib, features, deploy_dir, includes)]
        if not libs:
            continue
        parts += ["", "#" * 78, f"# {title}", "#" * 78]
        for lib in libs:
            version = f" {version_of(lib)}" if lib.version else ""
            parts += ["", "-" * 78, f"{lib.name}{version}", f"License: {lib.license}",
                      f"Source:  {lib.url}", "-" * 78, "", license_text(lib.source)]
    return "\n".join(parts).rstrip() + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="内容が最新か調べるだけで書かない")
    ap.add_argument("--features", type=Path, help="link した target の compile definitions の一覧。載せる物を絞る")
    ap.add_argument("--deploy-dir", type=Path, help="host の dir。exe の隣に置いた DLL と書体で載せる物を決める")
    ap.add_argument("--sources", type=Path,
                    help="link した target の SOURCE_DIR とソースの一覧。header だけの物を読んだかで載せる物を決める")
    ap.add_argument("--out", type=Path, help="書く先 (既定はリポジトリ直下)")
    args = ap.parse_args()
    if args.features is not None:
        includes = collect_includes(read_sources(args.sources)) if args.sources is not None else None
        text = render(read_features(args.features), args.deploy_dir, includes)
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(text, encoding="utf-8", newline="\n")
        return 0
    text = render()
    if args.check:
        current = OUTPUT.read_text(encoding="utf-8") if OUTPUT.exists() else ""
        if current != text:
            print(f"{OUTPUT.name} is out of date: run tools/release/gen_third_party_notices.py",
                  file=sys.stderr)
            return 1
        return 0
    OUTPUT.write_text(text, encoding="utf-8", newline="\n")
    print(f"wrote {OUTPUT} ({len(text.splitlines())} lines)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
