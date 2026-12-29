//
// opllex.cpp
//
// ymfm_opl.cpp のうち static なもの (LFO、位相の増分、KSL) と、
// opll_registers 専用の特殊化 (7bit のエンベロープ) は外から使えないので、
// ymfm-fix 7293cf7 の ymfm_opl.cpp の同じ計算をここに写してある。
// サブモジュールを上げるときは、写した関数の差分を見て揃えること。
//
// ymfm (Copyright (c) 2021, Aaron Giles, BSD 3-Clause License) のソースを基に
// した部分を含む。ライセンスの文面は extern/ymfm/LICENSE。
//
#include "opllex.h"
#include "ymfm_fm.ipp"   // fm_engine_base<opllex_registers> の実体化に必要
#include <cstring>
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
//  opllex_registers
//*********************************************************

// LFO とノイズの初期値は、RTL がリセットを抜けて最初のサンプルを出すときの値
opllex_registers::opllex_registers()
	: m_lfo_am_counter(1)
	, m_lfo_pm_counter(6*1024 + 1)
	, m_noise_lfsr(0x040211)
	, m_lfo_am(0)
	, m_data_bus(0)
	, m_regdata{}
	, m_bank_instdata{}
{
	for (uint32_t index = 0; index < WAVEFORM_LENGTH; index++)
		m_waveform[0][index] = abs_sin_attenuation(index) | (bitfield(index, 9) << 15);

	// 整流した側の半周期は、大きさが 0 で符号だけが残る (compute_volume() で -1 になる)
	constexpr uint16_t NEGATIVE_ZERO = 0x8000 | 0x0d00;
	for (uint32_t index = 0; index < WAVEFORM_LENGTH; index++)
		m_waveform[1][index] = bitfield(index, 9) ? NEGATIVE_ZERO : m_waveform[0][index];

	for (uint32_t choffs = 0; choffs < CHANNELS; choffs++)
		m_chinst[choffs] = &m_regdata[0];
	for (uint32_t opoffs = 0; opoffs < OPERATORS; opoffs++)
		m_opinst[opoffs] = &m_regdata[bitfield(opoffs, 0)];
}

void opllex_registers::reset()
{
	std::fill_n(&m_regdata[0], REGISTERS, uint8_t(0));
	std::fill_n(&m_regdata[PAN_REG_BASE], CHANNELS, y8960_pan::CENTER);
}

void opllex_registers::save_restore(ymfm_saved_state &state)
{
	state.save_restore(m_lfo_am_counter);
	state.save_restore(m_lfo_pm_counter);
	state.save_restore(m_lfo_am);
	state.save_restore(m_noise_lfsr);
	state.save_restore(m_data_bus);
	state.save_restore(m_regdata);
}

void opllex_registers::operator_map(operator_mapping &dest) const
{
	static const operator_mapping s_fixed_map =
	{ {
		operator_list(  0,  1 ),
		operator_list(  2,  3 ),
		operator_list(  4,  5 ),
		operator_list(  6,  7 ),
		operator_list(  8,  9 ),
		operator_list( 10, 11 ),
		operator_list( 12, 13 ),
		operator_list( 14, 15 ),
		operator_list( 16, 17 ),
	} };
	dest = s_fixed_map;
}

bool opllex_registers::write(uint16_t index, uint8_t data, uint32_t &channel, uint32_t &opmask)
{
	if (index >= REGISTERS)
		return false;

	index = uint16_t(decode_address(index));
	m_regdata[index] = data;

	// handle writes to the rhythm keyons
	if (index == 0x0e)
	{
		channel = RHYTHM_CHANNEL;
		opmask = bitfield(data, 5) ? bitfield(data, 0, 5) : 0;
		return true;
	}

	// handle writes to the channel keyons
	if ((index & 0xf0) == 0x20)
	{
		channel = index & 0x0f;
		opmask = bitfield(data, 4) ? 3 : 0;
		return true;
	}
	return false;
}

int32_t opllex_registers::clock_noise_and_lfo()
{
	// a test bit feeds 1s to the noise generator, and holds both LFOs at the
	// start of their cycles, which for the PM LFO is the center on its way up
	for (int half = 0; half < 2; half++)
	{
		uint32_t const next = lfo_noise_hold() ? 0x1ff : ((m_noise_lfsr >> 14) ^ m_noise_lfsr) & 0x1ff;
		m_noise_lfsr = ((m_noise_lfsr << 9) | next) & 0x7fffff;
	}
	if (lfo_noise_hold())
	{
		m_lfo_am_counter = 0;
		m_lfo_pm_counter = 6*1024;
		m_lfo_am = 0;
		return 0;
	}

	// the low 6 bits of the AM counter count samples, above them are the 7-bit
	// position in the triangle (0-105) and the direction
	uint32_t am_samples = bitfield(m_lfo_am_counter, 0, 6);
	uint32_t am_position = bitfield(m_lfo_am_counter, 6, 7);
	uint32_t am_falling = bitfield(m_lfo_am_counter, 13);
	m_lfo_am = uint8_t((am_position >> 3) << 2);

	// a test bit moves the position on every sample instead of every 64, but
	// the ends are still looked for every 64 samples only; so the position runs
	// past them and wraps, giving a sawtooth of 128 samples that now and then
	// changes direction. Of the upper end, 105, only the bits that are set are
	// compared
	bool am_step = (am_samples == 63);
	if (am_step && (am_falling ? (am_position == 0) : ((am_position & 0x69) == 0x69)))
		am_falling ^= 1;
	if (am_step || lfo_fast())
		am_position = (am_position + (am_falling ? 0x7f : 1)) & 0x7f;
	m_lfo_am_counter = uint16_t((am_falling << 13) | (am_position << 6) | ((am_samples + 1) & 0x3f));

	// it also moves the PM LFO to the next of its 8 chunks on every sample
	uint32_t pm_counter = m_lfo_pm_counter;
	m_lfo_pm_counter += (lfo_fast() && bitfield(pm_counter, 0, 10) != 0x3ff) ? 0x401 : 1;
	return opl_lfo_pm_value(pm_counter);
}

void opllex_registers::cache_operator_data(uint32_t choffs, uint32_t opoffs, opdata_cache &cache)
{
	// first set up the instrument data, from the bank this channel has selected.
	// リズム音色もチャンネルのバンクから取る。4バンクとも同じ内容なので、
	// バンクを変えてもリズムの音は変わらない (RTL も同じ持ち方をしている)
	uint8_t const *bank = &m_bank_instdata[ch_bank(choffs)][0];
	uint32_t instrument = ch_instrument(choffs);
	if (rhythm_enable() && choffs >= 6)
		m_chinst[choffs] = &bank[8 * (15 + (choffs - 6))];
	else
		m_chinst[choffs] = (instrument == 0) ? &m_regdata[0] : &bank[8 * (instrument - 1)];
	m_opinst[opoffs] = m_chinst[choffs] + bitfield(opoffs, 0);

	// set up the easy stuff
	cache.waveform = &m_waveform[op_waveform(opoffs) % WAVEFORMS][0];

	// get frequency from the channel; the 4-bit keycode uses the top 4 bits
	uint32_t block_freq = cache.block_freq = ch_block_freq(choffs);
	uint32_t keycode = bitfield(block_freq, 8, 4);

	// no detune adjustment on OPLL
	cache.detune = 0;

	// multiple value, as an x.1 value (0 means 0.5)
	// replace the low bit with a table lookup to give 0,1,2,3,4,5,6,7,8,9,10,10,12,12,15,15
	uint32_t multiple = op_multiple(opoffs);
	cache.multiple = ((multiple & 0xe) | bitfield(0xc2aa, multiple)) * 2;
	if (cache.multiple == 0)
		cache.multiple = 1;

	// phase step, or PHASE_STEP_DYNAMIC if PM is active; this depends on
	// block_freq, detune, and multiple, so compute it after we've done those
	if (op_lfo_pm_enable(opoffs) == 0)
		cache.phase_step = compute_phase_step(choffs, opoffs, cache, 0);
	else
		cache.phase_step = opdata_cache::PHASE_STEP_DYNAMIC;

	// total level, scaled by 8; for non-rhythm operator 0, this is the total
	// level from the instrument data; for other operators it is 4*volume
	if (bitfield(opoffs, 0) == 1 || (rhythm_enable() && choffs >= 7))
		cache.total_level = op_volume(opoffs) * 4;
	else
		cache.total_level = ch_total_level(choffs);
	cache.total_level <<= 3;

	// pre-add key scale level
	uint32_t ksl = op_ksl(opoffs);
	if (ksl != 0)
		cache.total_level += opl_key_scale_atten(bitfield(block_freq, 9, 3), bitfield(block_freq, 5, 4)) << ksl;

	// 4-bit sustain level in 3dB steps; left unshifted, as only
	// clock_envelope() below reads it
	cache.eg_sustain = op_sustain_level(opoffs);

	// fixed rates of the damping before an attack and of the release
	constexpr uint8_t DP = 12;
	constexpr uint8_t RR = 7;
	constexpr uint8_t RS = 5;

	// determine KSR adjustment for envelope rates; it applies to the fixed
	// DP, RR and RS rates as well
	uint32_t ksrval = keycode >> (2 * (op_ksr(opoffs) ^ 1));
	cache.eg_rate[EG_DEPRESS] = effective_rate(DP * 4, ksrval);
	cache.eg_rate[EG_ATTACK] = effective_rate(op_attack_rate(opoffs) * 4, ksrval);
	cache.eg_rate[EG_DECAY] = effective_rate(op_decay_rate(opoffs) * 4, ksrval);

	// compute baseline raw sustain/release values based on operator/channel sustain
	uint32_t raw_sustain;
	uint32_t raw_release;
	if (op_eg_sustain(opoffs))
	{
		raw_sustain = 0;
		raw_release = ch_sustain(choffs) ? RS : op_release_rate(opoffs);
	}
	else
	{
		raw_sustain = op_release_rate(opoffs);
		raw_release = ch_sustain(choffs) ? RS : RR;
	}

	// the modulator does not release on key off: its envelope holds until the
	// next key on; in rhythm mode, HH and TOM sit in the modulator slots of
	// channels 7 and 8 and release at their own RR whatever EGT, since the
	// fixed RR of percussive instruments applies to carriers only
	if (bitfield(opoffs, 0) == 0)
	{
		if (!(rhythm_enable() && choffs >= 7))
			raw_release = 0;
		else if (!op_eg_sustain(opoffs) && !ch_sustain(choffs))
			raw_release = op_release_rate(opoffs);
	}

	// set final values after applying KSR
	cache.eg_rate[EG_SUSTAIN] = effective_rate(raw_sustain * 4, ksrval);
	cache.eg_rate[EG_RELEASE] = effective_rate(raw_release * 4, ksrval);
}

uint32_t opllex_registers::compute_phase_step(uint32_t choffs, uint32_t opoffs, opdata_cache const &cache, int32_t lfo_raw_pm)
{
	// phase step computation is the same as OPL but the block_freq has one
	// more bit, which we shift in
	return opl_compute_phase_step(cache.block_freq << 1, cache.multiple, op_lfo_pm_enable(opoffs) ? lfo_raw_pm : 0);
}


//-------------------------------------------------
//  clock_envelope - the OPLL has a 7-bit envelope
//  of 0.375dB steps, cut off near 48dB; the same
//  as fm_operator<opll_registers>::clock_envelope
//-------------------------------------------------

template<>
void fm_operator<opllex_registers>::clock_envelope(uint32_t env_counter, bool)
{
	// a falling envelope that has reached the cutoff level (0x7c, 46.5dB)
	// drops to the maximum (silence) on the next clock
	if (m_env_attenuation >= (0x7c << 2) && m_env_state != EG_ATTACK)
		m_env_attenuation = EG_MAX;

	// extract the 7-bit level from the 10-bit m_env_attenuation
	uint16_t level = m_env_attenuation >> 2;

	// handle attack->decay transitions
	if (m_env_state == EG_ATTACK && level == 0)
		m_env_state = EG_DECAY;

	// handle decay->sustain transitions right after the one above, so that a
	// sustain level of 0 skips the decay. Decay ends only within the sustain
	// level's band of 8 steps, so a level that is already past it keeps decaying
	if (m_env_state == EG_DECAY && uint32_t(level >> 3) == m_cache.eg_sustain)
		m_env_state = EG_SUSTAIN;

	// fetch the appropriate 6-bit rate value from the cache
	uint32_t rate = m_cache.eg_rate[m_env_state];

	// while a test bit holds the timer, all of its bits read as bit 2 of the
	// data bus: 0 stops the rates below 48, and 1 those below 44; the rest run,
	// but the low 2 bits of the rate no longer pick a pattern in between
	if (m_regs.eg_timer_hold())
	{
		if (m_regs.eg_timer_input() == 0)
		{
			if (rate < 48)
				return;
			rate = std::min<uint32_t>((rate + 3) & ~3, 60);
		}
		else
		{
			if (rate < 44)
				return;
			rate = std::max<uint32_t>(rate & ~3, 48);
		}
	}

	// since level has 2 fewer low bits as compared to the OPL, each step is the
	// same as 4 clocks of an equivalent OPL rate; for rates below 48, the OPLL
	// accounts for this by counting 1/4 as often
	uint32_t fraction_bits = (rate < 48) ? 13 : 11;

	// for non-attack rates above 48, the OPLL instead adjusts the effective
	// rate downward by 8
	if (rate >= 48 && m_env_state != EG_ATTACK)
		rate -= 8;

	// for attack rates above 48, the counting continues at the 4x rate, while
	// below 48 the chip replicates the 4x rate by counting four times each step
	uint32_t burst = (m_env_state == EG_ATTACK && rate < 48) ? 4 : 1;

	// see if the fractional part is 0, or one of the first clocks after 0 in a
	// burst; if not, it's not time to clock
	uint32_t rate_shift = rate >> 2;
	env_counter <<= rate_shift;
	if (bitfield(env_counter, 0, fraction_bits) >= (burst << rate_shift))
		return;

	// determine the increment based on the non-fractional part of env_counter
	uint32_t relevant_bits = bitfield(env_counter, (rate_shift <= fraction_bits) ? fraction_bits : rate_shift, 3);
	uint32_t increment = attenuation_increment(rate, relevant_bits);

	// attack is the only one that increases; rates of EG_ATTACK_FULL or above
	// are handled by start_attack(), and do nothing if set after the key on
	if (m_env_state == EG_ATTACK)
	{
		if (m_cache.eg_rate[EG_ATTACK] < EG_ATTACK_FULL)
			level += (~level * increment) >> 4;
	}
	else
	{
		level += increment;
		if (level >= 0x80)
			level = 0x7f;
	}

	// write the level back
	m_env_attenuation = uint16_t(level << 2);
}


//-------------------------------------------------
//  compute_volume - ymfm の14bitの値のうち、RTL の
//  演算子が持つのは上位12bitだけで、負の値は1の補数
//  になる。下位2bitを落として返すので、呼ぶ側の
//  変調・フィードバック・DAC のシフトはそのまま合う
//-------------------------------------------------

template<>
int32_t fm_operator<opllex_registers>::compute_volume(uint32_t phase, uint32_t am_offset) const
{
	if (m_env_attenuation > EG_QUIET)
		return 0;

	uint32_t sin_attenuation = m_cache.waveform[phase & (opllex_registers::WAVEFORM_LENGTH - 1)];
	uint32_t env_attenuation = envelope_attenuation(am_offset) << 2;
	int32_t magnitude = attenuation_to_volume((sin_attenuation & 0x7fff) + env_attenuation) >> 2;
	return (bitfield(sin_attenuation, 15) ? ~magnitude : magnitude) * 4;
}


//*********************************************************
//  プリセット音色データ (デフォルト)
//
//  出典: "Copyright free OPLL(x) ROM patches"
//        https://github.com/plgDavid/misc/wiki/Copyright-free-OPLL(x)-ROM-patches
//  作者: David Viens, Hubert Lamontagne
//  ライセンス: CC BY-SA (Attribution-ShareAlike)
//
//  各バンクとも18音色 x 8byte = opllex_registers::INSTDATA_SIZE。
//  末尾の3つはリズム音色で、出典に記載が無いため、同じ出典を採用している
//  ymfm::ym2413 のデフォルト音色 (ymfm_opl.cpp, s_default_instruments[]) の
//  ものを4バンク共通で使っている。
//*********************************************************

namespace {

// April 2015 David Viens, tweaked May 19-21th 2015 Hubert Lamontagne
uint8_t const s_opll_instruments[][8] = {
	{ 0x71, 0x61, 0x1E, 0x17, 0xEF, 0x7F, 0x00, 0x17 }, // Violin
	{ 0x13, 0x41, 0x1A, 0x0D, 0xF8, 0xF7, 0x23, 0x13 }, // Guitar
	{ 0x13, 0x01, 0x99, 0x00, 0xF2, 0xC4, 0x11, 0x23 }, // Piano
	{ 0x31, 0x61, 0x0E, 0x07, 0x98, 0x64, 0x70, 0x27 }, // Flute
	{ 0x22, 0x21, 0x1E, 0x06, 0xBF, 0x76, 0x00, 0x28 }, // Clarinet
	{ 0x31, 0x22, 0x16, 0x05, 0xE0, 0x71, 0x0F, 0x18 }, // Oboe
	{ 0x21, 0x61, 0x1D, 0x07, 0x82, 0x8F, 0x10, 0x07 }, // Trumpet
	{ 0x23, 0x21, 0x2D, 0x14, 0xFF, 0x7F, 0x00, 0x07 }, // Organ
	{ 0x41, 0x61, 0x1B, 0x06, 0x64, 0x65, 0x10, 0x17 }, // Horn
	{ 0x61, 0x61, 0x0B, 0x18, 0x85, 0xFF, 0x81, 0x07 }, // Synthesizer
	{ 0x13, 0x01, 0x83, 0x11, 0xFA, 0xE4, 0x10, 0x04 }, // Harpsichord
	{ 0x17, 0x81, 0x23, 0x07, 0xF8, 0xF8, 0x22, 0x12 }, // Vibraphone
	{ 0x61, 0x50, 0x0C, 0x05, 0xF2, 0xF5, 0x29, 0x42 }, // Synthesizer Bass
	{ 0x01, 0x01, 0x54, 0x03, 0xC3, 0x92, 0x03, 0x02 }, // Acoustic Bass
	{ 0x41, 0x41, 0x89, 0x03, 0xF1, 0xE5, 0x11, 0x13 }, // Electric Guitar
	{ 0x01, 0x01, 0x18, 0x0F, 0xDF, 0xF8, 0x6A, 0x6D }, // BD
	{ 0x01, 0x01, 0x00, 0x00, 0xC8, 0xD8, 0xA7, 0x48 }, // HH / SD
	{ 0x05, 0x01, 0x00, 0x00, 0xF8, 0xAA, 0x59, 0x55 }  // TOM / CYM
};

// May 4-6 2016 Hubert Lamontagne
uint8_t const s_opllx_instruments[][8] = {
	{ 0x61, 0x61, 0x1B, 0x07, 0x94, 0x5F, 0x10, 0x06 }, // Strings
	{ 0x93, 0xB1, 0x51, 0x04, 0xF3, 0xF2, 0x70, 0xFB }, // Guitar
	{ 0x41, 0x21, 0x11, 0x85, 0xF2, 0xF2, 0x70, 0x75 }, // Electric Guitar
	{ 0x93, 0xB2, 0x28, 0x07, 0xF3, 0xF2, 0x70, 0xB4 }, // Electric Piano 2
	{ 0x72, 0x31, 0x97, 0x05, 0x51, 0x6F, 0x60, 0x09 }, // Flute
	{ 0x13, 0x30, 0x18, 0x06, 0xF7, 0xF4, 0x50, 0x85 }, // Marimba
	{ 0x51, 0x31, 0x1C, 0x07, 0x51, 0x71, 0x20, 0x26 }, // Trumpet
	{ 0x41, 0xF4, 0x1B, 0x07, 0x74, 0x34, 0x00, 0x06 }, // Harmonica
	{ 0x50, 0x30, 0x4D, 0x03, 0x42, 0x65, 0x20, 0x06 }, // Tuba
	{ 0x40, 0x20, 0x10, 0x85, 0xF3, 0xF5, 0x20, 0x04 }, // Synth Brass 2
	{ 0x61, 0x61, 0x1B, 0x07, 0xC5, 0x96, 0xF3, 0xF6 }, // Short Saw
	{ 0xF9, 0xF1, 0xDC, 0x00, 0xF5, 0xF3, 0x77, 0xF2 }, // Vibraphone
	{ 0x60, 0xA2, 0x91, 0x03, 0x94, 0xC1, 0xF7, 0xF7 }, // Electric Guitar 2
	{ 0x30, 0x30, 0x17, 0x06, 0xF3, 0xF1, 0xB7, 0xFC }, // Synth Bass 2
	{ 0x31, 0x36, 0x0D, 0x05, 0xF2, 0xF4, 0x27, 0x9C }, // Sitar
	{ 0x01, 0x01, 0x18, 0x0F, 0xDF, 0xF8, 0x6A, 0x6D }, // BD
	{ 0x01, 0x01, 0x00, 0x00, 0xC8, 0xD8, 0xA7, 0x48 }, // HH / SD
	{ 0x05, 0x01, 0x00, 0x00, 0xF8, 0xAA, 0x59, 0x55 }  // TOM / CYM
};

// May 14th 2015 Hubert Lamontagne
uint8_t const s_opllp_instruments[][8] = {
	{ 0x72, 0x21, 0x1A, 0x07, 0xF6, 0x64, 0x01, 0x16 }, // Clarinet / Electric String
	{ 0x00, 0x10, 0x45, 0x00, 0xF6, 0x83, 0x73, 0x63 }, // Synth Bass / Bow wow
	{ 0x13, 0x01, 0x96, 0x00, 0xF1, 0xF4, 0x31, 0x23 }, // Piano / Electric Guitar
	{ 0x71, 0x21, 0x0B, 0x0F, 0xF9, 0x64, 0x70, 0x17 }, // Flute / Organ
	{ 0x02, 0x21, 0x1E, 0x06, 0xF9, 0x76, 0x00, 0x28 }, // Square Wave / Clarinet
	{ 0x00, 0x61, 0x82, 0x0E, 0xF9, 0x61, 0x20, 0x27 }, // Space Oboe / Saxophone
	{ 0x21, 0x61, 0x1B, 0x07, 0x84, 0x8F, 0x10, 0x07 }, // Trumpet
	{ 0x37, 0x32, 0xCA, 0x02, 0x66, 0x64, 0x47, 0x29 }, // Wow Bell / Street Organ
	{ 0x41, 0x41, 0x07, 0x03, 0xF5, 0x70, 0x51, 0xF5 }, // Electric Guitar / Synth Brass
	{ 0x36, 0x01, 0x5E, 0x07, 0xF2, 0xF3, 0xF7, 0xF7 }, // Vibes / Electric Piano
	{ 0x00, 0x00, 0x18, 0x06, 0xC5, 0xF3, 0x20, 0xF2 }, // Bass
	{ 0x17, 0x81, 0x25, 0x07, 0xF7, 0xF3, 0x21, 0xF7 }, // Vibraphone
	{ 0x35, 0x64, 0x00, 0x00, 0xFF, 0xF3, 0x77, 0xF5 }, // Vibrato Bell / Chime
	{ 0x11, 0x31, 0x00, 0x07, 0xDD, 0xF3, 0xFF, 0xFB }, // Click Sine / Tom Tom II
	{ 0x3A, 0x21, 0x00, 0x07, 0x95, 0x84, 0x0F, 0xF5 }, // Noise and Tone
	{ 0x01, 0x01, 0x18, 0x0F, 0xDF, 0xF8, 0x6A, 0x6D }, // BD
	{ 0x01, 0x01, 0x00, 0x00, 0xC8, 0xD8, 0xA7, 0x48 }, // HH / SD
	{ 0x05, 0x01, 0x00, 0x00, 0xF8, 0xAA, 0x59, 0x55 }  // TOM / CYM
};

// May 15th 2015 Hubert Lamontagne & David Viens
uint8_t const s_vrc7_instruments[][8] = {
	{ 0x03, 0x21, 0x05, 0x06, 0xC8, 0x81, 0x42, 0x27 }, // Buzzy Bell
	{ 0x13, 0x41, 0x14, 0x0D, 0xF8, 0xF7, 0x23, 0x12 }, // Guitar
	{ 0x31, 0x11, 0x08, 0x08, 0xFA, 0xC2, 0x28, 0x22 }, // Wurly
	{ 0x31, 0x61, 0x0C, 0x07, 0xF8, 0x64, 0x60, 0x27 }, // Flute
	{ 0x22, 0x21, 0x1E, 0x06, 0xFF, 0x76, 0x00, 0x28 }, // Clarinet
	{ 0x02, 0x01, 0x05, 0x00, 0xAC, 0xF2, 0x03, 0x02 }, // Synth
	{ 0x21, 0x61, 0x1D, 0x07, 0x82, 0x8F, 0x10, 0x07 }, // Trumpet
	{ 0x23, 0x21, 0x22, 0x17, 0xFF, 0x73, 0x00, 0x17 }, // Organ
	{ 0x15, 0x11, 0x25, 0x00, 0x41, 0x71, 0x00, 0xF1 }, // Bells
	{ 0x95, 0x01, 0x10, 0x0F, 0xB8, 0xAA, 0x50, 0x02 }, // Vibes
	{ 0x17, 0xC1, 0x5E, 0x07, 0xFA, 0xF8, 0x22, 0x12 }, // Vibraphone
	{ 0x71, 0x23, 0x11, 0x06, 0x65, 0x74, 0x10, 0x16 }, // Tutti
	{ 0x01, 0x02, 0xD3, 0x05, 0xF3, 0x92, 0x83, 0xF2 }, // Fretless
	{ 0x61, 0x63, 0x0C, 0x00, 0xA4, 0xFF, 0x30, 0x06 }, // Synth Bass
	{ 0x21, 0x62, 0x0D, 0x00, 0xA1, 0xFF, 0x50, 0x08 }, // Sweep
	{ 0x01, 0x01, 0x18, 0x0F, 0xDF, 0xF8, 0x6A, 0x6D }, // BD
	{ 0x01, 0x01, 0x00, 0x00, 0xC8, 0xD8, 0xA7, 0x48 }, // HH / SD
	{ 0x05, 0x01, 0x00, 0x00, 0xF8, 0xAA, 0x59, 0x55 }  // TOM / CYM
};

} // namespace


//*********************************************************
//  y8960opllex
//*********************************************************

namespace {

// 9bit の標本に掛ける音量。YM2413 の MO と RO は別々の端子で、カートリッジは
// RO の側を逆相で足すので、リズムの符号はメロディと逆になる
constexpr int32_t MELODY_LEVEL = 15;
constexpr int32_t RHYTHM_LEVEL = -15;

// HH と CYM の位相を混ぜた1bit
uint32_t rhythm_phase_select(uint32_t hihat, uint32_t cymbal)
{
	return (bitfield(hihat, 2) ^ bitfield(hihat, 7)) |
		(bitfield(hihat, 3) ^ bitfield(cymbal, 5)) |
		(bitfield(cymbal, 3) ^ bitfield(cymbal, 5));
}

uint32_t hihat_phase(uint32_t phase_select, uint32_t noise)
{
	return (phase_select << 9) | (0xd0 >> (2 * (noise ^ phase_select)));
}

} // namespace

y8960opllex::y8960opllex(ymfm_interface &intf)
	: m_address(0)
	, m_cymbal_phase(0)
	, m_phase_select(0)
	, m_fm(intf)
{
	m_fm.regs().set_bank_instrument_data(BANK_OPLL, &s_opll_instruments[0][0]);
	m_fm.regs().set_bank_instrument_data(BANK_OPLL_X, &s_opllx_instruments[0][0]);
	m_fm.regs().set_bank_instrument_data(BANK_OPLL_P, &s_opllp_instruments[0][0]);
	m_fm.regs().set_bank_instrument_data(BANK_VRC7, &s_vrc7_instruments[0][0]);
}

void y8960opllex::reset()
{
	m_fm.reset();
	m_cymbal_phase = 0;
	m_phase_select = 0;
}

void y8960opllex::save_restore(ymfm_saved_state &state)
{
	state.save_restore(m_address);
	state.save_restore(m_cymbal_phase);
	state.save_restore(m_phase_select);
	m_fm.save_restore(state);
}

void y8960opllex::write_address(uint8_t data)
{
	m_address = data;
	m_fm.regs().set_data_bus(data);
}

void y8960opllex::write_data(uint8_t data)
{
	m_fm.regs().set_data_bus(data);
	m_fm.write(m_address, data);
}

void y8960opllex::write(uint32_t offset, uint8_t data)
{
	switch (offset & 1)
	{
		case 0: write_address(data); break;
		case 1: write_data(data);    break;
	}
}

void y8960opllex::generate(output_data *output, uint32_t numsamples)
{
	opllex_registers &regs = m_fm.regs();

	for (uint32_t samp = 0; samp < numsamples; samp++, output++)
	{
		m_fm.clock(fm_engine::ALL_CHANNELS);

		output->clear();
		auto mix = [&](uint32_t chnum, int32_t value)
		{
			y8960_pan const pan = regs.ch_pan(chnum);
			output->data[0] += pan.apply_left(value);
			output->data[1] += pan.apply_right(value);
		};

		// the OPLL has a built-in 9-bit DAC, hence the shift by 5
		auto channel = [&](uint32_t chnum)
		{
			fm_engine::output_data result;
			m_fm.output(result.clear(), 5, 256, 1 << chnum);
			return result.data[0];
		};

		// HH は CYM より先に計算されるスロットなので、混ざる CYM の位相は
		// 1サンプル前のもの。さらに RTL は、HH の位相の bit5-1 だけを、混合が
		// 新しい位相に切り替わる前に正弦波の表へ渡す
		uint32_t const hihat_op = m_fm.debug_channel(7)->op_phase(0);
		uint32_t const cymbal_op = m_fm.debug_channel(8)->op_phase(1);
		uint32_t const noise = regs.hihat_noise();
		uint32_t const hihat = (hihat_phase(rhythm_phase_select(hihat_op, m_cymbal_phase), noise) & ~0x3e) |
			(hihat_phase(m_phase_select, noise) & 0x3e);
		m_cymbal_phase = cymbal_op;
		m_phase_select = rhythm_phase_select(hihat_op, cymbal_op);

		uint32_t const melody_channels = regs.rhythm_enable() ? 6 : 9;
		for (uint32_t chnum = 0; chnum < melody_channels; chnum++)
			mix(chnum, channel(chnum) * MELODY_LEVEL);

		if (regs.rhythm_enable())
		{
			uint32_t const am_offset = regs.lfo_am_offset(0);
			auto instrument = [&](uint32_t opnum, uint32_t phase)
			{
				return m_fm.debug_operator(opnum)->compute_volume(phase, am_offset) >> 5;
			};
			auto mix_rhythm = [&](uint32_t chnum, int32_t value)
			{
				y8960_pan const pan = regs.ch_pan(chnum);
				output->data[0] += pan.apply_left(value * RHYTHM_LEVEL) * 2;
				output->data[1] += pan.apply_right(value * RHYTHM_LEVEL) * 2;
			};

			mix_rhythm(6, channel(6) / 2);
			mix_rhythm(7, instrument(14, hihat));
			mix_rhythm(7, instrument(15, (0x100 << bitfield(hihat_op, 8)) ^ (regs.snare_noise() << 8)));
			mix_rhythm(8, instrument(16, m_fm.debug_channel(8)->op_phase(0)));
			mix_rhythm(8, instrument(17, opllex_registers::CYMBAL_PHASE | (m_phase_select << 9)));
		}

		output->clamp16();
	}
}

}
