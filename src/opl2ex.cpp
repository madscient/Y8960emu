//
// opl2ex.cpp
//
// ymfm_opl.cpp のうち static なもの (LFO、位相の増分、KSL) と
// opl_registers_base<2> の実装は、外から実体化するとリンクできない構成がある
// ので、ymfm-fix 7293cf7 の ymfm_opl.cpp の同じ計算をここに写してある。
// サブモジュールを上げるときは、写した関数の差分を見て揃えること。
//
// ymfm (Copyright (c) 2021, Aaron Giles, BSD 3-Clause License) のソースを基に
// した部分を含む。ライセンスの文面は extern/ymfm/LICENSE。
//
#include "opl2ex.h"
#include "ymfm_fm.ipp"   // fm_engine_base<opl2ex_registers> の実体化に必要
#include <algorithm>

namespace ymfm {

//*********************************************************
//  ymfm_opl.cpp の static 関数の写し
//*********************************************************

namespace {

uint32_t opl_key_scale_atten(uint32_t block, uint32_t fnum_4msb)
{
	static uint8_t const fnum_to_atten[16] = { 0,24,32,37,40,43,45,47,48,50,51,52,53,54,55,56 };
	int32_t result = fnum_to_atten[fnum_4msb] - 8 * (block ^ 7);
	return std::max<int32_t>(0, result);
}

int32_t opl_lfo_pm_value(uint32_t pm_counter)
{
	// PM LFO is broken into 8 chunks, each lasting 1024 steps; the PM value
	// depends on the upper bits of FNUM, so this value is a fraction and
	// sign to apply to that value, as a 1.3 value
	static int8_t const pm_scale[8] = { 8, 4, 0, -4, -8, -4, 0, 4 };
	return pm_scale[bitfield(pm_counter, 10, 3)];
}

uint32_t opl_compute_phase_step(uint32_t block_freq, uint32_t multiple, int32_t lfo_raw_pm)
{
	uint32_t fnum = bitfield(block_freq, 0, 10);

	// the chip drops the fraction in both directions, and the sum can exceed 10 bits
	fnum += lfo_raw_pm * int32_t(bitfield(block_freq, 7, 3)) / 8;

	// the chip's phase has one fractional bit less than ours, so the lowest
	// bit is lost both here and after the multiplier
	uint32_t block = bitfield(block_freq, 10, 3);
	uint32_t phase_step = (fnum << block) >> 1;

	// apply frequency multiplier (which is cached as an x.1 value)
	return ((phase_step * multiple) >> 1) << 1;
}

} // namespace


//*********************************************************
//  opl2ex_registers
//*********************************************************

// LFO とノイズの初期値は、RTL がリセットを抜けて最初のサンプルを出すときの値
opl2ex_registers::opl2ex_registers()
	: m_lfo_am_counter(2)
	, m_lfo_pm_counter(6*1024 + 2)
	, m_noise_lfsr(0x0ff803)
	, m_lfo_am(0)
	, m_regdata{}
{
	// 出力が 0 になる減衰量
	constexpr uint16_t SILENT = 0x0d00;

	for (uint32_t index = 0; index < WAVEFORM_LENGTH; index++)
	{
		uint16_t const sine = abs_sin_attenuation(index);
		m_waveform[0][index] = sine | (bitfield(index, 9) << 15);
		m_waveform[1][index] = bitfield(index, 9) ? SILENT : sine;
		m_waveform[2][index] = sine;
		m_waveform[3][index] = bitfield(index, 8) ? SILENT : sine;
	}
}

void opl2ex_registers::reset()
{
	std::fill_n(&m_regdata[0], REGISTERS, uint8_t(0));
	std::fill_n(&m_regdata[PAN_REG_BASE], CHANNELS + 1, y8960_pan::CENTER);
}

void opl2ex_registers::save_restore(ymfm_saved_state &state)
{
	state.save_restore(m_lfo_am_counter);
	state.save_restore(m_lfo_pm_counter);
	state.save_restore(m_lfo_am);
	state.save_restore(m_noise_lfsr);
	state.save_restore(m_regdata);
}

void opl2ex_registers::operator_map(operator_mapping &dest) const
{
	static const operator_mapping s_fixed_map =
	{ {
		operator_list(  0,  3 ),
		operator_list(  1,  4 ),
		operator_list(  2,  5 ),
		operator_list(  6,  9 ),
		operator_list(  7, 10 ),
		operator_list(  8, 11 ),
		operator_list( 12, 15 ),
		operator_list( 13, 16 ),
		operator_list( 14, 17 ),
	} };
	dest = s_fixed_map;
}

bool opl2ex_registers::write(uint16_t index, uint8_t data, uint32_t &channel, uint32_t &opmask)
{
	assert(index < REGISTERS);

	// writes to the mode register with high bit set ignore the low bits
	if (index == REG_MODE && bitfield(data, 7) != 0)
		m_regdata[index] |= 0x80;
	else
		m_regdata[index] = data;

	// handle writes to the rhythm keyons
	if (index == 0xbd)
	{
		channel = RHYTHM_CHANNEL;
		opmask = bitfield(data, 5) ? bitfield(data, 0, 5) : 0;
		return true;
	}

	// handle writes to the channel keyons
	if ((index & 0xf0) == 0xb0)
	{
		channel = index & 0x0f;
		if (channel < CHANNELS)
		{
			opmask = (bitfield(data, 5) && !is_rhythm(channel)) ? 3 : 0;
			return true;
		}
	}
	return false;
}

int32_t opl2ex_registers::clock_noise_and_lfo()
{
	for (int step = 0; step < 18; step++)
		m_noise_lfsr = ((m_noise_lfsr << 1) | (bitfield(m_noise_lfsr, 22) ^ bitfield(m_noise_lfsr, 9) ^ bitfield(m_noise_lfsr, 8) ^ bitfield(m_noise_lfsr, 0))) & 0x7fffff;

	// the AM LFO has 210*64 steps; at a nominal 50kHz output,
	// this equates to a period of 50000/(210*64) = 3.72Hz
	uint32_t am_counter = m_lfo_am_counter;
	if (++m_lfo_am_counter >= 210*64)
		m_lfo_am_counter = 0;

	// AM value is the upper bits of the value, inverted across the midpoint
	// to produce a triangle of 0-13; it adds 1.2dB at depth 0 and 4.9dB at depth 1
	uint32_t const triangle = (am_counter < 105*64) ? am_counter : (210*64+63 - am_counter);
	m_lfo_am = uint8_t((triangle >> 9) << (2 * lfo_am_depth()));

	// the PM LFO has 8192 steps, or a nominal period of 6.1Hz
	uint32_t pm_counter = m_lfo_pm_counter++;
	return opl_lfo_pm_value(pm_counter) >> (lfo_pm_depth() ^ 1);
}

void opl2ex_registers::cache_operator_data(uint32_t choffs, uint32_t opoffs, opdata_cache &cache)
{
	// set up the easy stuff
	cache.waveform = &m_waveform[op_waveform(opoffs) % WAVEFORMS][0];

	// get frequency from the channel; the 4-bit keycode is the block and the
	// top bit of FNUM
	uint32_t block_freq = cache.block_freq = ch_block_freq(choffs);
	uint32_t keycode = bitfield(block_freq, 9, 4);

	// no detune adjustment on OPL
	cache.detune = 0;

	// multiple value, as an x.1 value (0 means 0.5)
	// replace the low bit with a table lookup to give 0,1,2,3,4,5,6,7,8,9,10,10,12,12,15,15
	uint32_t multiple = op_multiple(opoffs);
	cache.multiple = ((multiple & 0xe) | bitfield(0xc2aa, multiple)) * 2;
	if (cache.multiple == 0)
		cache.multiple = 1;

	// phase step, or PHASE_STEP_DYNAMIC if PM is active; this depends on block_freq, detune,
	// and multiple, so compute it after we've done those
	if (op_lfo_pm_enable(opoffs) == 0)
		cache.phase_step = compute_phase_step(choffs, opoffs, cache, 0);
	else
		cache.phase_step = opdata_cache::PHASE_STEP_DYNAMIC;

	// total level, scaled by 8
	cache.total_level = op_total_level(opoffs) << 3;

	// pre-add key scale level
	uint32_t ksl = op_ksl(opoffs);
	if (ksl != 0)
		cache.total_level += opl_key_scale_atten(bitfield(block_freq, 10, 3), bitfield(block_freq, 6, 4)) << ksl;

	// 4-bit sustain level, but 15 means 31 so effectively 5 bits
	cache.eg_sustain = op_sustain_level(opoffs);
	cache.eg_sustain |= (cache.eg_sustain + 1) & 0x10;
	cache.eg_sustain <<= 5;

	// determine KSR adjustment for enevlope rates
	uint32_t ksrval = keycode >> (2 * (op_ksr(opoffs) ^ 1));
	bool const hold = op_eg_sustain(opoffs) && !is_rhythm(choffs);
	cache.eg_rate[EG_ATTACK] = effective_rate(op_attack_rate(opoffs) * 4, ksrval);
	cache.eg_rate[EG_DECAY] = effective_rate(op_decay_rate(opoffs) * 4, ksrval);
	cache.eg_rate[EG_SUSTAIN] = hold ? 0 : effective_rate(op_release_rate(opoffs) * 4, ksrval);
	cache.eg_rate[EG_RELEASE] = effective_rate(op_release_rate(opoffs) * 4, ksrval);
	cache.eg_rate[EG_DEPRESS] = 0x3f;
}

uint32_t opl2ex_registers::compute_phase_step(uint32_t choffs, uint32_t opoffs, opdata_cache const &cache, int32_t lfo_raw_pm)
{
	return opl_compute_phase_step(cache.block_freq, cache.multiple, op_lfo_pm_enable(opoffs) ? lfo_raw_pm : 0);
}


//-------------------------------------------------
//  compute_volume - ymfm の14bitの値のうち、RTL の
//  演算子が持つのは上位13bitだけで、負の値は1の補数
//  になる。最下位を落として返すので、呼ぶ側の
//  変調とフィードバックのシフトはそのまま合う。
//  音が消えた演算子も、負の半周期には -1 を出す
//-------------------------------------------------

template<>
int32_t fm_operator<opl2ex_registers>::compute_volume(uint32_t phase, uint32_t am_offset) const
{
	uint32_t sin_attenuation = m_cache.waveform[phase & (opl2ex_registers::WAVEFORM_LENGTH - 1)];
	int32_t magnitude = 0;
	if (m_env_attenuation <= EG_QUIET)
	{
		uint32_t env_attenuation = envelope_attenuation(am_offset) << 2;
		magnitude = attenuation_to_volume((sin_attenuation & 0x7fff) + env_attenuation) >> 1;
	}
	return (bitfield(sin_attenuation, 15) ? ~magnitude : magnitude) * 2;
}


//*********************************************************
//  y8960opl2ex
//*********************************************************

namespace {

// HH と CYM の位相を混ぜた1bit
uint32_t rhythm_phase_select(uint32_t hihat, uint32_t cymbal)
{
	return (bitfield(hihat, 2) ^ bitfield(hihat, 7)) |
		(bitfield(hihat, 3) ^ bitfield(cymbal, 5)) |
		(bitfield(cymbal, 3) ^ bitfield(cymbal, 5));
}

} // namespace

y8960opl2ex::y8960opl2ex(ymfm_interface &intf)
	: m_address(0)
	, m_hihat_phase(0)
	, m_cymbal_phase{}
	, m_fm(intf)
{
}

void y8960opl2ex::reset()
{
	m_fm.reset();
	m_adpcm.reset();
	m_hihat_phase = 0;
	m_cymbal_phase[0] = m_cymbal_phase[1] = 0;
}

void y8960opl2ex::write_address(uint8_t data)
{
	m_address = data;
}

void y8960opl2ex::write_data(uint8_t data)
{
	switch (m_address)
	{
		case 0x04:  // IRQ のリセットと、フラグのマスク
			m_fm.write(m_address, data);
			if (bitfield(data, 7))
				m_adpcm.reset_status();
			else
				m_adpcm.write_flag_control(data);
			break;

		case 0x07: case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c:
		case 0x0f: case 0x10: case 0x11: case 0x12:
			m_adpcm.write(m_address, data);
			break;

		case 0xbd:
		{
			// ch6-8 の KEY ON は、リズムモードを抜けると 0xB6-0xB8 の値に戻る
			bool const toggled = bitfield(m_fm.regs().read(0xbd) ^ data, 5);
			m_fm.write(m_address, data);
			if (toggled)
				for (uint32_t regnum = 0xb6; regnum <= 0xb8; regnum++)
					m_fm.write(regnum, m_fm.regs().read(regnum));
			break;
		}

		default:
			m_fm.write(m_address, data);
			break;
	}
}

void y8960opl2ex::write(uint32_t offset, uint8_t data)
{
	switch (offset & 1)
	{
		case 0: write_address(data); break;
		case 1: write_data(data);    break;
	}
}

void y8960opl2ex::generate(output_data *output, uint32_t numsamples)
{
	opl2ex_registers &regs = m_fm.regs();

	for (uint32_t samp = 0; samp < numsamples; samp++, output++)
	{
		m_fm.clock(fm_engine::ALL_CHANNELS);

		output->clear();
		auto mix = [&](y8960_pan const &pan, int32_t value)
		{
			output->data[0] += pan.apply_left(value);
			output->data[1] += pan.apply_right(value);
		};
		auto channel = [&](uint32_t chnum)
		{
			fm_engine::output_data result;
			m_fm.output(result.clear(), 1, 32767, 1 << chnum);
			return result.data[0];
		};

		bool const rhythm = regs.rhythm_enable();
		for (uint32_t chnum = 0; chnum < (rhythm ? 7u : 9u); chnum++)
			mix(regs.ch_pan(chnum), channel(chnum));

		if (rhythm)
		{
			uint32_t const am_offset = regs.lfo_am_offset(0);
			auto instrument = [&](uint32_t opnum, uint32_t phase)
			{
				return m_fm.debug_operator(opnum)->compute_volume(phase, am_offset);
			};

			// RTL の HH と CYM のスロットが見る位相は、自分の回の更新より前のもの。
			// HH のスロットは CYM より先に来るので、CYM の位相はさらに1サンプル古い
			uint32_t const hihat_select = rhythm_phase_select(m_hihat_phase, m_cymbal_phase[1]);
			uint32_t const cymbal_select = rhythm_phase_select(m_hihat_phase, m_cymbal_phase[0]);

			mix(regs.ch_pan(7), instrument(13, (hihat_select << 9) | (0xd0 >> (2 * (regs.hihat_noise() ^ hihat_select)))));
			mix(regs.ch_pan(7), instrument(16, (0x100 << bitfield(m_hihat_phase, 8)) ^ (regs.snare_noise() << 8)));
			mix(regs.ch_pan(8), instrument(14, m_fm.debug_channel(8)->op_phase(0)));
			mix(regs.ch_pan(8), instrument(17, 0x80 | (cymbal_select << 9)));
		}
		m_hihat_phase = m_fm.debug_channel(7)->op_phase(0);
		m_cymbal_phase[1] = m_cymbal_phase[0];
		m_cymbal_phase[0] = m_fm.debug_channel(8)->op_phase(1);

		// ADPCM は 1/8 にして FM に足す
		int32_t const adpcm = m_adpcm.generate();
		y8960_pan const pan = regs.adpcm_pan();
		output->data[0] += pan.apply_left(adpcm) >> 3;
		output->data[1] += pan.apply_right(adpcm) >> 3;

		output->clamp16();
	}
}

}
