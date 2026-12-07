include(FetchContent)
FetchContent_Declare(Catch2
	GIT_REPOSITORY https://github.com/catchorg/Catch2.git
	GIT_TAG v3.8.0
	GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(Catch2)

# チップごとの検査 (TestChip*.cpp) は、足すだけで拾う
file(GLOB MML_CHIP_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/TestChip*.cpp)
add_executable(mml_tests TestMml.cpp TestFoundation.cpp TestOpnaFoundation.cpp TestPitch.cpp TestStreamMulti.cpp ${MML_CHIP_TEST_SOURCES})
target_link_libraries(mml_tests PRIVATE mitiru_mml::mitiru_mml Catch2::Catch2WithMain)

if(WIN32)
	target_link_libraries(mml_tests PRIVATE winmm.lib cabinet.lib)
endif()

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(CTest)
include(Catch)
catch_discover_tests(mml_tests)

# レンダリングの速度とハッシュを測る道具 (Release でビルドして使う)
add_executable(mml_bench MmlBench.cpp)
target_link_libraries(mml_bench PRIVATE mitiru_mml::mitiru_mml)

# 現代的な音源 (SF2 サンプラー、シンセ、ドラムシンセ) と制作の機能の検査
add_executable(mml_modern_tests TestModernSyntax.cpp TestModernSampler.cpp TestModernSynth.cpp TestModernDrums.cpp TestModernMix.cpp TestModernSong.cpp TestModernHash.cpp TestIntegratedSong.cpp TestRealSf2.cpp TestStreamModern.cpp TestGrammar.cpp TestStreamMacro.cpp TestSend.cpp TestMacroArgs.cpp TestModernChips2.cpp TestLoopSync.cpp TestModernWavetable.cpp TestModernSf2Mods.cpp TestModernHuman.cpp TestModernDouble.cpp TestModernVary.cpp)
# ミックス段 (ステレオの送り、EQ、サチュレーション、コンプレッサーなど) の検査
target_sources(mml_modern_tests PRIVATE TestStereoSend.cpp TestMixFx.cpp TestLintLowEnd.cpp)
# mml-mix と mml-human を統合した曲の検査
target_sources(mml_modern_tests PRIVATE TestMixHumanCombined.cpp)
# 音長 (3 連符、付点)、小数のテンポとランプ、拍子、トラックごとの速さの検査
target_sources(mml_modern_tests PRIVATE TestTimeAxis.cpp)
# synth の表現 (グライド、ピッチエンベロープ、2 つ目の LFO、ベロシティの送り先) の検査
target_sources(mml_modern_tests PRIVATE TestModernSynthExpr.cpp)
target_sources(mml_modern_tests PRIVATE TestModernVaFilter.cpp)
# サンプラーの質と表現 (sm24、SF3、SFZ、ペダル、ベロシティ → カットオフ)
target_sources(mml_modern_tests PRIVATE TestModernSamplerRich.cpp TestModernSfz.cpp)
# 畳み込みリバーブ、合成 IR、名前付きリバーブ (send=<名前>)
target_sources(mml_modern_tests PRIVATE TestReverbConvolver.cpp TestReverbSynthIr.cpp TestNamedReverb.cpp)
# 質を落とす処理、テープの揺れ、サチュレーションの型、逆再生リバーブの検査
target_sources(mml_modern_tests PRIVATE TestLofiFx.cpp)
# 適応型音楽 (終わらないループ、区間の遷移、拍の通知、クロスフェード)
target_sources(mml_modern_tests PRIVATE TestAdaptive.cpp)
# 時間の扱い・synth の表現と適応型音楽を 1 曲で同時に使う
target_sources(mml_modern_tests PRIVATE TestRicherAdaptive.cpp)
target_link_libraries(mml_modern_tests PRIVATE mitiru_mml::mitiru_mml Catch2::Catch2WithMain)
# 時間、synth の表現、名前付きリバーブ、ローファイ、微分音を 1 曲で使った検査 (統合したブランチの組み合わせ)
target_sources(mml_modern_tests PRIVATE TestRicherCombined.cpp)
# ハッシュの表 (modern_hashes.txt) の場所
target_compile_definitions(mml_modern_tests PRIVATE MITIRU_MML_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
	MITIRU_MML_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../examples")
if(WIN32)
	target_link_libraries(mml_modern_tests PRIVATE winmm.lib cabinet.lib)
endif()
catch_discover_tests(mml_modern_tests)

# 微分音、FM 音色、変奏、ドラムの Xvel と帯域、NES の直流の検査 (mml_modern_tests と別の実行ファイルにして、ビルドを軽くしてある)
add_executable(mml_misc_tests TestMiscTuning.cpp TestMiscFmVoice.cpp TestMiscVariant.cpp TestMiscDrums.cpp TestMiscNesDc.cpp TestMiscExamples.cpp)
target_link_libraries(mml_misc_tests PRIVATE mitiru_mml::mitiru_mml Catch2::Catch2WithMain)
target_compile_definitions(mml_misc_tests PRIVATE MITIRU_MML_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
	MITIRU_MML_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../examples")
if(WIN32)
	target_link_libraries(mml_misc_tests PRIVATE winmm.lib cabinet.lib)
endif()
catch_discover_tests(mml_misc_tests)

# 現代的な曲の例を WAV (ミックスとステム) に書く道具 (Release でビルドして使う)
add_executable(mml_modern_demo ModernDemo.cpp)
target_link_libraries(mml_modern_demo PRIVATE mitiru_mml::mitiru_mml)

# synth の表現が足す CPU 時間を測る道具 (Release でビルドして使う)
add_executable(mml_synth_bench SynthExprBench.cpp)
target_link_libraries(mml_synth_bench PRIVATE mitiru_mml::mitiru_mml)

# 本物の SF2 で、読み込み時間、メモリ、ベロシティごとの高域の割合を測る道具 (Release でビルドして使う)
add_executable(mml_sampler_measure SamplerMeasure.cpp)
target_link_libraries(mml_sampler_measure PRIVATE mitiru_mml::mitiru_mml)
if(WIN32)
	target_link_libraries(mml_sampler_measure PRIVATE psapi.lib)
endif()

# サンプラーの曲を描く時間を測る道具 (Release でビルドして使う。古いヘッダーとの比べ合いにも使える)
add_executable(mml_sampler_bench SamplerBench.cpp)
target_link_libraries(mml_sampler_bench PRIVATE mitiru_mml::mitiru_mml)
# 畳み込みリバーブの CPU 時間を測る道具 (Release でビルドして使う)
add_executable(mml_reverb_bench ReverbBench.cpp)
target_link_libraries(mml_reverb_bench PRIVATE mitiru_mml::mitiru_mml)
