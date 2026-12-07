#pragma once

/// @file Av1WebmWriter.hpp
/// @brief RGBA の画像を 1 枚ずつ SVT-AV1 で AV1 にし、libwebm の mkvmuxer で WebM (映像だけ) に書く
/// @details 色は BT.709 の studio range の YUV 4:2:0 (8 bit) にして、WebM と AV1 の両方に同じ色の情報を書く。
///          WebM の音は Opus か Vorbis しか入らず、そのどちらの encoder も持っていないので音は書かない。
///          Matroska の AV1 の決まりどおり、CodecPrivate に av1C (4 byte の頭 + sequence header の OBU) を置き、
///          各フレームの頭の temporal delimiter の OBU は外す。

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <EbSvtAv1Enc.h>
#include <mkvmuxer/mkvmuxer.h>
#include <mkvmuxer/mkvwriter.h>

namespace mitiru::av1
{

struct Av1WebmOptions
{
	std::uint32_t width = 0;    ///< 偶数
	std::uint32_t height = 0;   ///< 偶数
	std::uint32_t fps = 60;
	std::uint32_t crf = 35;     ///< 0..63。小さいほど綺麗で大きい
	int preset = 10;            ///< SVT-AV1 の enc_mode。0 が一番遅く綺麗、13 が一番速い
};

namespace detail
{

/// 8 bit の RGB を BT.709 の studio range の Y / Cb / Cr にする。重みは BT.709 の Kr = 0.2126、Kb = 0.0722
inline void rgbaToI420(const std::uint8_t* rgba, std::uint32_t w, std::uint32_t h, std::uint8_t* y, std::uint8_t* u,
                       std::uint8_t* v)
{
	const auto luma = [](float r, float g, float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; };
	for (std::uint32_t i = 0; i < w * h; ++i)
	{
		const float l = luma(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]) / 255.0f;
		y[i] = static_cast<std::uint8_t>(16.0f + 219.0f * l + 0.5f);
	}
	for (std::uint32_t cy = 0; cy < h / 2; ++cy)
	{
		for (std::uint32_t cx = 0; cx < w / 2; ++cx)
		{
			float r = 0.0f, g = 0.0f, b = 0.0f;
			for (std::uint32_t k = 0; k < 4; ++k)
			{
				const std::size_t p = (static_cast<std::size_t>(cy * 2 + k / 2) * w + cx * 2 + k % 2) * 4;
				r += rgba[p];
				g += rgba[p + 1];
				b += rgba[p + 2];
			}
			r /= 4.0f * 255.0f;
			g /= 4.0f * 255.0f;
			b /= 4.0f * 255.0f;
			const float l = luma(r, g, b);
			u[cy * (w / 2) + cx] = static_cast<std::uint8_t>(128.0f + 224.0f * (b - l) / 1.8556f + 0.5f);
			v[cy * (w / 2) + cx] = static_cast<std::uint8_t>(128.0f + 224.0f * (r - l) / 1.5748f + 0.5f);
		}
	}
}

/// sequence header の OBU から av1C の profile / level / tier を読む。読めない形 (timing info あり) なら level 31 (指定なし)
struct SeqLevel
{
	std::uint8_t profile = 0;
	std::uint8_t level = 31;
	std::uint8_t tier = 0;
};

class BitReader
{
public:
	BitReader(const std::uint8_t* data, std::size_t size) : m_data(data), m_size(size) {}
	std::uint32_t bits(int n)
	{
		std::uint32_t v = 0;
		for (int i = 0; i < n; ++i)
		{
			const std::size_t byte = m_pos / 8;
			const std::uint32_t bit = (byte < m_size) ? ((m_data[byte] >> (7 - m_pos % 8)) & 1u) : 0u;
			v = (v << 1) | bit;
			++m_pos;
		}
		return v;
	}

private:
	const std::uint8_t* m_data;
	std::size_t m_size;
	std::size_t m_pos = 0;
};

[[nodiscard]] inline SeqLevel readSequenceLevel(const std::uint8_t* obu, std::size_t size)
{
	SeqLevel out;
	// OBU の頭 1 byte (+ extension 1 byte) と、leb128 の長さを飛ばす
	if (size < 2 || ((obu[0] >> 3) & 0xF) != 1) { return out; }
	std::size_t pos = (obu[0] & 0x4) ? 2 : 1;
	if (obu[0] & 0x2)
	{
		while (pos < size && (obu[pos] & 0x80)) { ++pos; }
		++pos;
	}
	if (pos >= size) { return out; }
	BitReader r(obu + pos, size - pos);
	out.profile = static_cast<std::uint8_t>(r.bits(3));
	(void)r.bits(1);   // still_picture
	if (r.bits(1) != 0) { out.level = static_cast<std::uint8_t>(r.bits(5)); return out; }
	if (r.bits(1) != 0) { return out; }   // timing_info_present: 長い形なので読まない
	(void)r.bits(1);   // initial_display_delay_present
	(void)r.bits(5);   // operating_points_cnt_minus_1
	(void)r.bits(12);  // operating_point_idc
	out.level = static_cast<std::uint8_t>(r.bits(5));
	if (out.level > 7) { out.tier = static_cast<std::uint8_t>(r.bits(1)); }
	return out;
}

} // namespace detail

class Av1WebmWriter
{
public:
	Av1WebmWriter() = default;
	~Av1WebmWriter() { closeEncoder(); }
	Av1WebmWriter(const Av1WebmWriter&) = delete;
	Av1WebmWriter& operator=(const Av1WebmWriter&) = delete;

	[[nodiscard]] bool open(const std::string& path, const Av1WebmOptions& opt, std::string& error)
	{
		if (opt.width == 0 || opt.height == 0 || opt.width % 2 != 0 || opt.height % 2 != 0 || opt.fps == 0 || opt.crf > 63)
		{
			error = "幅と高さは 0 より大きい偶数、fps は 1 以上、crf は 0 から 63 にしてください";
			return false;
		}
		m_opt = opt;
		if (!openEncoder(error) || !openMuxer(path, error)) { return false; }
		const std::size_t pixels = static_cast<std::size_t>(opt.width) * opt.height;
		m_yuv.assign(pixels + pixels / 2, 0);
		return true;
	}

	/// @param rgba 幅 × 高さ × 4 byte の RGBA
	[[nodiscard]] bool addFrame(const std::uint8_t* rgba, std::string& error)
	{
		const std::size_t pixels = static_cast<std::size_t>(m_opt.width) * m_opt.height;
		std::uint8_t* y = m_yuv.data();
		detail::rgbaToI420(rgba, m_opt.width, m_opt.height, y, y + pixels, y + pixels + pixels / 4);
		EbSvtIOFormat io{};
		io.luma = y;
		io.cb = y + pixels;
		io.cr = y + pixels + pixels / 4;
		io.y_stride = m_opt.width;
		io.cb_stride = m_opt.width / 2;
		io.cr_stride = m_opt.width / 2;
		EbBufferHeaderType in{};
		in.size = sizeof(EbBufferHeaderType);
		in.p_buffer = reinterpret_cast<std::uint8_t*>(&io);
		in.n_filled_len = static_cast<std::uint32_t>(m_yuv.size());
		in.pts = static_cast<std::int64_t>(m_sent++);
		in.pic_type = EB_AV1_INVALID_PICTURE;
		if (svt_av1_enc_send_picture(m_handle, &in) != EB_ErrorNone) { error = "SVT-AV1 が画像を受け取りませんでした"; return false; }
		return drain(false, error);
	}

	/// @brief 残りを吐き出して WebM を閉じる
	[[nodiscard]] bool finish(std::string& error)
	{
		EbBufferHeaderType eos{};
		eos.size = sizeof(EbBufferHeaderType);
		eos.flags = EB_BUFFERFLAG_EOS;
		if (svt_av1_enc_send_picture(m_handle, &eos) != EB_ErrorNone) { error = "SVT-AV1 に終わりを渡せませんでした"; return false; }
		if (!drain(true, error)) { return false; }
		closeEncoder();
		if (!m_segment->Finalize()) { error = "WebM を閉じられませんでした"; return false; }
		m_writer.Close();
		return true;
	}

	[[nodiscard]] std::uint64_t framesWritten() const noexcept { return m_written; }

private:
	[[nodiscard]] bool openEncoder(std::string& error)
	{
		EbSvtAv1EncConfiguration cfg{};
		if (svt_av1_enc_init_handle(&m_handle, &cfg) != EB_ErrorNone) { error = "SVT-AV1 を初期化できません"; return false; }
		cfg.enc_mode = static_cast<std::int8_t>(m_opt.preset);
		cfg.source_width = m_opt.width;
		cfg.source_height = m_opt.height;
		cfg.frame_rate_numerator = m_opt.fps;
		cfg.frame_rate_denominator = 1;
		cfg.encoder_bit_depth = 8;
		cfg.rate_control_mode = 0;   // CRF (SVT_AV1_RC_MODE_CQP_OR_CRF)
		cfg.qp = m_opt.crf;
		cfg.color_primaries = EB_CICP_CP_BT_709;
		cfg.transfer_characteristics = EB_CICP_TC_BT_709;
		cfg.matrix_coefficients = EB_CICP_MC_BT_709;
		cfg.color_range = EB_CR_STUDIO_RANGE;
		if (svt_av1_enc_set_parameter(m_handle, &cfg) != EB_ErrorNone || svt_av1_enc_init(m_handle) != EB_ErrorNone)
		{
			error = "SVT-AV1 がこの設定を受け付けません (幅と高さ、preset、crf を見直してください)";
			return false;
		}
		m_open = true;
		return true;
	}

	[[nodiscard]] bool openMuxer(const std::string& path, std::string& error)
	{
		if (!m_writer.Open(path.c_str())) { error = "書けません: " + path; return false; }
		m_segment = std::make_unique<mkvmuxer::Segment>();
		if (!m_segment->Init(&m_writer)) { error = "WebM を始められません"; return false; }
		m_segment->set_mode(mkvmuxer::Segment::kFile);
		m_segment->OutputCues(true);
		m_segment->GetSegmentInfo()->set_writing_app("mitiru_av1");
		m_segment->GetSegmentInfo()->set_muxing_app("mitiru_av1");
		m_track = m_segment->AddVideoTrack(static_cast<int>(m_opt.width), static_cast<int>(m_opt.height), 0);
		auto* video = static_cast<mkvmuxer::VideoTrack*>(m_segment->GetTrackByNumber(m_track));
		if (video == nullptr) { error = "WebM に映像の track を作れません"; return false; }
		video->set_codec_id(mkvmuxer::Tracks::kAv1CodecId);
		video->set_frame_rate(static_cast<double>(m_opt.fps));
		mkvmuxer::Colour colour;
		colour.set_matrix_coefficients(mkvmuxer::Colour::kBt709);
		colour.set_range(mkvmuxer::Colour::kBroadcastRange);
		colour.set_transfer_characteristics(mkvmuxer::Colour::kIturBt709Tc);
		colour.set_primaries(mkvmuxer::Colour::kIturBt709P);
		video->SetColour(colour);
		return setCodecPrivate(*video, error);
	}

	[[nodiscard]] bool setCodecPrivate(mkvmuxer::VideoTrack& video, std::string& error)
	{
		EbBufferHeaderType* header = nullptr;
		if (svt_av1_enc_stream_header(m_handle, &header) != EB_ErrorNone || header == nullptr)
		{
			error = "SVT-AV1 から sequence header を取れません";
			return false;
		}
		const detail::SeqLevel level = detail::readSequenceLevel(header->p_buffer, header->n_filled_len);
		std::vector<std::uint8_t> av1c = { 0x81, static_cast<std::uint8_t>((level.profile << 5) | level.level),
		                                   static_cast<std::uint8_t>((level.tier << 7) | 0x0C), 0x00 };
		av1c.insert(av1c.end(), header->p_buffer, header->p_buffer + header->n_filled_len);
		svt_av1_enc_stream_header_release(header);
		if (!video.SetCodecPrivate(av1c.data(), av1c.size())) { error = "WebM に av1C を書けません"; return false; }
		return true;
	}

	[[nodiscard]] bool drain(bool done, std::string& error)
	{
		for (;;)
		{
			EbBufferHeaderType* pkt = nullptr;
			const EbErrorType r = svt_av1_enc_get_packet(m_handle, &pkt, done ? 1 : 0);
			if (r == EB_NoErrorEmptyQueue) { return true; }
			if (r != EB_ErrorNone || pkt == nullptr) { error = "SVT-AV1 の書き出しに失敗しました"; return false; }
			const bool eos = (pkt->flags & EB_BUFFERFLAG_EOS) != 0;
			const bool ok = writePacket(*pkt);
			svt_av1_enc_release_out_buffer(&pkt);
			if (!ok) { error = "WebM にフレームを書けません"; return false; }
			if (eos) { return true; }
		}
	}

	[[nodiscard]] bool writePacket(const EbBufferHeaderType& pkt)
	{
		if (pkt.n_filled_len == 0) { return true; }
		const std::uint8_t* data = pkt.p_buffer;
		std::size_t size = pkt.n_filled_len;
		// temporal delimiter (OBU の種類 2、長さ 0) は Matroska では書かない
		if (size >= 2 && data[0] == 0x12 && data[1] == 0x00)
		{
			data += 2;
			size -= 2;
		}
		const bool key = pkt.pic_type == EB_AV1_KEY_PICTURE || pkt.pic_type == EB_AV1_INTRA_ONLY_PICTURE;
		const std::uint64_t nanos = static_cast<std::uint64_t>(pkt.pts) * 1000000000ull / m_opt.fps;
		if (!m_segment->AddFrame(data, size, m_track, nanos, key)) { return false; }
		++m_written;
		return true;
	}

	void closeEncoder()
	{
		if (m_handle == nullptr) { return; }
		if (m_open) { (void)svt_av1_enc_deinit(m_handle); }
		(void)svt_av1_enc_deinit_handle(m_handle);
		m_handle = nullptr;
		m_open = false;
	}

	Av1WebmOptions m_opt;
	EbComponentType* m_handle = nullptr;
	bool m_open = false;
	mkvmuxer::MkvWriter m_writer;
	std::unique_ptr<mkvmuxer::Segment> m_segment;
	std::uint64_t m_track = 0;
	std::vector<std::uint8_t> m_yuv;
	std::uint64_t m_sent = 0;
	std::uint64_t m_written = 0;
};

} // namespace mitiru::av1
