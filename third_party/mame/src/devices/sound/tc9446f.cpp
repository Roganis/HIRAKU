// license:BSD-3-Clause
// copyright-holders:windyfairy
/*
* Toshiba TC9446F, Audio Digital Processor for Decode of Dolby Digital (AC-3), MPEG2 Audio
*/

#include "emu.h"
#include "tc9446f.h"

// HIRAKU: minimp3's implementation, for its frame finder (mp3d_find_frame, static); its public
// functions renamed so they don't clash with mp3_audio.cpp's copy
#define mp3dec_init tc9446f_mp3dec_init
#define mp3dec_decode_frame tc9446f_mp3dec_decode_frame
#define mp3dec_f32_to_s16 tc9446f_mp3dec_f32_to_s16
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_STDIO
#define MINIMP3_IMPLEMENTATION
#include "minimp3/minimp3.h"

// Trace the MSU firmware's decoded DSP control words, not its MP3 stream.
static const bool hk_msu_audio_trace = getenv("HK_MSU_AUDIO_TRACE") != nullptr;

#define LOG_GENERAL  (1 << 0)
#define VERBOSE      (0)

#include "logmacro.h"

DEFINE_DEVICE_TYPE(TC9446F, tc9446f_device, "tc9446f", "Toshiba TC9446F")

ALLOW_SAVE_TYPE(tc9446f_device::mode_select_t)

tc9446f_device::tc9446f_device(const machine_config &mconfig, const char *tag, device_t *owner, uint32_t clock)
	: device_t(mconfig, TC9446F, tag, owner, clock),
	device_sound_interface(mconfig, *this)
	, cb_mpeg_frame_sync(*this), cb_demand(*this)
	, stream(nullptr), stream_flags(STREAM_SYNCHRONOUS)
	, mp3data_count(0), decoded_frame_count(0), decoded_samples(0), sample_count(0), samples_idx(0)
{
}

void tc9446f_device::device_start()
{
	current_rate = 44100;
	stream = stream_alloc(0, 2, current_rate, stream_flags);

	save_item(NAME(m_mode_select));
	save_item(NAME(m_miack));
	save_item(NAME(m_indata));
	save_item(NAME(m_inbits));
	save_item(NAME(mp3data));
	save_item(NAME(mp3data_count));
}

void tc9446f_device::device_reset()
{
	m_mode_select = SERIAL;
	m_miack = 0;
	m_indata = m_inbits = 0;
	m_cmd_target_addr = -1;
	m_cmd_word_count = -1;
	m_cmd_cur_word = 0;
	mp3data_count = 0;

	mp3_decoder_state = DECODER_STREAM_SEARCHING;
	mp3_offset = mp3_offset_last = 0;

	mp3data_count = 0;

	current_rate = 44100;
	stream->set_sample_rate(current_rate);

	reset_playback();
}

int tc9446f_device::midio_r()
{
	// Serial: Data output
	// I2C: Data output (SDA)
	auto r = 0;
	//LOGMASKED(LOG_GENERAL, "midio_r: %d\n", r);
	return r;
}

int tc9446f_device::miack_r()
{
	// Serial: Acknowledge signal output and out of control detection output
	// I2C: Out of control detection output
	auto r = m_miack;
	m_miack = 0;
	//LOGMASKED(LOG_GENERAL, "miack_r: %d\n", r);
	return r;
}

void tc9446f_device::mimd_w(bool line)
{
	// Mode select input for MCU interface
	m_mode_select = line ? I2C : SERIAL;
	//LOGMASKED(LOG_GENERAL, "mimd_w: %d\n", line);
}

void tc9446f_device::mics_w(bool line)
{
	if (m_mode_select == I2C)
		return;

	m_miack = 0;
	//LOGMASKED(LOG_GENERAL, "mics_w: %d\n", line);
}

float tc9446f_device::gain_to_percentage(int val) {
	//  0 = 0x7f
	//  5 = 0x61
	// 10 = 0x49
	// 15 = 0x34
	// 20 = 0x25
	// 25 = 0x1a
	// 30 = 0x12
	if (val == 0x7f)
		return 0;

	// Not the real calculation because it's not written in public datasheets
	double db = round(20 * log10((127.0 - val) / 127.0));
	return powf(10.0, db / 20.0);
}

void tc9446f_device::midio_w(bool line)
{
	// Serial: Data input
	// I2C: Data input (SDA)
	m_indata = (m_indata << 1) | line;
	//LOGMASKED(LOG_GENERAL, "midio_w: %d | %d %06x\n", line, m_inbits, m_indata);
	m_inbits++;

	if (m_inbits >= 24) {
		if (m_cmd_word_count - m_cmd_cur_word < 0) {
			auto word_count = BIT(m_indata, 0, 4);
			//auto is_read = BIT(m_indata, 4);
			//auto is_soft_reset = BIT(m_indata, 5);
			//auto is_start_program_ram_boot = BIT(m_indata, 6);
			//auto is_incorrect_operation_detection_output = BIT(m_indata, 7);
			auto target_addr = BIT(m_indata, 8, 16);
			//printf("midio: %06x %04x %02x | %d %d %d %d\n", m_indata, target_addr, word_count, is_read, is_soft_reset, is_start_program_ram_boot, is_incorrect_operation_detection_output);

			if (hk_msu_audio_trace)
				fprintf(stderr, "msu audio %.6f %s cmd %04x count %u raw %06x\n",
					machine().time().as_double(), tag(), unsigned(target_addr), unsigned(word_count), unsigned(m_indata));
			m_cmd_target_addr = target_addr;
			m_cmd_word_count = word_count;
			m_cmd_cur_word = 0;
		}
		else {
			if (hk_msu_audio_trace)
				fprintf(stderr, "msu audio %.6f %s data %04x word %u raw %06x\n",
					machine().time().as_double(), tag(), unsigned(m_cmd_target_addr), unsigned(m_cmd_cur_word), unsigned(m_indata));
			if (m_cmd_target_addr == 0x23d1 && m_cmd_cur_word == 0) {
				// Volume write
				auto gain = gain_to_percentage(m_indata);
				//printf("Changing volume to %02x %lf\n", m_indata, gain);

				set_output_gain(0, gain);
				set_output_gain(1, gain);
				m_hk_gain.write(machine().time(), gain);
				m_hk_valid = false;
			}

			m_cmd_cur_word++;
		}

		m_miack = 1;
		m_indata = 0;
		m_inbits = 0;
	}
}

void tc9446f_device::mick_w(bool line)
{
	// Serial: Clock input
	// I2C: Clock input (SCL)
	//LOGMASKED(LOG_GENERAL, "mick_w: %d\n", line);
}

void tc9446f_device::audio_w(uint8_t byte)
{
	if (mp3data_count >= mp3data.size()) {
		std::copy(mp3data.begin() + 1, mp3data.end(), mp3data.begin());
		mp3data_count--;
	}

	mp3data[mp3data_count++] = byte;
	stream_update();
	if (m_hk_end || m_hk_silent)
		m_hk_valid = false;   // HIRAKU: hk_predict() may get further
}

int tc9446f_device::mp3_find_frame(int offset)
{
	auto mp3 = static_cast<const uint8_t*>(&mp3data[offset]);
	int ffb = 0, pfb = 0;
	auto r = mp3d_find_frame(mp3, mp3data_count, &ffb, &pfb);

	if (r == mp3data_count)
		return -1;

	return r;
}

void tc9446f_device::stream_update()
{
	if (mp3_decoder_state == DECODER_STREAM_SEARCHING) {
		cb_demand(0);

		int frame_offset = mp3_find_frame(mp3_offset);

		bool found_frame_header = frame_offset != -1;
		if (found_frame_header) {
			if (frame_offset > 0) {
				std::copy(mp3data.begin() + frame_offset, mp3data.end(), mp3data.begin());
				mp3data_count -= frame_offset;
			}

			mp3_offset = mp3_offset_last = 0;
			mp3_decoder_state = DECODER_STREAM_BUFFER_FILL;
			//printf("Found DECODER_STREAM_BUFFER_FILL @ %d %04x\n", frame_offset, mp3data_count);
		}
		else if (mp3data_count >= mp3data.size()) {
			std::copy(mp3data.begin() + 1, mp3data.end(), mp3data.begin());
			mp3data_count--;
		}
	}
	else if (mp3_decoder_state == DECODER_STREAM_BUFFER_FILL) {
		// Don't start streaming until the buffer has a few more frames
		if (mp3data_count >= mp3data.size()) {
			//printf("Found DECODER_STREAM_BUFFER\n");
			mp3_decoder_state = DECODER_STREAM_BUFFER;
			fill_buffer();
		}
	}

	cb_demand(mp3data_count < mp3data.size());
}

void tc9446f_device::fill_buffer()
{
	cb_mpeg_frame_sync(0);

	if (mp3_decoder_state != DECODER_STREAM_BUFFER) {
		cb_demand(mp3data_count < mp3data.size());
		return;
	}

	memset(&mp3_info, 0, sizeof(mp3dec_frame_info_t));
	sample_count = mp3dec_decode_frame(&mp3_dec, static_cast<const uint8_t*>(&mp3data[0]), mp3data_count, static_cast<mp3d_sample_t*>(&samples[0]), &mp3_info);
	samples_idx = 0;

	if (sample_count == 0) {
		// Frame decode failed
		reset_playback();
		return;
	}

	//printf("Decoded %d samples from %d bytes\n", sample_count, mp3_info.frame_bytes);

	std::copy(mp3data.begin() + mp3_info.frame_bytes, mp3data.end(), mp3data.begin());
	mp3data_count -= mp3_info.frame_bytes;

	decoded_frame_count++;
	cb_mpeg_frame_sync(1);

	if (mp3_info.hz != current_rate) {
		// TODO: How would real hardware handle this?
		current_rate = mp3_info.hz;
		stream->set_sample_rate(current_rate);
	}

	cb_demand(mp3data_count < mp3data.size());
}

void tc9446f_device::append_buffer(sound_stream &stream, int& pos, int scount)
{
	int s1 = scount - pos;
	int bytes_per_sample = mp3_info.channels > 2 ? 2 : mp3_info.channels; // More than 2 channels is unsupported here

	if (s1 > sample_count)
		s1 = sample_count;

	for (int i = 0; i < s1; i++) {
		stream.put_int(0, pos, samples[samples_idx * bytes_per_sample], 32768);
		stream.put_int(1, pos, samples[samples_idx * bytes_per_sample + (bytes_per_sample >> 1)], 32768);

		samples_idx++;
		decoded_samples++;
		pos++;

		if (samples_idx >= sample_count) {
			sample_count = 0;
			return;
		}
	}
}

void tc9446f_device::reset_playback()
{
	m_hk_valid = false; // HIRAKU
	std::fill(mp3data.begin(), mp3data.end(), 0);
	std::fill(samples.begin(), samples.end(), 0);

	mp3data_count = 0;
	sample_count = 0;
	decoded_frame_count = 0;
	decoded_samples = 0;
	samples_idx = 0;

	mp3_decoder_state = DECODER_STREAM_SEARCHING;
	mp3_offset = mp3_offset_last = 0;

	mp3dec_init(&mp3_dec);

	cb_demand(mp3data_count < mp3data.size());
}

// HIRAKU: the samples the next sound_stream_update() will put out first, ahead of it, for the
// host's --fine-sound (runtime/sys573/board.cpp), as mas3507d's: fill_buffer() and
// append_buffer() on copies, leaving the device as it was. Until the decoder streams
// (DECODER_STREAM_BUFFER) the update puts out silence, and so does this; a frame the copy can't
// decode (its data may still be on the way) or one at another rate ends it.
int tc9446f_device::hk_predict(int n, const float *&l, const float *&r)
{
	if (!m_hk_valid) {
		m_hk_valid = true;
		m_hk_end = m_hk_silent = false;
		m_hk_out[0].clear();
		m_hk_out[1].clear();
		m_hk_data = mp3data;
		m_hk_data_count = mp3data_count;
		m_hk_dec = mp3_dec;
		m_hk_info = mp3_info;
		m_hk_samples = samples;
		m_hk_sample_count = sample_count;
		m_hk_samples_idx = samples_idx;
	}

	const size_t from = m_hk_out[0].size();
	while (int(m_hk_out[0].size()) < n && !m_hk_end) {
		if (m_hk_sample_count == 0) {
			if (mp3_decoder_state != DECODER_STREAM_BUFFER) {
				m_hk_silent = true;
				m_hk_out[0].resize(n, 0.0f);
				m_hk_out[1].resize(n, 0.0f);
				break;
			}
			memset(&m_hk_info, 0, sizeof(mp3dec_frame_info_t));
			m_hk_sample_count = mp3dec_decode_frame(&m_hk_dec, &m_hk_data[0], m_hk_data_count, &m_hk_samples[0], &m_hk_info);
			m_hk_samples_idx = 0;
			if (m_hk_sample_count == 0 || uint32_t(m_hk_info.hz) != current_rate) {
				m_hk_end = true;
				break;
			}
			std::copy(m_hk_data.begin() + m_hk_info.frame_bytes, m_hk_data.end(), m_hk_data.begin());
			m_hk_data_count -= m_hk_info.frame_bytes;
		}

		const int bytes_per_sample = m_hk_info.channels > 2 ? 2 : m_hk_info.channels;
		while (m_hk_sample_count > 0 && int(m_hk_out[0].size()) < n) {
			m_hk_out[0].push_back(float(double(s32(m_hk_samples[m_hk_samples_idx * bytes_per_sample])) / 32768));
			m_hk_out[1].push_back(float(double(s32(m_hk_samples[m_hk_samples_idx * bytes_per_sample + (bytes_per_sample >> 1)])) / 32768));
			if (++m_hk_samples_idx >= m_hk_sample_count)
				m_hk_sample_count = 0;
		}
	}
	m_hk_gain.apply(m_hk_out[0].data(), m_hk_out[1].data(), from,
		m_hk_out[0].size(), stream->start_index(),
		[this](attotime when) { return stream->index_at(when); }, false);
	l = m_hk_out[0].data();
	r = m_hk_out[1].data();
	return int(std::min<size_t>(n, m_hk_out[0].size()));
}

void tc9446f_device::sound_stream_update(sound_stream &stream)
{
	m_hk_valid = false; // HIRAKU
	int csamples = stream.samples();
	int pos = 0;

	// (the samples not filled stay 0: the stream's buffer starts zeroed)
	while (pos < csamples) {
		if (sample_count == 0)
			fill_buffer();

		if (sample_count <= 0)
			break;

		append_buffer(stream, pos, csamples);
	}

	m_hk_gain.apply(stream.m_buf[0].data(), stream.m_buf[1].data(), 0,
		static_cast<size_t>(csamples), stream.start_index(),
		[&stream](attotime when) { return stream.index_at(when); }, true);
}
