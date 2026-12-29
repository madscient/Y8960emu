#pragma once
//
// opl2ex.h
// Y8960 拡張OPL2部: YM3812相当(OPL2) + ADPCM-B + チャンネルごとの定位
//
// レジスタマップ (Y8960_Specifications.xlsx シート "OPL2+ADPCM" 準拠):
//   0x07-0x12     : ADPCM-B (0x0d、0x0e は廃止)
//   0x04, 0x08    : FM と ADPCM-B の両方が見る
//   0xF6-0xFE     : ch0-ch8 の定位 (y8960_pan.h)
//   0xFF          : ADPCM の定位
//   それ以外      : OPL2
//
// 仕様書に無い振る舞いと、仕様書と RTL が違う所は Y8960_Cartridge の RTL に
// 合わせてある。
//
// ymfm (Copyright (c) 2021, Aaron Giles, BSD 3-Clause License) のソースを基に
// した部分を含む。ライセンスの文面は extern/ymfm/LICENSE。
//
#include "ymfm.h"
#include "ymfm_fm.h"
#include "ymfm_opl.h"
#include "y8960_adpcm.h"
#include "y8960_pan.h"

namespace ymfm {

// ======================> opl2ex_registers
//
// ymfm::opl_registers_base<2> (ymfm_opl.h/.cpp) のフォーク。違うのは次の点。
//   - 定位のレジスタを持つ (0xF6-0xFF)
//   - 0x01 は WSE だけが効く (テストのビットは無い)
//   - CSM と NOTE-SEL は効かない
//   - KSL は 1 が 1.5dB/oct、2 が 3dB/oct (YM3812 は逆で、1 が 3dB/oct)
//   - リズムモードの ch6-8 は、0xB6-0xB8 の KEY ON と、サステインの保持 (EGT) が効かない
//
class opl2ex_registers : public fm_registers_base
{
public:
	static constexpr uint32_t OUTPUTS = 1;
	static constexpr uint32_t CHANNELS = 9;
	static constexpr uint32_t ALL_CHANNELS = (1 << CHANNELS) - 1;
	static constexpr uint32_t OPERATORS = CHANNELS * 2;
	static constexpr uint32_t WAVEFORMS = 4;
	static constexpr uint32_t REGISTERS = 0x100;
	static constexpr uint32_t REG_MODE = 0x04;
	static constexpr uint32_t DEFAULT_PRESCALE = 4;
	static constexpr uint32_t EG_CLOCK_DIVIDER = 1;
	static constexpr uint32_t CSM_TRIGGER_MASK = 0;
	static constexpr uint8_t STATUS_TIMERA = 0x40;
	static constexpr uint8_t STATUS_TIMERB = 0x20;
	static constexpr uint8_t STATUS_BUSY = 0;
	static constexpr uint8_t STATUS_IRQ = 0x80;

	static constexpr uint32_t PAN_REG_BASE = 0xf6;
	static constexpr uint32_t PAN_REG_ADPCM = 0xff;

	// constructor
	opl2ex_registers();

	// reset to initial state
	void reset();

	// save/restore
	void save_restore(ymfm_saved_state &state);

	// map channel number to register offset
	static constexpr uint32_t channel_offset(uint32_t chnum)
	{
		assert(chnum < CHANNELS);
		return chnum;
	}

	// map operator number to register offset
	static constexpr uint32_t operator_offset(uint32_t opnum)
	{
		assert(opnum < OPERATORS);
		return opnum + 2 * (opnum / 6);
	}

	// return an array of operator indices for each channel
	struct operator_mapping { uint32_t chan[CHANNELS]; };
	void operator_map(operator_mapping &dest) const;

	// read back a register
	uint8_t read(uint16_t index) const { return m_regdata[index]; }

	// handle writes to the register array
	bool write(uint16_t index, uint8_t data, uint32_t &chan, uint32_t &opmask);

	// clock the noise and LFO, if present, returning LFO PM value
	int32_t clock_noise_and_lfo();

	// return the AM offset from LFO for the given channel
	uint32_t lfo_am_offset(uint32_t choffs) const { return m_lfo_am; }

	// ノイズの出力。シフトレジスタは1サンプルに18段進み、SD は HH の3段後の値を使う
	uint32_t noise_state() const { return hihat_noise(); }
	uint32_t hihat_noise() const { return bitfield(~m_noise_lfsr, 3); }
	uint32_t snare_noise() const { return bitfield(~m_noise_lfsr, 0); }

	// caching helpers
	void cache_operator_data(uint32_t choffs, uint32_t opoffs, opdata_cache &cache);

	// compute the phase step, given a PM value
	uint32_t compute_phase_step(uint32_t choffs, uint32_t opoffs, opdata_cache const &cache, int32_t lfo_raw_pm);

	// log a key-on event
	std::string log_keyon(uint32_t choffs, uint32_t opoffs) { return ""; }

	// system-wide registers
	uint32_t waveform_enable() const                 { return byte(0x01, 5, 1); }
	uint32_t timer_a_value() const                   { return byte(0x02, 0, 8) * 4; } // 8->10 bits
	uint32_t timer_b_value() const                   { return byte(0x03, 0, 8); }
	uint32_t status_mask() const                     { return byte(0x04, 0, 8) & 0x78; }
	uint32_t irq_reset() const                       { return byte(0x04, 7, 1); }
	uint32_t reset_timer_b() const                   { return byte(0x04, 7, 1) | byte(0x04, 5, 1); }
	uint32_t reset_timer_a() const                   { return byte(0x04, 7, 1) | byte(0x04, 6, 1); }
	uint32_t enable_timer_b() const                  { return 1; }
	uint32_t enable_timer_a() const                  { return 1; }
	uint32_t load_timer_b() const                    { return byte(0x04, 1, 1); }
	uint32_t load_timer_a() const                    { return byte(0x04, 0, 1); }
	uint32_t csm() const                             { return 0; }
	uint32_t lfo_am_depth() const                    { return byte(0xbd, 7, 1); }
	uint32_t lfo_pm_depth() const                    { return byte(0xbd, 6, 1); }
	uint32_t rhythm_enable() const                   { return byte(0xbd, 5, 1); }

	// per-channel registers
	uint32_t ch_block_freq(uint32_t choffs) const    { return (byte(0xb0, 0, 5, choffs) << 8) | byte(0xa0, 0, 8, choffs); }
	uint32_t ch_feedback(uint32_t choffs) const      { return byte(0xc0, 1, 3, choffs); }
	uint32_t ch_algorithm(uint32_t choffs) const     { return byte(0xc0, 0, 1, choffs); }
	uint32_t ch_output_any(uint32_t choffs) const    { return 1; }
	uint32_t ch_output_0(uint32_t choffs) const      { return 1; }
	uint32_t ch_output_1(uint32_t choffs) const      { return 0; }
	uint32_t ch_output_2(uint32_t choffs) const      { return 0; }
	uint32_t ch_output_3(uint32_t choffs) const      { return 0; }
	y8960_pan ch_pan(uint32_t choffs) const          { return y8960_pan::from_register(m_regdata[PAN_REG_BASE + choffs]); }
	y8960_pan adpcm_pan() const                      { return y8960_pan::from_register(m_regdata[PAN_REG_ADPCM]); }

	// per-operator registers
	uint32_t op_lfo_am_enable(uint32_t opoffs) const { return byte(0x20, 7, 1, opoffs); }
	uint32_t op_lfo_pm_enable(uint32_t opoffs) const { return byte(0x20, 6, 1, opoffs); }
	uint32_t op_eg_sustain(uint32_t opoffs) const    { return byte(0x20, 5, 1, opoffs); }
	uint32_t op_ksr(uint32_t opoffs) const           { return byte(0x20, 4, 1, opoffs); }
	uint32_t op_multiple(uint32_t opoffs) const      { return byte(0x20, 0, 4, opoffs); }
	uint32_t op_ksl(uint32_t opoffs) const           { return byte(0x40, 6, 2, opoffs); }
	uint32_t op_total_level(uint32_t opoffs) const   { return byte(0x40, 0, 6, opoffs); }
	uint32_t op_attack_rate(uint32_t opoffs) const   { return byte(0x60, 4, 4, opoffs); }
	uint32_t op_decay_rate(uint32_t opoffs) const    { return byte(0x60, 0, 4, opoffs); }
	uint32_t op_sustain_level(uint32_t opoffs) const { return byte(0x80, 4, 4, opoffs); }
	uint32_t op_release_rate(uint32_t opoffs) const  { return byte(0x80, 0, 4, opoffs); }
	uint32_t op_waveform(uint32_t opoffs) const      { return waveform_enable() ? byte(0xe0, 0, 2, opoffs) : 0; }

private:
	// return a bitfield extracted from a byte
	uint32_t byte(uint32_t offset, uint32_t start, uint32_t count, uint32_t extra_offset = 0) const
	{
		return bitfield(m_regdata[offset + extra_offset], start, count);
	}

	// helper to determine if the this channel is an active rhythm channel
	bool is_rhythm(uint32_t choffs) const
	{
		return rhythm_enable() && choffs >= 6;
	}

	// internal state
	uint16_t m_lfo_am_counter;            // LFO AM counter
	uint16_t m_lfo_pm_counter;            // LFO PM counter
	uint32_t m_noise_lfsr;                // 23-bit noise LFSR state
	uint8_t m_lfo_am;                     // current LFO AM value
	uint8_t m_regdata[REGISTERS];         // register data
	uint16_t m_waveform[WAVEFORMS][WAVEFORM_LENGTH]; // waveforms
};

// 演算子の出力の桁を RTL に合わせる
template<> int32_t fm_operator<opl2ex_registers>::compute_volume(uint32_t phase, uint32_t am_offset) const;


// ======================> y8960opl2ex

class y8960opl2ex
{
public:
	using fm_engine = fm_engine_base<opl2ex_registers>;
	using output_data = ymfm_output<2>;             // L / R
	static constexpr uint32_t OUTPUTS = 2;

	// constructor
	y8960opl2ex(ymfm_interface &intf);

	// pass-through helpers
	uint32_t sample_rate(uint32_t input_clock) const { return m_fm.sample_rate(input_clock); }
	void invalidate_caches() { m_fm.invalidate_caches(); }
	y8960_adpcm &adpcm() { return m_adpcm; }

	// reset
	void reset();

	// write access
	void write_address(uint8_t data);
	void write_data(uint8_t data);
	void write(uint32_t offset, uint8_t data);

	// generate samples of sound; FM の1チャンネルの最大は 4084、リズムがその2倍
	void generate(output_data *output, uint32_t numsamples = 1);

protected:
	// internal state
	uint8_t m_address;               // address register
	uint32_t m_hihat_phase;          // 1サンプル前のハイハットの位相
	uint32_t m_cymbal_phase[2];      // 1サンプル前と2サンプル前のトップシンバルの位相
	fm_engine m_fm;                  // core FM engine
	y8960_adpcm m_adpcm;             // ADPCM-B
};

}
