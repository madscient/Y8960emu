// stream_test.cpp
// 回帰テスト: generate() をどう区切って呼んでも、同じ波形が途切れずに出ることを
// 確認する。
//
//   chunk : 1回でまとめて生成した波形と、いろいろな長さに区切った波形が一致する
//   pitch : 区切って生成した1秒の正弦波の周期の数が、レジスタの値から計算した
//           周波数に合う (区切りの境で標本を捨てると高くなる)
//
// 全件通れば終了コード 0。
#include "FmEngine.h"
#include "test_clocks.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

static int g_fail = 0;

static void sine(FmEngine& eng, uint32_t id, bool opll) {
    static const uint8_t kOpl2[][2] = {
        { 0x20, 0x21 }, { 0x40, 0x3F }, { 0x60, 0xFF }, { 0x80, 0x0F },
        { 0x23, 0x21 }, { 0x43, 0x00 }, { 0x63, 0xF0 }, { 0x83, 0x0F },
        { 0xA0, 0x44 }, { 0xB0, 0x32 } };                   // F-Number 244h、ブロック 4
    static const uint8_t kOpll[][2] = {
        { 0x00, 0x21 }, { 0x01, 0x21 }, { 0x02, 0x3F }, { 0x03, 0x00 },
        { 0x04, 0xF0 }, { 0x05, 0xF0 }, { 0x06, 0x0F }, { 0x07, 0x0F },
        { 0x10, 0x22 }, { 0x30, 0x00 }, { 0x20, 0x19 } };   // F-Number 122h、ブロック 4
    if (opll) for (const auto& w : kOpll) eng.write(id, w[0], w[1]);
    else      for (const auto& w : kOpl2) eng.write(id, w[0], w[1]);
}

// F-Number * 2^(ブロック - 20) * クロック / 72 (OPL2)。上の2組はどちらも同じ高さ
static const double kFrequency = 0x244 * std::pow(2.0, 4 - 20) * (kTestClock / 72.0);

// chunks を順に繰り返して count サンプルを生成し、L 側を返す
static std::vector<float> render(const char* chip, uint32_t rate, uint32_t count, const std::vector<uint32_t>& chunks) {
    FmEngine eng(rate);
    const uint32_t id = eng.addChipByName(chip, kTestClock);
    sine(eng, id, chip[3] == 'L');
    std::vector<float> l(count), r(count);
    size_t k = 0;
    for (uint32_t pos = 0; pos < count; ++k) {
        const uint32_t n = std::min(chunks[k % chunks.size()], count - pos);
        eng.generate(l.data() + pos, r.data() + pos, n);
        pos += n;
    }
    return l;
}

static uint32_t cycles(const std::vector<float>& v) {
    uint32_t n = 0;
    for (size_t i = 1; i < v.size(); ++i) n += v[i - 1] < 0.0f && v[i] >= 0.0f;
    return n;
}

int main() {
    const std::vector<std::vector<uint32_t>> splits = { { 1 }, { 64 }, { 257 }, { 480 }, { 1, 2, 3, 500, 7 } };
    for (const char* chip : { "OPL2EX", "OPLLEX" }) {
        // 49715 はどちらのチップのネイティブレートとも等しい
        for (uint32_t rate : { 22050u, 44100u, 48000u, 49715u, 96000u, 192000u }) {
            const std::vector<float> whole = render(chip, rate, rate, { rate });
            size_t same = 0;
            bool   pitch = true;
            uint32_t worst = 0;
            for (const auto& s : splits) {
                const std::vector<float> v = render(chip, rate, rate, s);
                same += v == whole;
                const uint32_t n = cycles(v);
                if (std::fabs(n - kFrequency) > 1.5) { pitch = false; worst = n; }
            }
            const bool ok = same == splits.size() && pitch && cycles(whole) > 0;
            std::printf("[%s] %s %6u Hz: %u of %u splits match, %u cycles (expect %.1f)%s",
                        ok ? "OK" : "FAIL", chip, rate, static_cast<unsigned>(same),
                        static_cast<unsigned>(splits.size()), cycles(whole), kFrequency, pitch ? "\n" : "");
            if (!pitch) std::printf(", split %u\n", worst);
            if (!ok) ++g_fail;
        }
    }
    std::printf("%s (%d failure%s)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
