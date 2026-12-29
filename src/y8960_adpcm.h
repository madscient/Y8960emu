#pragma once
//
// y8960_adpcm.h
// Y8960 拡張OPL2部の ADPCM-B
//
// madscient/DSAemuEngine (MIT License) の src/y8960/Y8960Opl2exAdpcm.{h,c}
// (コミット d539f31) を C++ に移したもの。動作は Y8960_Cartridge の RTL を
// 追ったもので、RTL のコードは含まない。
//
#include <array>
#include <cstdint>
#include <vector>

namespace ymfm {

class y8960_adpcm
{
public:
	// アドレス空間は 256KB
	static constexpr uint32_t MEMORY_SIZE = 0x40000;

	// サンプルメモリの1区画。[base, base + size) が data[0 .. size) にあたる
	struct region
	{
		uint32_t base;
		uint32_t size;
		uint8_t *data;
		bool writable;
	};

	static constexpr uint8_t STATUS_PCM_BSY = 0x01;
	static constexpr uint8_t STATUS_BUF_RDY = 0x08;
	static constexpr uint8_t STATUS_EOS     = 0x10;

	y8960_adpcm() { reset(); }

	// reset (サンプルメモリの割り当ては残る)
	void reset();

	// レジスタ 0x07-0x12
	void write(uint32_t regnum, uint8_t data);

	// レジスタ 0x04: IRQ のリセットなら reset_status、それ以外は write_flag_control
	void write_flag_control(uint8_t data);
	void reset_status();

	// レジスタ 0x0F の読み出し
	uint8_t read_data();

	// EOS、BUF_RDY、PCM BSY (0x04 のマスクを掛ける前)
	uint8_t status() const;

	// 1サンプル (クロック / 72) 進めて、16bit の出力を返す
	int32_t generate();

	// どの区画にも入らないアドレスは、読むと 0、書くと捨てる
	void set_regions(std::vector<region> regions) { m_regions = std::move(regions); }

private:
	static constexpr uint32_t LPF_TAPS = 25;

	uint8_t read_memory(uint32_t address) const;
	void write_memory(uint32_t address, uint8_t data);
	uint32_t memory_address(uint32_t address) const { return address & (m_ram64k ? 0xffff : MEMORY_SIZE - 1); }
	uint32_t start_address() const { return uint32_t(m_start_reg) << 2; }
	uint32_t stop_address() const { return (uint32_t(m_stop_reg) << 2) | 3; }
	bool playing() const { return m_start && !m_rec; }
	// 何も動いていない間と、CPU がサンプルメモリを触る間は、BUF_RDY が 1 のまま
	bool buf_rdy_held() const { return !m_start && (m_memory_data || !m_rec); }

	void clear_decoder();
	void decode(uint32_t nibble);
	uint32_t fetch_nibble();
	void end_of_sample();
	void stop_playback();
	void step_playback();
	int32_t lowpass(int32_t in);

	std::vector<region> m_regions;

	// registers
	bool m_start, m_rec, m_memory_data, m_repeat, m_sp_off; // 07h
	bool m_rom, m_ram64k;                                   // 08h
	uint16_t m_start_reg;                                   // 09h-0Ah
	uint16_t m_stop_reg;                                    // 0Bh-0Ch
	uint8_t m_data;                                         // 0Fh
	uint16_t m_delta_n;                                     // 10h-11h
	uint8_t m_volume;                                       // 12h

	// PCM BSY は START ではなく、最後に 07h へ書いた b7 をそのまま返す
	bool m_eos, m_buf_rdy, m_pcm_bsy;

	// CPU からのサンプルメモリのアクセス
	uint32_t m_mem_ptr;
	uint8_t m_read_delay;

	// playback
	uint32_t m_accum;       // DELTA-N の累算器 (16bit)
	bool m_advance;
	bool m_active;
	bool m_restart;
	bool m_decoder_cleared;
	bool m_end_latched;     // EOS は、これが 0 から 1 になるときだけ立つ
	uint32_t m_position;    // ニブル単位
	uint8_t m_cpu_byte;

	// decoder and interpolator
	int32_t m_value, m_step, m_prev_value;

	std::array<int32_t, LPF_TAPS> m_lpf;
	uint32_t m_lpf_pos;
};

}
