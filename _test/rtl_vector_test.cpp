// rtl_vector_test.cpp
// 拡張OPLL部と拡張OPL2部に、Y8960 の RTL に与えたのと同じ書き込みをして、
// 出力が RTL の出力 (rtl_vectors.h) と標本ごとに一致することを確認する。
//
// 表にあるのは RTL と一致する区間だけで、ここを通ることは全体の一致を意味しない。
// 一致しない所とその大きさは doc/CHANGELOG.md に書いてある。
//
// 全件通れば終了コード 0。
#include "opl2ex.h"
#include "opllex.h"
#include "rtl_vectors.h"
#include <cstdio>
#include <cstdlib>

class NullInterface : public ymfm::ymfm_interface {};

static int g_fail = 0;

// 乱数の式は、RTL に同じ内容を読ませたときのもの
static void fill(std::vector<uint8_t>& memory, const RtlFill& f) {
    uint32_t s = 0x12345678u ^ f.base;
    for (uint32_t i = 0; i < f.size; ++i) {
        s = s * 1664525u + 1013904223u;
        memory[f.base + i] = static_cast<uint8_t>(s >> 24);
    }
}

template<typename Chip>
static void run(Chip& chip, const char* chipName, const RtlVector& v) {
    typename Chip::output_data out;
    size_t next = 0, wrong = 0;
    const uint32_t end = v.start + static_cast<uint32_t>(v.left.size());
    for (uint32_t t = 0; t < end; ++t) {
        for (; next < v.writes.size() && v.writes[next].at == t; ++next) {
            chip.write(0, v.writes[next].reg);
            chip.write(1, v.writes[next].value);
        }
        chip.generate(&out);
        if (t < v.start) continue;
        const uint32_t i = t - v.start;
        if (std::abs(out.data[0] - v.left[i]) > v.tolerance || std::abs(out.data[1] - v.right[i]) > v.tolerance) {
            if (wrong++ == 0)
                std::printf("       sample %u: L %d (RTL %d), R %d (RTL %d)\n", t, out.data[0], v.left[i], out.data[1], v.right[i]);
        }
    }
    const bool ok = wrong == 0 && !v.left.empty() && v.left.size() == v.right.size();
    std::printf("[%s] %s %s (%u of %u samples differ)\n", ok ? "OK" : "FAIL", chipName, v.name,
                static_cast<unsigned>(wrong), static_cast<unsigned>(v.left.size()));
    if (!ok) ++g_fail;
}

int main() {
    for (const RtlVector& v : kOpllexVectors) {
        NullInterface intf;
        ymfm::y8960opllex chip(intf);
        chip.reset();
        run(chip, "OPLLEX", v);
    }
    for (const RtlVector& v : kOpl2exVectors) {
        NullInterface intf;
        ymfm::y8960opl2ex chip(intf);
        chip.reset();
        std::vector<uint8_t> memory(ymfm::y8960_adpcm::MEMORY_SIZE, 0);
        for (const RtlFill& f : v.fills) fill(memory, f);
        chip.adpcm().set_regions({ { 0, ymfm::y8960_adpcm::MEMORY_SIZE, memory.data(), true } });
        run(chip, "OPL2EX", v);
    }
    std::printf("%s (%d failure%s of %u)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail, g_fail == 1 ? "" : "s",
                static_cast<unsigned>(kOpllexVectors.size() + kOpl2exVectors.size()));
    return g_fail ? 1 : 0;
}
