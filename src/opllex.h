#pragma once
//
// opllex.h
// Y8960 拡張OPLL部: YM2413相当(OPLL) + チャンネルごとのプリセット音色バンクと定位
//   (OPLL / OPLL-X / OPLL-P / VRC7 をチャンネルごとに同時に選択できる)
//
// レジスタマップ (Y8960_Specifications.xlsx シート "OPLL-EX" 準拠):
//   0x00-0x3F : 標準OPLL(YM2413)レジスタ
//   0x40-0x48 : ch0-ch8 のROM音色バンク (b1-b0=BANK)
//   0x50-0x58 : ch0-ch8 の定位 (y8960_pan.h)
//
// 仕様書に無い振る舞いは Y8960_Cartridge の RTL に合わせてある。
//
// ymfm::opll_registers は音色テーブルをチップ全体で1つしか持たず、内部状態が
// private なので継承もできない。そのため opll_registers をフォークした
// opllex_registers を置き、cache_operator_data() がチャンネルの選んでいる
// バンクを参照する。
//
// ymfm (Copyright (c) 2021, Aaron Giles, BSD 3-Clause License) のソースを基に
// した部分を含む。ライセンスの文面は extern/ymfm/LICENSE。
//
#include "ymfm.h"
#include "ymfm_fm.h"
#include "ymfm_opl.h"
#include "y8960_pan.h"

namespace ymfm {

// ======================> opllex_registers
//
// ymfm::opll_registers (ymfm_opl.h/.cpp) のフォーク。違うのは次の点。
//   - 音色テーブルをバンクの数だけ持ち、チャンネルごとに選ぶ (0x40-0x48)
//   - 定位のレジスタを持つ (0x50-0x58)
//   - YM2420 のレジスタ配置を持たない
//   - メロディとリズムを別の出力に分けない。y8960opllex が1チャンネルずつ取り出す
//
class opllex_registers : public fm_registers_base
{
public:
	static constexpr uint32_t OUTPUTS = 1;
	static constexpr uint32_t CHANNELS = 9;
	static constexpr uint32_t ALL_CHANNELS = (1 << CHANNELS) - 1;
	static constexpr uint32_t OPERATORS = CHANNELS * 2;
	static constexpr uint32_t WAVEFORMS = 2;
	static constexpr uint32_t REGISTERS = 0x60;
	// OPLL にタイマのレジスタは無い。どのレジスタにも当たらない番地にしておく
	static constexpr uint32_t REG_MODE = 0xffff;
	static constexpr uint32_t DEFAULT_PRESCALE = 4;
	static constexpr uint32_t EG_CLOCK_DIVIDER = 1;
	static constexpr uint32_t CSM_TRIGGER_MASK = 0;
	static constexpr bool EG_HAS_DEPRESS = true;
	static constexpr bool EG_LOW_PRECISION = true;
	static constexpr bool MODULATOR_DELAY = true;
	static constexpr uint8_t STATUS_TIMERA = 0;
	static constexpr uint8_t STATUS_TIMERB = 0;
	static constexpr uint8_t STATUS_BUSY = 0;
	static constexpr uint8_t STATUS_IRQ = 0;

	// 1バンクあたりの音色データ (15melody + 3rhythm) * 8byte
	static constexpr uint32_t INSTDATA_SIZE = 0x90;

	static constexpr uint32_t BANK_COUNT    = 4;     // OPLL / OPLL-X / OPLL-P / VRC7
	static constexpr uint32_t BANK_REG_BASE = 0x40;
	static constexpr uint32_t PAN_REG_BASE  = 0x50;

	// constructor
	opllex_registers();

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
		return opnum;
	}

	// return an array of operator indices for each channel
	struct operator_mapping { uint32_t chan[CHANNELS]; };
	void operator_map(operator_mapping &dest) const;

	// there are only 9 channels, but the chip also responds to the remaining
	// addresses of each group: 9-F reach channels 0-6. The added groups at 40
	// and 50 are decoded in the same way
	static constexpr uint32_t decode_address(uint32_t index)
	{
		return (index >= 0x10 && (index & 0x0f) >= CHANNELS) ? index - CHANNELS : index;
	}

	// handle writes to the register array
	bool write(uint16_t index, uint8_t data, uint32_t &chan, uint32_t &opmask);

	// note a byte written to either port, for eg_timer_input()
	void set_data_bus(uint8_t data) { m_data_bus = data; }

	// clock the noise and LFO, if present, returning LFO PM value
	int32_t clock_noise_and_lfo();

	// return the AM offset from LFO for the given channel
	uint32_t lfo_am_offset(uint32_t choffs) const { return m_lfo_am; }

	// ノイズの出力。シフトレジスタは1サンプルに18段進み、SD は HH の3段後の値を使う
	uint32_t noise_state() const { return hihat_noise(); }
	uint32_t hihat_noise() const { return bitfield(~m_noise_lfsr, 22); }
	uint32_t snare_noise() const { return bitfield(~m_noise_lfsr, 19); }

	// caching helpers
	void cache_operator_data(uint32_t choffs, uint32_t opoffs, opdata_cache &cache);

	// compute the phase step, given a PM value
	uint32_t compute_phase_step(uint32_t choffs, uint32_t opoffs, opdata_cache const &cache, int32_t lfo_raw_pm);

	// log a key-on event
	std::string log_keyon(uint32_t choffs, uint32_t opoffs) { return ""; }

	// バンク別プリセットテーブルの設定 (各 INSTDATA_SIZE バイト)
	void set_bank_instrument_data(uint32_t bank, uint8_t const *data)
	{
		assert(bank < BANK_COUNT);
		std::copy_n(data, INSTDATA_SIZE, &m_bank_instdata[bank][0]);
	}

	// system-wide registers
	uint32_t rhythm_enable() const                   { return byte(0x0e, 5, 1); }
	uint32_t eg_bypass() const                       { return byte(0x0f, 0, 1); }
	uint32_t lfo_noise_hold() const                  { return byte(0x0f, 1, 1); }
	uint32_t phase_reset() const                     { return byte(0x0f, 2, 1); }
	uint32_t lfo_fast() const                        { return byte(0x0f, 3, 1); }
	uint32_t eg_timer_hold() const                   { return byte(0x0f, 3, 1); }
	uint32_t eg_timer_input() const                  { return bitfield(m_data_bus, 2); }
	uint32_t timer_a_value() const                   { return 0; }
	uint32_t timer_b_value() const                   { return 0; }
	uint32_t reset_timer_b() const                   { return 0; }
	uint32_t reset_timer_a() const                   { return 0; }
	uint32_t enable_timer_b() const                  { return 0; }
	uint32_t enable_timer_a() const                  { return 0; }
	uint32_t load_timer_b() const                    { return 0; }
	uint32_t load_timer_a() const                    { return 0; }
	uint32_t csm() const                             { return 0; }

	// per-channel registers
	uint32_t ch_block_freq(uint32_t choffs) const    { return (byte(0x20, 0, 4, choffs) << 8) | byte(0x10, 0, 8, choffs); }
	uint32_t ch_sustain(uint32_t choffs) const       { return byte(0x20, 5, 1, choffs); }
	uint32_t ch_total_level(uint32_t choffs) const   { return instchbyte(0x02, 0, 6, choffs); }
	uint32_t ch_feedback(uint32_t choffs) const      { return instchbyte(0x03, 0, 3, choffs); }
	uint32_t ch_algorithm(uint32_t choffs) const     { return 0; }
	uint32_t ch_instrument(uint32_t choffs) const    { return byte(0x30, 4, 4, choffs); }
	uint32_t ch_output_any(uint32_t choffs) const    { return 1; }
	uint32_t ch_output_0(uint32_t choffs) const      { return 1; }
	uint32_t ch_output_1(uint32_t choffs) const      { return 0; }
	uint32_t ch_output_2(uint32_t choffs) const      { return 0; }
	uint32_t ch_output_3(uint32_t choffs) const      { return 0; }
	uint32_t ch_bank(uint32_t choffs) const          { return byte(BANK_REG_BASE, 0, 2, choffs); }
	y8960_pan ch_pan(uint32_t choffs) const          { return y8960_pan::from_register(m_regdata[PAN_REG_BASE + choffs]); }

	// per-operator registers
	uint32_t op_lfo_am_enable(uint32_t opoffs) const { return instopbyte(0x00, 7, 1, opoffs); }
	uint32_t op_lfo_pm_enable(uint32_t opoffs) const { return instopbyte(0x00, 6, 1, opoffs); }
	uint32_t op_eg_sustain(uint32_t opoffs) const    { return instopbyte(0x00, 5, 1, opoffs); }
	uint32_t op_ksr(uint32_t opoffs) const           { return instopbyte(0x00, 4, 1, opoffs); }
	uint32_t op_multiple(uint32_t opoffs) const      { return instopbyte(0x00, 0, 4, opoffs); }
	uint32_t op_ksl(uint32_t opoffs) const           { return instopbyte(0x02, 6, 2, opoffs); }
	uint32_t op_waveform(uint32_t opoffs) const      { return instchbyte(0x03, 3 + bitfield(opoffs, 0), 1, opoffs >> 1); }
	uint32_t op_attack_rate(uint32_t opoffs) const   { return instopbyte(0x04, 4, 4, opoffs); }
	uint32_t op_decay_rate(uint32_t opoffs) const    { return instopbyte(0x04, 0, 4, opoffs); }
	uint32_t op_sustain_level(uint32_t opoffs) const { return instopbyte(0x06, 4, 4, opoffs); }
	uint32_t op_release_rate(uint32_t opoffs) const  { return instopbyte(0x06, 0, 4, opoffs); }
	uint32_t op_volume(uint32_t opoffs) const        { return byte(0x30, 4 * bitfield(~opoffs, 0), 4, opoffs >> 1); }

	// a modulator's phase is reset by its carrier's attack instead of its own;
	// in rhythm mode, the operators of channels 7 and 8 are separate instruments
	uint32_t op_phase_sync(uint32_t opoffs) const    { return bitfield(opoffs, 0) == 0 && !(rhythm_enable() && (opoffs >> 1) >= 7); }

private:
	// return a bitfield extracted from a byte
	uint32_t byte(uint32_t offset, uint32_t start, uint32_t count, uint32_t extra_offset = 0) const
	{
		return bitfield(m_regdata[offset + extra_offset], start, count);
	}

	// helpers to read from instrument channel/operator data
	uint32_t instchbyte(uint32_t offset, uint32_t start, uint32_t count, uint32_t choffs) const { return bitfield(m_chinst[choffs][offset], start, count); }
	uint32_t instopbyte(uint32_t offset, uint32_t start, uint32_t count, uint32_t opoffs) const { return bitfield(m_opinst[opoffs][offset], start, count); }

	// internal state
	uint16_t m_lfo_am_counter;            // LFO AM counter
	uint16_t m_lfo_pm_counter;            // LFO PM counter
	uint32_t m_noise_lfsr;                // 23-bit noise LFSR state
	uint8_t m_lfo_am;                     // current LFO AM value
	uint8_t m_data_bus;                   // last byte written to either port
	uint8_t const *m_chinst[CHANNELS];    // pointer to instrument data for each channel
	uint8_t const *m_opinst[OPERATORS];   // pointer to instrument data for each operator
	uint8_t m_regdata[REGISTERS];         // register data
	uint8_t m_bank_instdata[BANK_COUNT][INSTDATA_SIZE]; // instrument data for each bank
	uint16_t m_waveform[WAVEFORMS][WAVEFORM_LENGTH]; // waveforms
};

// the 7-bit envelope has its own code, as in ymfm_opl.cpp
template<> void fm_operator<opllex_registers>::clock_envelope(uint32_t env_counter, bool);

// 演算子の出力の桁を RTL に合わせる
template<> int32_t fm_operator<opllex_registers>::compute_volume(uint32_t phase, uint32_t am_offset) const;


// ======================> y8960opllex
//
// opllex_registers を使う OPLL チップ本体。
//
class y8960opllex
{
public:
	using fm_engine = fm_engine_base<opllex_registers>;
	using output_data = ymfm_output<2>;             // L / R
	static constexpr uint32_t OUTPUTS = 2;

	enum preset_bank : uint8_t {
		BANK_OPLL   = 0,   // YM2413 標準プリセット
		BANK_OPLL_X = 1,   // YM2423 (OPLL-X) 相当
		BANK_OPLL_P = 2,   // YMF281 (OPLL-P) 相当
		BANK_VRC7   = 3,   // DS1001 (VRC7)   相当
	};

	// constructor
	y8960opllex(ymfm_interface &intf);

	// バンク別プリセットテーブルの差し替え (ストリーム開始前に呼ぶこと)。
	// 差し替えなければ、コンストラクタが設定した opllex.cpp のデータで鳴る。
	void set_bank_instrument_data(preset_bank bank, uint8_t const *data)
	{
		m_fm.regs().set_bank_instrument_data(static_cast<uint32_t>(bank), data);
	}

	// pass-through helpers
	uint32_t sample_rate(uint32_t input_clock) const { return m_fm.sample_rate(input_clock); }
	void invalidate_caches() { m_fm.invalidate_caches(); }

	// reset
	void reset();

	// save/restore
	void save_restore(ymfm_saved_state &state);

	// write access
	void write_address(uint8_t data);
	void write_data(uint8_t data);
	void write(uint32_t offset, uint8_t data);

	// generate samples of sound; 1チャンネルの最大は、メロディが 3825、リズムがその2倍
	void generate(output_data *output, uint32_t numsamples = 1);

protected:
	// internal state
	uint8_t m_address;               // address register
	uint32_t m_cymbal_phase;         // 1サンプル前のトップシンバルの位相
	uint32_t m_phase_select;         // 1サンプル前の HH と CYM の位相の混合
	fm_engine m_fm;                  // core FM engine
};

}
