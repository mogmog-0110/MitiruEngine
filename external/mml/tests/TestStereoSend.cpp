/// @file TestStereoSend.cpp
/// @brief ステレオのリバーブとディレイ (#reverb、#delay) の検査。左右の相関、型の違い、hpf、プリディレイ、ピンポン、既定の出力が変わらないこと、ストリーミングとの一致

#include <catch2/catch_test_macros.hpp>

#include "Analysis.hpp"
#include "StreamTestUtil.hpp"

#include <mitiru_mml/MitiruMML.hpp>

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

using namespace mitiru_mml;
using namespace mitiru_mml_test;

namespace
{

// 生のミックス式を確かめるため、リミッター、マスターゲイン、幅、ディザを使わない
const char* const HEAD = "#tempo 120\n#limiter off\n#master gain=0 width=1\n#dither off\n#tail 2.5\n";

std::string sendSong(const std::string& directives, const std::string& send, const std::string& voice = "pad", const std::string& mml = "O4 L8 C E G")
{
	return std::string(HEAD) + directives + "#track a chip=synth voice=" + voice + " group=g " + send + "\n" + mml + "\n";
}

ModernSong::Result renderText(const std::string& text)
{
	auto parsed = ModernSongScript::parse(text);
	INFO(text);
	REQUIRE(parsed.ok());
	return parsed.song.render();
}

const StereoBuffer& stemNamed(const ModernSong::Result& result, const std::string& name)
{
	for (const auto& stem : result.stems)
	{
		if (stem.name == name)
		{
			return stem.audio;
		}
	}
	FAIL("no stem " << name);
	return result.mix;
}

double energy(const StereoBuffer& b, std::size_t from, std::size_t to)
{
	double sum = 0.0;
	to = std::min(to, b.frames());
	for (std::size_t i = from; i < to; ++i)
	{
		sum += static_cast<double>(b.samples[i * 2]) * b.samples[i * 2] + static_cast<double>(b.samples[i * 2 + 1]) * b.samples[i * 2 + 1];
	}
	return sum;
}

std::vector<float> impulseResponse(const StereoReverbSettings& settings, std::size_t frames, std::vector<float>* right)
{
	StereoReverb::Stream stream(settings, 44100);
	std::vector<float> left(frames);
	right->assign(frames, 0.0f);
	for (std::size_t i = 0; i < frames; ++i)
	{
		stream.process(i == 0 ? 1.0f : 0.0f, left[i], (*right)[i]);
	}
	return left;
}

} // namespace

TEST_CASE("A song without #reverb or #delay keeps the mono returns", "[send][stereo][modern]")
{
	const ModernSong::Result plain = renderText(sendSong("", "send=reverb:60,delay:40"));
	const StereoBuffer& wet = stemNamed(plain, "send_reverb");
	for (std::size_t i = 0; i < wet.frames(); ++i)
	{
		REQUIRE(wet.samples[i * 2] == wet.samples[i * 2 + 1]);
	}
	CHECK(stereoCorrelation(wet, 0, wet.frames()) > 0.999999);

	// stereo=off は従来のモノラルの部品に room、damp、wet を渡すだけで、既定の値なら 1 ビットも変わらない
	const ModernSong::Result off = renderText(sendSong("#reverb stereo=off\n#delay stereo=off\n", "send=reverb:60,delay:40"));
	CHECK(sameBits(off.mix.samples, plain.mix.samples));
}

TEST_CASE("Stereo reverb return has a left and right that differ", "[send][stereo][modern]")
{
	const ModernSong::Result mono = renderText(sendSong("", "send=reverb:80"));
	const ModernSong::Result stereo = renderText(sendSong("#reverb type=hall\n", "send=reverb:80"));
	const StereoBuffer& monoWet = stemNamed(mono, "send_reverb");
	const StereoBuffer& wet = stemNamed(stereo, "send_reverb");
	REQUIRE(wet.frames() == stereo.mix.frames());

	const std::size_t from = 44100 / 2;
	const std::size_t count = 44100 * 2;
	const double monoCorr = stereoCorrelation(monoWet, from, count);
	const double corr = stereoCorrelation(wet, from, count);
	INFO("correlation " << corr);
	CHECK(monoCorr > 0.999);
	CHECK(corr < 0.5);
	CHECK(energy(wet, 0, wet.frames()) > 0.0);

	// 戻りのステムの和がそのままミックスになる (ドライのステムとの和)
	const StereoBuffer& dry = stemNamed(stereo, "g");
	for (std::size_t i = 0; i < stereo.mix.samples.size(); ++i)
	{
		REQUIRE(stereo.mix.samples[i] == dry.samples[i] + wet.samples[i]);
	}
}

TEST_CASE("Stereo reverb impulse response is as loud as the mono reverb", "[send][stereo][modern]")
{
	const std::size_t frames = 44100 * 3;
	std::vector<float> right;
	const std::vector<float> left = impulseResponse(StereoReverbSettings::preset(ReverbType::Room), frames, &right);

	Reverb legacy;
	legacy.setRoomSize(0.55f).setDamping(0.5f).setWet(0.28f);
	Reverb::Stream mono(legacy, 44100);
	std::vector<float> reference(frames);
	for (std::size_t i = 0; i < frames; ++i)
	{
		reference[i] = mono.wet(i == 0 ? 1.0f : 0.0f);
	}
	const double stereoDb = toDb(std::sqrt(0.5 * (rmsOf(left, 0, frames) * rmsOf(left, 0, frames) + rmsOf(right, 0, frames) * rmsOf(right, 0, frames))));
	const double monoDb = toDb(rmsOf(reference, 0, frames));
	INFO("stereo " << stereoDb << " dB, mono " << monoDb << " dB");
	CHECK(std::fabs(stereoDb - monoDb) < 3.0);
}

TEST_CASE("Reverb types differ in how long they ring", "[send][stereo][modern]")
{
	const std::size_t frames = 44100 * 4;
	std::vector<float> r1;
	std::vector<float> r2;
	std::vector<float> r3;
	const auto room = impulseResponse(StereoReverbSettings::preset(ReverbType::Room), frames, &r1);
	const auto hall = impulseResponse(StereoReverbSettings::preset(ReverbType::Hall), frames, &r2);
	const auto plate = impulseResponse(StereoReverbSettings::preset(ReverbType::Plate), frames, &r3);
	// 1.5 秒以降の残りを、最初の 0.5 秒との比 (dB) で比べる
	const auto tailDb = [&](const std::vector<float>& x)
	{
		return rmsDbOf(x, 44100 * 3 / 2, 44100) - rmsDbOf(x, 0, 44100 / 2);
	};
	INFO("room " << tailDb(room) << " plate " << tailDb(plate) << " hall " << tailDb(hall));
	CHECK(tailDb(hall) > tailDb(plate));
	CHECK(tailDb(plate) > tailDb(room));

	// 型ごとに、左右で長さの違う線を使う
	for (const auto* pair : {&r1, &r2, &r3})
	{
		CHECK(pair->size() == frames);
	}
}

TEST_CASE("Reverb width, predelay and hpf shape the return", "[send][stereo][modern]")
{
	// width=0 は左右が同じ
	const ModernSong::Result narrow = renderText(sendSong("#reverb type=plate width=0\n", "send=reverb:80"));
	const StereoBuffer& narrowWet = stemNamed(narrow, "send_reverb");
	for (std::size_t i = 0; i < narrowWet.frames(); ++i)
	{
		REQUIRE(std::fabs(narrowWet.samples[i * 2] - narrowWet.samples[i * 2 + 1]) <= 1.0e-6f * (1.0f + std::fabs(narrowWet.samples[i * 2])));
	}

	// プリディレイの分、戻りの立ち上がりが遅れる
	const ModernSong::Result early = renderText(sendSong("#reverb type=room predelay=0 hpf=0\n", "send=reverb:80"));
	const ModernSong::Result late = renderText(sendSong("#reverb type=room predelay=80 hpf=0\n", "send=reverb:80"));
	const std::size_t onsetEarly = firstAbove(channelOf(stemNamed(early, "send_reverb"), 0), 1.0e-6);
	const std::size_t onsetLate = firstAbove(channelOf(stemNamed(late, "send_reverb"), 0), 1.0e-6);
	INFO("onset " << onsetEarly << " and " << onsetLate);
	REQUIRE(onsetEarly != static_cast<std::size_t>(-1));
	CHECK(onsetLate >= onsetEarly + static_cast<std::size_t>(80 * 44.1 * 0.95));

	// 低い音の送りは、hpf を上げると戻りが減る
	const std::string bass = "O1 L2 C C";
	const ModernSong::Result open = renderText(sendSong("#reverb type=hall hpf=0\n", "send=reverb:80", "saw-bass", bass));
	const ModernSong::Result cut = renderText(sendSong("#reverb type=hall hpf=400\n", "send=reverb:80", "saw-bass", bass));
	const double openE = energy(stemNamed(open, "send_reverb"), 0, 44100 * 6);
	const double cutE = energy(stemNamed(cut, "send_reverb"), 0, 44100 * 6);
	INFO("energy " << openE << " vs " << cutE);
	CHECK(cutE < 0.5 * openE);
	// 送りだけが変わり、ドライのステムは同じ
	CHECK(sameBits(stemNamed(open, "g").samples, stemNamed(cut, "g").samples));
}

TEST_CASE("Delay ping-pong alternates between the channels", "[send][stereo][modern]")
{
	StereoDelaySettings s;
	s.timeMs = 100.0f;
	s.feedback = 0.5f;
	s.damp = 0.0f;
	s.wet = 1.0f;
	s.pingPong = true;
	StereoDelay::Stream ping(s, 44100);
	s.pingPong = false;
	StereoDelay::Stream plain(s, 44100);

	const std::size_t t = 4410;
	std::vector<float> pl(t * 4 + 1), pr(t * 4 + 1), ml(t * 4 + 1), mr(t * 4 + 1);
	for (std::size_t i = 0; i < pl.size(); ++i)
	{
		const float x = (i == 0) ? 1.0f : 0.0f;
		ping.process(x, pl[i], pr[i]);
		plain.process(x, ml[i], mr[i]);
	}
	// ピンポン: 最初の反復は左、次は右、その次は左で、帰還の量ずつ小さくなる
	CHECK(pl[t] == 1.0f);
	CHECK(pr[t] == 0.0f);
	CHECK(pl[2 * t] == 0.0f);
	CHECK(pr[2 * t] == 0.5f);
	CHECK(pl[3 * t] == 0.25f);
	CHECK(pr[3 * t] == 0.0f);
	// ピンポンでないときは左右が同じ
	CHECK(ml[t] == 1.0f);
	CHECK(mr[t] == 1.0f);
	CHECK(ml[2 * t] == 0.5f);
	CHECK(mr[2 * t] == 0.5f);
}

TEST_CASE("Delay damping and hpf change the echo", "[send][stereo][modern]")
{
	const auto run = [](StereoDelaySettings s, const std::vector<float>& input)
	{
		StereoDelay::Stream stream(s, 44100);
		std::vector<float> out(input.size());
		float unused = 0.0f;
		for (std::size_t i = 0; i < input.size(); ++i)
		{
			stream.process(input[i], out[i], unused);
		}
		return out;
	};
	StereoDelaySettings base;
	base.timeMs = 50.0f;
	base.feedback = 0.8f;
	base.damp = 0.0f;
	base.wet = 1.0f;

	// 高い音は、damp を上げると反復を重ねるごとに減る
	std::vector<float> burst(44100, 0.0f);
	for (std::size_t i = 0; i < 2000; ++i)
	{
		burst[i] = static_cast<float>(std::sin(TWO_PI * 8000.0 * static_cast<double>(i) / 44100.0));
	}
	StereoDelaySettings damped = base;
	damped.damp = 0.7f;
	const auto bright = run(base, burst);
	const auto dull = run(damped, burst);
	CHECK(rmsOf(dull, 44100 / 4, 44100 / 4) < 0.5 * rmsOf(bright, 44100 / 4, 44100 / 4));

	// 直流 (とても低い音) は hpf で落ちる
	std::vector<float> dc(44100, 0.5f);
	StereoDelaySettings high = base;
	high.hpfHz = 200.0f;
	high.feedback = 0.0f;
	const auto filtered = run(high, dc);
	high.hpfHz = 0.0f;
	const auto raw = run(high, dc);
	CHECK(std::fabs(filtered.back()) < 0.01f);
	CHECK(std::fabs(raw.back() - 0.5f) < 1.0e-6f);
}

TEST_CASE("Delay beats follow the song tempo", "[send][stereo][modern]")
{
	const StereoDelaySettings s = [] { StereoDelaySettings d; d.beats = 0.75f; return d; }();
	CHECK(s.resolved(120).timeMs == 375.0f);
	CHECK(s.resolved(60).timeMs == 750.0f);
	CHECK(s.resolved(120).beats == 0.0f);

	const ModernSong::Result ping = renderText(sendSong("#delay beats=0.75 pingpong=on feedback=0.5 wet=0.5\n", "send=delay:100", "pluck", "O4 L16 C R2."));
	const StereoBuffer& wet = stemNamed(ping, "send_delay");
	// 最初の反復は、発音から 375 ミリ秒 (テンポ 120 の 3/4 拍) あたりで、左に出る
	const std::size_t first = firstAbove(channelOf(wet, 0), 1.0e-4);
	INFO("first echo at " << first);
	CHECK(first >= static_cast<std::size_t>(0.375 * 44100));
	CHECK(first < static_cast<std::size_t>(0.40 * 44100));
	CHECK(stereoCorrelation(wet, 0, wet.frames()) < 0.5);
}

TEST_CASE("Directive parser reports bad reverb and delay values", "[send][stereo][modern]")
{
	const auto errors = [](const std::string& text)
	{
		return ModernSongScript::parse(text).errors;
	};
	CHECK(errors("#reverb type=cave\n").size() == 1);
	CHECK(errors("#reverb room=3\n").size() == 1);
	CHECK(errors("#reverb hpf=abc\n").size() == 1);
	CHECK(errors("#reverb stereo=off type=hall\n").size() == 1);
	CHECK(errors("#reverb stereo=maybe\n").size() == 1);
	CHECK(errors("#delay time=0\n").size() == 1);
	CHECK(errors("#delay pingpong=sometimes\n").size() == 1);
	CHECK(errors("#delay stereo=off pingpong=on\n").size() == 1);
	CHECK(errors("#reverb type=plate room=0.8 damp=0.3 predelay=12 hpf=200 wet=0.3 width=0.8\n").empty());
	CHECK(errors("#delay time=300 feedback=0.4 damp=0.2 hpf=100 wet=0.2 pingpong=on\n").empty());
	CHECK(errors("#delay feedback=1.01\n").size() == 1);
	CHECK(errors("#delay feedback=40\n").size() == 1);

	auto parsed = ModernSongScript::parse("#reverb type=hall room=0.8\n#delay time=300 feedback=0.4\n");
	REQUIRE(parsed.ok());
	REQUIRE(parsed.song.options().stereoReverb.has_value());
	CHECK(parsed.song.options().stereoReverb->type == ReverbType::Hall);
	CHECK(parsed.song.options().stereoReverb->room == 0.8f);
	CHECK(parsed.song.options().stereoReverb->predelayMs == 25.0f);
	REQUIRE(parsed.song.options().stereoDelay.has_value());
	CHECK(parsed.song.options().stereoDelay->feedback == 0.4f);

	auto off = ModernSongScript::parse("#reverb type=hall\n#reverb off\n");
	CHECK_FALSE(off.song.options().stereoReverb.has_value());

	// stereo=off で変えたモノラルの設定も、off で書く前に戻る
	const std::string track = "#track a chip=synth voice=pad group=g send=reverb:60,delay:40\nO4 L8 C E G\n";
	const ModernSong::Result plain = renderText(std::string(HEAD) + track);
	const ModernSong::Result restored = renderText(std::string(HEAD)
		+ "#reverb stereo=off room=0.9 wet=0.5\n#delay stereo=off time=100 feedback=0.8\n#reverb off\n#delay off\n" + track);
	CHECK(sameBits(restored.mix.samples, plain.mix.samples));
}

TEST_CASE("Stereo sends match the streaming output for any chunk size", "[send][stereo][stream][modern]")
{
	const std::string text = std::string(
		"#tempo 140\n#loop 2\n#limiter ceiling=-6\n#master gain=3 width=1.2\n#tail 0.6\n"
		"#reverb type=hall predelay=15 hpf=150 width=0.9\n#delay beats=0.5 pingpong=on damp=0.3 hpf=100 feedback=0.5\n"
		"#track a chip=synth voice=pad group=g send=reverb:60,delay:30\nO4 L8 C E G >C<\n"
		"#track b chip=synth voice=saw-bass group=g send=delay:20\nO2 L4 [C G]2\n"
		"#track c chip=opm voice=lead group=h send=reverb:40\nO5 L8 E G A B\n");
	auto parsed = ModernSongScript::parse(text);
	REQUIRE(parsed.ok());
	const ModernSong::Result batch = parsed.song.render();
	REQUIRE(batch.mix.frames() > 44100);
	CHECK(stereoCorrelation(stemNamed(batch, "send_reverb"), 0, batch.mix.frames()) < 0.8);

	for (const ChunkPlan& plan : {fixedChunk(1), fixedChunk(512), fixedChunk(1000), randomChunks(7, 700), fixedChunk(WHOLE_SONG)})
	{
		ModernSongStream stream(parsed.song);
		REQUIRE(sameBits(drain(stream, plan), batch.mix.samples));
	}
}
