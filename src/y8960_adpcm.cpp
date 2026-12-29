//
// y8960_adpcm.cpp
//
// RTL の動作のうち、Y8950 の ADPCM と違う所や分かりにくい所:
//   - 07h: START と MEMORY DATA でサンプルメモリから鳴らす。MEMORY DATA が
//     無い START は、CPU が 0Fh に書いたバイトを鳴らし、終わりの番地も EOS も無い
//   - 08h: 開始と終了の番地は常に 4 バイト単位。64K は番地を 16bit に切る。
//     ROM の間は、サンプルメモリは読むと 0 になり、書き込みは捨てられる
//   - 鳴っている間の START は、デコーダを消さずに先頭から鳴らし直す。その前に、
//     元の位置からもう1ニブルだけ取る
//   - 1 回きりの再生が終わると START、REC、MEMORY DATA、REPEAT、SP-OFF が落ちる
//   - デコーダは 16bit で飽和する。出力は、直前の2値を DELTA-N の累算器で
//     直線補間し、12h の音量を掛け、低域通過フィルタを通したもの
//
// 再現していないもの: SRAM の待ち時間 (BUF_RDY はアクセスの直後に 1 へ戻る)、
// 数サンプルのパイプラインの遅れ。
//
#include "y8960_adpcm.h"
#include <algorithm>
#include <utility>

namespace ymfm {

namespace {

constexpr int32_t STEP_MIN = 127;
constexpr int32_t STEP_MAX = 24576;

// 25タップ、直線位相、Kaiser 窓 (beta 5)、遮断 5.5kHz (サンプリングはクロック / 72)。
// 窓を掛けた sinc を Q15 に丸め、合計が 32768 になるよう中央で帳尻を合わせてある。
// 残りの12タップは対称
constexpr int32_t LPF_COEF[13] = {
	28, 78, 96, -7, -283, -645, -825, -458, 716, 2632, 4830, 6591, 7262,
};

} // namespace

void y8960_adpcm::reset()
{
	m_start = m_rec = m_memory_data = m_repeat = m_sp_off = false;
	m_rom = m_ram64k = false;
	m_start_reg = m_stop_reg = m_delta_n = 0;
	m_volume = 255;
	m_data = 0;

	m_eos = false;
	m_buf_rdy = true;
	m_pcm_bsy = false;

	m_mem_ptr = 0;
	m_read_delay = 0;

	m_accum = 0;
	m_advance = true;
	m_active = false;
	m_restart = false;
	m_decoder_cleared = true;
	m_end_latched = false;
	m_position = 0;
	m_cpu_byte = 0;

	clear_decoder();
	m_prev_value = 0;

	m_lpf.fill(0);
	m_lpf_pos = 0;
}

uint8_t y8960_adpcm::read_memory(uint32_t address) const
{
	for (region const &r : m_regions)
		if (address >= r.base && address - r.base < r.size)
			return r.data[address - r.base];
	return 0;
}

void y8960_adpcm::write_memory(uint32_t address, uint8_t data)
{
	for (region const &r : m_regions)
		if (address >= r.base && address - r.base < r.size)
		{
			if (r.writable)
				r.data[address - r.base] = data;
			return;
		}
}

void y8960_adpcm::clear_decoder()
{
	m_value = 0;
	m_step = STEP_MIN;
}

void y8960_adpcm::decode(uint32_t nibble)
{
	static constexpr int32_t s_step_scale[8] = { 57, 57, 57, 57, 77, 102, 128, 153 };
	int32_t const magnitude = nibble & 7;
	int32_t const delta = ((magnitude * 2 + 1) * m_step) >> 3;

	m_value = std::clamp((nibble & 8) ? m_value - delta : m_value + delta, -32768, 32767);
	m_step = std::clamp((m_step * s_step_scale[magnitude]) >> 6, STEP_MIN, STEP_MAX);
}

uint32_t y8960_adpcm::fetch_nibble()
{
	bool const lower = (m_position & 1) != 0;
	uint8_t byte;
	if (m_memory_data)
		byte = m_rom ? 0 : read_memory(memory_address(m_position >> 1));
	else
	{
		// 0Fh は上位のニブルで取り込み、下位のためにとっておく。BUF_RDY が
		// 次のバイトを求める
		if (!lower)
		{
			m_cpu_byte = m_data;
			m_buf_rdy = true;
		}
		byte = m_cpu_byte;
	}
	return lower ? (byte & 0x0f) : (byte >> 4);
}

// m_end_latched は番地が進むまで残る。このため、鳴り終わった後に終了番地より
// 後ろから鳴らすと、EOS は立たず START も落ちない
void y8960_adpcm::end_of_sample()
{
	bool const edge = !m_end_latched;

	m_end_latched = true;
	m_decoder_cleared = true;
	clear_decoder();
	if (m_repeat)
		m_restart = true;
	else
		m_active = false;

	if (edge)
	{
		m_eos = true;
		if (!m_repeat)
			m_start = m_rec = m_memory_data = m_repeat = m_sp_off = false;
	}
}

// RESET と START を続けて書いてもデコーダが消えるよう、書き込みの時点で止める
void y8960_adpcm::stop_playback()
{
	m_active = false;
	m_restart = false;
	m_decoder_cleared = true;
	clear_decoder();
}

// 番地が進むのは、DELTA-N の累算器が1つ前のサンプルで桁上がりしたとき
void y8960_adpcm::step_playback()
{
	if (!playing())
	{
		m_accum = 0;
		m_advance = true;
		stop_playback();
		return;
	}

	bool const advance = m_advance;
	uint32_t const sum = m_accum + m_delta_n;
	m_advance = (sum >> 16) != 0;
	m_accum = sum & 0xffff;
	if (!advance)
		return;

	if (m_restart)
	{
		m_prev_value = m_value;
		if (m_active && !m_decoder_cleared)
			decode(fetch_nibble());
		m_position = uint32_t(m_start_reg) << 3;
		m_restart = false;
		m_active = true;
		m_decoder_cleared = false;
	}
	else if (m_active)
	{
		m_prev_value = m_value;
		if (!m_memory_data || m_position < ((uint32_t(m_stop_reg) << 3) | 7))
		{
			decode(fetch_nibble());
			m_position++;
			m_end_latched = false;
		}
		else
			end_of_sample();
	}
}

int32_t y8960_adpcm::lowpass(int32_t in)
{
	m_lpf[m_lpf_pos] = in;
	uint32_t const newest = m_lpf_pos;
	m_lpf_pos = (m_lpf_pos + 1) % LPF_TAPS;
	uint32_t const oldest = m_lpf_pos;

	int32_t sum = LPF_COEF[12] * m_lpf[(newest + LPF_TAPS - 12) % LPF_TAPS];
	for (uint32_t tap = 0; tap < 12; tap++)
		sum += LPF_COEF[tap] * (m_lpf[(newest + LPF_TAPS - tap) % LPF_TAPS] + m_lpf[(oldest + tap) % LPF_TAPS]);

	return std::clamp((sum + 16384) >> 15, -32768, 32767);
}

int32_t y8960_adpcm::generate()
{
	uint32_t const phase = m_accum;

	step_playback();

	int32_t value = 0;
	if (m_active)
		value = m_prev_value + int32_t((int64_t(m_value - m_prev_value) * phase) >> 16);
	else
		m_prev_value = 0;

	value = (value * m_volume) >> 8;
	if (m_sp_off || !playing())
		value = 0;

	return lowpass(value);
}

void y8960_adpcm::write(uint32_t regnum, uint8_t data)
{
	switch (regnum)
	{
		case 0x07:
			m_pcm_bsy = (data & 0x80) != 0;
			if (data & 0x01)
			{
				m_start = m_rec = m_memory_data = m_repeat = m_sp_off = false;
				m_mem_ptr = 0;
				stop_playback();
			}
			else
			{
				m_start = (data & 0x80) != 0;
				m_rec = (data & 0x40) != 0;
				m_memory_data = (data & 0x20) != 0;
				m_repeat = (data & 0x10) != 0;
				m_sp_off = (data & 0x08) != 0;
				if (playing())
					m_restart = true;
				else
					stop_playback();
				if (m_memory_data)
				{
					m_mem_ptr = start_address();
					m_read_delay = 2;
					if (!m_start)
						m_buf_rdy = true;
				}
				else
					m_mem_ptr = 0;
			}
			break;

		case 0x08:
			m_rom = (data & 0x01) != 0;
			m_ram64k = (data & 0x02) != 0;
			break;

		case 0x09: m_start_reg = uint16_t((m_start_reg & 0xff00) | data); break;
		case 0x0a: m_start_reg = uint16_t((m_start_reg & 0x00ff) | (data << 8)); break;
		case 0x0b: m_stop_reg = uint16_t((m_stop_reg & 0xff00) | data); break;
		case 0x0c: m_stop_reg = uint16_t((m_stop_reg & 0x00ff) | (data << 8)); break;

		case 0x0f:
			m_data = data;
			if (!m_start && m_rec && m_memory_data)
			{
				uint32_t const address = m_read_delay ? start_address() : m_mem_ptr;
				m_read_delay = 0;
				if (address <= stop_address())
				{
					if (address == stop_address())
					{
						m_eos = true;
						m_mem_ptr = start_address();
					}
					else
						m_mem_ptr = address + 1;
					if (!m_rom)
						write_memory(memory_address(address), data);
					m_buf_rdy = true;
				}
			}
			else if (playing() && !m_memory_data)
				m_buf_rdy = false;
			break;

		case 0x10: m_delta_n = uint16_t((m_delta_n & 0xff00) | data); break;
		case 0x11: m_delta_n = uint16_t((m_delta_n & 0x00ff) | (data << 8)); break;
		case 0x12: m_volume = data; break;

		default:
			break;
	}
}

void y8960_adpcm::write_flag_control(uint8_t data)
{
	if (data & STATUS_EOS)
		m_eos = false;
	if (data & STATUS_BUF_RDY)
		m_buf_rdy = buf_rdy_held();
	else if (buf_rdy_held())
		m_buf_rdy = true;
}

void y8960_adpcm::reset_status()
{
	m_eos = false;
	m_buf_rdy = buf_rdy_held();
}

uint8_t y8960_adpcm::read_data()
{
	if (m_start || m_rec || !m_memory_data)
		return 0;

	// 07h に書いた後の2回は空読み
	if (m_read_delay)
	{
		m_read_delay--;
		m_buf_rdy = true;
		return m_data;
	}

	if (m_mem_ptr > stop_address())
	{
		m_eos = true;
		return 0;
	}

	uint8_t const byte = m_rom ? 0 : read_memory(memory_address(m_mem_ptr));
	m_mem_ptr++;
	m_buf_rdy = true;
	return byte;
}

uint8_t y8960_adpcm::status() const
{
	return uint8_t((m_eos ? STATUS_EOS : 0) | (m_buf_rdy ? STATUS_BUF_RDY : 0) | (m_pcm_bsy ? STATUS_PCM_BSY : 0));
}

}
