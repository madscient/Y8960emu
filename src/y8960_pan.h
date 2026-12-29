#pragma once
//
// y8960_pan.h
// Y8960 のステレオ定位 (OPLLEX の 0x50-0x58、OPL2EX の 0xF6-0xFF)
//
// 仕様書が決めているのは 1 が左端、128 が中央、255 が右端、リセット後が 128 で
// あることだけ。間を等パワーでつなぐこと、0 を 1 と同じに扱うこと、倍率を
// 1/256 刻みに丸めることは、Y8960_Cartridge の RTL (pan_lut) に合わせてある。
//
#include <array>
#include <cmath>
#include <cstdint>

namespace ymfm {

struct y8960_pan
{
	static constexpr uint8_t CENTER = 128;

	// 倍率。256 が 1.0
	int32_t left;
	int32_t right;

	static y8960_pan from_register(uint8_t value)
	{
		static std::array<y8960_pan, 256> const s_table = make_table();
		return s_table[value];
	}

	// value を左右の倍率で振り分ける。端数は RTL と同じく負の側へ切り捨てる
	int32_t apply_left(int32_t value) const { return (value * left) >> 8; }
	int32_t apply_right(int32_t value) const { return (value * right) >> 8; }

private:
	static std::array<y8960_pan, 256> make_table()
	{
		constexpr double half_pi = 1.57079632679489661923;
		std::array<y8960_pan, 256> table{};
		for (int index = 0; index < 256; index++)
		{
			double const theta = double((index == 0 ? 1 : index) - 1) / 254.0 * half_pi;
			table[index].left = int32_t(std::lround(256.0 * std::cos(theta)));
			table[index].right = int32_t(std::lround(256.0 * std::sin(theta)));
		}
		return table;
	}
};

}
