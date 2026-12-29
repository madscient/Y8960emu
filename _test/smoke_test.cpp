// smoke_test.cpp
// FmEngineApi 経由でY8960拡張2チップを一通り操作し、DLL がエクスポートする
// 関数をすべて呼んで、仕様どおりに応答することを確認する。
// 仕様に定めの無い所は、同じチップ名を提供する DSAemuEngine と同じ応答を
// 期待値にしてある。
//
// 全件通れば終了コード 0。
#include "FmEngineApi.h"
#include "test_clocks.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static constexpr uint32_t kRate = 48000;
static constexpr uint32_t kNoChip = 1000;

static int  g_fail = 0;
static char msg[256];

static void check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++g_fail;
}

static bool streq(const char* a, const char* b) {
    return a && b && std::strcmp(a, b) == 0;
}

static float peak(const std::vector<float>& v) {
    float p = 0.0f;
    for (float x : v) p = std::fmax(p, std::fabs(x));
    return p;
}

static float maxAbsDiff(const std::vector<float>& a, const std::vector<float>& b) {
    float d = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) d = std::fmax(d, std::fabs(a[i] - b[i]));
    return d;
}

struct Stereo { std::vector<float> l, r; };

static Stereo generate(FmEngineHandle eng, uint32_t samples) {
    Stereo s{ std::vector<float>(samples), std::vector<float>(samples) };
    check(FmEngine_Generate(eng, s.l.data(), s.r.data(), samples) == FM_OK, "Generate");
    return s;
}

struct RegValue { uint8_t reg, value; };

static void write(FmEngineHandle eng, uint32_t id, std::initializer_list<RegValue> writes) {
    for (const RegValue& w : writes)
        if (FmEngine_Write(eng, id, w.reg, w.value, 0) != FM_OK) check(false, "Write");
}

// 自分だけのエンジンに1チップを載せて使う
class OneChip {
public:
    explicit OneChip(const char* name) : eng(FmEngine_Create(kRate)) {
        check(FmEngine_AddChip(eng, name, kTestClock, &id) == FM_OK, name);
    }
    ~OneChip() { FmEngine_Destroy(eng); }
    OneChip(const OneChip&) = delete;
    OneChip& operator=(const OneChip&) = delete;

    FmResult setMemory(const std::vector<uint8_t>& data) {
        return FmEngine_SetMemory(eng, id, "ADPCM_B", data.data(), static_cast<uint32_t>(data.size()));
    }
    FmResult map(uint32_t base, std::vector<uint8_t>& data, FmMemoryAccess access) {
        return FmEngine_SetMemoryEx(eng, id, "ADPCM_B", base, data.data(),
                                    static_cast<uint32_t>(data.size()), access);
    }
    FmResult unmap(uint32_t base, uint32_t size) {
        return FmEngine_SetMemoryEx(eng, id, "ADPCM_B", base, nullptr, size, FM_ACCESS_ROM);
    }

    // ADPCM-B で、メモリの先頭から 1024 バイトを1回鳴らした L 側
    std::vector<float> play() {
        write(eng, id, {
            { 0x08, 0x00 },
            { 0x09, 0x00 }, { 0x0A, 0x00 },  // 開始番地 (4バイト単位)
            { 0x0B, 0xFF }, { 0x0C, 0x00 },  // 終了番地
            { 0x10, 0x00 }, { 0x11, 0x40 },  // DELTA-N
            { 0x12, 0xFF },                  // レベル
            { 0x07, 0xA0 },                  // START | MEMDATA
        });
        return generate(eng, 9600).l;
    }

    // チップに、レジスタ経由でメモリの先頭へ data を書かせる
    void writeByChip(const std::vector<uint8_t>& data) {
        write(eng, id, {
            { 0x08, 0x00 },
            { 0x09, 0x00 }, { 0x0A, 0x00 },
            { 0x0B, 0xFF }, { 0x0C, 0xFF },
            { 0x07, 0x60 },                  // REC | MEMDATA
        });
        for (uint8_t b : data) write(eng, id, { { 0x0F, b } });
        write(eng, id, { { 0x07, 0x00 } });
    }

    FmEngineHandle eng;
    uint32_t       id = kNoChip;
};

static void testQuery() {
    check(FmEngine_Inquiry(nullptr) == 2 &&
          streq(FmEngine_GetSupportedChip(nullptr, 0), "OPL2EX") &&
          streq(FmEngine_GetSupportedChip(nullptr, 1), "OPLLEX") &&
          FmEngine_GetSupportedChip(nullptr, 2) == nullptr,
          "Inquiry / GetSupportedChip list OPL2EX and OPLLEX without an engine");

    FmEngineHandle eng = FmEngine_Create(kRate);
    check(eng && FmEngine_GetSampleRate(eng) == kRate, "Create(48000)");
    FmEngine_Destroy(eng);

    eng = FmEngine_Create(0);
    check(FmEngine_GetSampleRate(eng) == 48000, "Create(0) falls back to 48000");
    FmEngine_Destroy(eng);
    FmEngine_Destroy(nullptr);
    check(FmEngine_GetSampleRate(nullptr) == 0, "GetSampleRate(null) is 0");
}

static void testAddChip() {
    FmEngineHandle eng = FmEngine_Create(kRate);
    uint32_t id = 12345;
    check(FmEngine_AddChip(eng, "NOSUCHCHIP", kTestClock, &id) == FM_ERR_UNKNOWN_CHIP &&
          FmEngine_AddChip(eng, "opl2ex",     kTestClock, &id) == FM_ERR_UNKNOWN_CHIP,
          "AddChip: unknown name and wrong case");
    check(FmEngine_AddChip(eng, "OPL2EX",     0, &id) == FM_ERR_INVALID_ARG &&
          FmEngine_AddChip(eng, "NOSUCHCHIP", 0, &id) == FM_ERR_INVALID_ARG &&
          FmEngine_AddChip(eng, nullptr, kTestClock, &id) == FM_ERR_INVALID_ARG &&
          FmEngine_AddChip(nullptr, "OPL2EX", kTestClock, &id) == FM_ERR_INVALID_ARG,
          "AddChip: clock 0, null name, null engine");
    check(id == 12345 && FmEngine_GetChipName(eng, 0) == nullptr, "rejected AddChip adds no chip");

    check(FmEngine_AddChip(eng, "OPL2EX", kTestClock, &id) == FM_OK && id == 0, "AddChip(OPL2EX) is chip 0");
    check(FmEngine_AddChip(eng, "OPLLEX", kTestClock, nullptr) == FM_OK, "AddChip accepts a null out_id");
    check(streq(FmEngine_GetChipName(eng, 0), "OPL2EX") &&
          streq(FmEngine_GetChipName(eng, 1), "OPLLEX") &&
          FmEngine_GetChipName(eng, 2) == nullptr, "GetChipName");
    FmEngine_Destroy(eng);
}

static void testUnknownChipId() {
    OneChip c("OPL2EX");
    std::vector<uint8_t> data(16);
    float g = 0.0f;
    check(FmEngine_Write(c.eng, kNoChip, 0, 0, 0) == FM_ERR_INVALID_ARG &&
          FmEngine_SetGain(c.eng, kNoChip, 1, 1) == FM_ERR_INVALID_ARG &&
          FmEngine_GetGain(c.eng, kNoChip, &g, &g) == FM_ERR_INVALID_ARG &&
          FmEngine_SetMemory(c.eng, kNoChip, "ADPCM_B", data.data(), 16) == FM_ERR_INVALID_ARG &&
          FmEngine_SetMemoryEx(c.eng, kNoChip, "ADPCM_B", 0, data.data(), 16, FM_ACCESS_ROM) == FM_ERR_INVALID_ARG,
          "unknown chip_id: every call that returns FmResult says INVALID_ARG");
    check(FmEngine_GetMemoryCount(c.eng, kNoChip) == 0 &&
          FmEngine_GetMemoryName(c.eng, kNoChip, 0) == nullptr &&
          FmEngine_GetPartCount(c.eng, kNoChip) == 0 &&
          FmEngine_GetPartName(c.eng, kNoChip, 0) == nullptr,
          "unknown chip_id: counts are 0, names are null");
}

static void testParts() {
    for (const char* name : { "OPL2EX", "OPLLEX" }) {
        OneChip c(name);
        float g = 0.0f;
        std::snprintf(msg, sizeof msg, "%s has no parts", name);
        check(FmEngine_GetPartCount(c.eng, c.id) == 0 &&
              FmEngine_GetPartName(c.eng, c.id, 0) == nullptr &&
              FmEngine_SetPartGain(c.eng, c.id, "MELODY", 1, 1) == FM_ERR_INVALID_ARG &&
              FmEngine_GetPartGain(c.eng, c.id, "MELODY", &g, &g) == FM_ERR_INVALID_ARG, msg);
    }
}

// ch0 で減衰しない正弦波を鳴らす
static void playSine(OneChip& c) {
    if (streq(FmEngine_GetChipName(c.eng, c.id), "OPL2EX"))
        write(c.eng, c.id, {
            { 0x20, 0x21 }, { 0x40, 0x3F }, { 0x60, 0xFF }, { 0x80, 0x0F },
            { 0x23, 0x21 }, { 0x43, 0x00 }, { 0x63, 0xF0 }, { 0x83, 0x0F },
            { 0xA0, 0x44 }, { 0xB0, 0x32 } });
    else
        write(c.eng, c.id, {
            { 0x00, 0x21 }, { 0x01, 0x21 }, { 0x02, 0x3F }, { 0x03, 0x00 },
            { 0x04, 0xF0 }, { 0x05, 0xF0 }, { 0x06, 0x0F }, { 0x07, 0x0F },
            { 0x10, 0x44 }, { 0x30, 0x00 }, { 0x20, 0x19 } });
}

// expect は、RTL の1チャンネルの最大 (OPL2EX 4084、OPLLEX 3825) に中央の定位
// 181/256 を掛け、16bit の飽和を 0.5 に置いた値
static void testGainAndPan() {
    for (const char* name : { "OPL2EX", "OPLLEX" }) {
        const uint8_t panReg = streq(name, "OPL2EX") ? 0xF6 : 0x50;
        const float   expect = streq(name, "OPL2EX") ? 0.0441f : 0.0413f;
        OneChip c(name);
        float gl = 0.0f, gr = 0.0f;
        check(FmEngine_GetGain(c.eng, c.id, &gl, &gr) == FM_OK && gl == 1.0f && gr == 1.0f, "gain is 1.0 at first");

        playSine(c);
        generate(c.eng, 480);
        const Stereo center = generate(c.eng, 4800);
        const float level = peak(center.l);
        std::snprintf(msg, sizeof msg, "%s: a sine comes out of L and R alike (peak %.4f, expect %.4f)", name, level, expect);
        check(std::fabs(level - expect) < expect * 0.01f && center.l == center.r, msg);

        write(c.eng, c.id, { { panReg, 1 } });
        generate(c.eng, 480);
        const Stereo left = generate(c.eng, 4800);
        write(c.eng, c.id, { { panReg, 255 } });
        generate(c.eng, 480);
        const Stereo right = generate(c.eng, 4800);
        std::snprintf(msg, sizeof msg, "%s: pan 1 is L only, 255 is R only (L %.4f/%.4f, R %.4f/%.4f)", name,
                      peak(left.l), peak(left.r), peak(right.l), peak(right.r));
        check(peak(left.l)  > level * 1.3f && peak(left.r)  < level * 0.001f &&
              peak(right.r) > level * 1.3f && peak(right.l) < level * 0.001f, msg);
        write(c.eng, c.id, { { panReg, 128 } });

        check(FmEngine_SetGain(c.eng, c.id, 0.5f, 0.0f) == FM_OK &&
              FmEngine_GetGain(c.eng, c.id, &gl, nullptr) == FM_OK && gl == 0.5f &&
              FmEngine_GetGain(c.eng, c.id, nullptr, &gr) == FM_OK && gr == 0.0f,
              "SetGain / GetGain round trip, either output may be null");
        generate(c.eng, 480);
        const Stereo half = generate(c.eng, 4800);
        std::snprintf(msg, sizeof msg, "%s: gain 0.5 / 0.0 (L %.4f, R %.4f)", name, peak(half.l), peak(half.r));
        check(std::fabs(peak(half.l) - level * 0.5f) < level * 0.01f && peak(half.r) == 0.0f, msg);

        FmEngine_SetGain(c.eng, c.id, 1000.0f, 1000.0f);
        const Stereo loud = generate(c.eng, 4800);
        check(peak(loud.l) == 1.0f && peak(loud.r) == 1.0f, "the output is clamped to 1.0");
    }
}

static void testGenerateArgs() {
    OneChip c("OPL2EX");
    float buf[4] = { 9, 9, 9, 9 };
    check(FmEngine_Generate(nullptr, buf, buf, 4) == FM_ERR_INVALID_ARG &&
          FmEngine_Generate(c.eng, nullptr, buf, 4) == FM_ERR_INVALID_ARG &&
          FmEngine_Generate(c.eng, buf, nullptr, 4) == FM_ERR_INVALID_ARG, "Generate rejects null");
    check(FmEngine_Generate(c.eng, buf, buf, 0) == FM_OK && buf[0] == 9, "Generate(0 samples) is OK and writes nothing");
}

static void testMemoryNames() {
    OneChip opl2("OPL2EX"), opll("OPLLEX");
    std::vector<uint8_t> data(16);
    check(FmEngine_GetMemoryCount(opl2.eng, opl2.id) == 1 &&
          streq(FmEngine_GetMemoryName(opl2.eng, opl2.id, 0), "ADPCM_B") &&
          FmEngine_GetMemoryName(opl2.eng, opl2.id, 1) == nullptr, "OPL2EX has one external memory, ADPCM_B");
    check(FmEngine_GetMemoryCount(opll.eng, opll.id) == 0 &&
          FmEngine_GetMemoryName(opll.eng, opll.id, 0) == nullptr, "OPLLEX has no external memory");

    auto rejected = [&](const OneChip& c, const char* memory) {
        return FmEngine_SetMemory(c.eng, c.id, memory, data.data(), 16) == FM_ERR_INVALID_ARG &&
               FmEngine_SetMemoryEx(c.eng, c.id, memory, 0, data.data(), 16, FM_ACCESS_ROM) == FM_ERR_INVALID_ARG;
    };
    check(rejected(opl2, "PCM") && rejected(opl2, "adpcm_b") && rejected(opl2, nullptr) && rejected(opll, "ADPCM_B"),
          "SetMemory / SetMemoryEx reject a name the chip does not have, the wrong case, and null");
}

// ニブルが 7,7,F,F の繰り返し。メモリが空のとき (0 が読め、ニブル 0 は小さな
// 正の増分になる) の出力とはっきり違う波になる。
static std::vector<uint8_t> loudData() {
    std::vector<uint8_t> data(1024);
    for (size_t i = 0; i < data.size(); ++i) data[i] = (i & 1) ? 0xFF : 0x77;
    return data;
}

static void testSetMemory() {
    const std::vector<uint8_t> data = loudData();
    const std::vector<float> empty = OneChip("OPL2EX").play();

    OneChip a("OPL2EX");
    check(a.setMemory(data) == FM_OK, "SetMemory(ADPCM_B)");
    const std::vector<float> played = a.play();
    std::snprintf(msg, sizeof msg, "the chip plays it (max diff from the empty memory %.4f)", maxAbsDiff(played, empty));
    check(maxAbsDiff(played, empty) > 0.02f, msg);

    {
        OneChip c("OPL2EX");
        std::vector<uint8_t> temp = data;
        c.setMemory(temp);
        std::fill(temp.begin(), temp.end(), uint8_t{0});
        check(c.play() == played, "SetMemory copies: changing data afterwards has no effect");
    }
    {
        OneChip c("OPL2EX");
        std::vector<uint8_t> big(0x50000, 0);
        std::copy(data.begin(), data.end(), big.begin());
        std::fill(big.begin() + 0x40000, big.end(), uint8_t{0x77});
        check(c.setMemory(big) == FM_OK && c.play() == played, "SetMemory drops what is beyond 256KB");
    }
    {
        OneChip c("OPL2EX");
        c.setMemory(data);
        check(FmEngine_SetMemory(c.eng, c.id, "ADPCM_B", nullptr, 0) == FM_OK &&
              FmEngine_SetMemory(c.eng, c.id, "ADPCM_B", nullptr, 16) == FM_ERR_INVALID_ARG &&
              c.play() == played, "SetMemory: size 0 changes nothing, null with a size is rejected");
    }
    {
        OneChip c("OPL2EX");
        c.writeByChip(data);
        check(c.play() == played, "the chip can fill its own memory through its registers");
    }
}

static void testSetMemoryEx() {
    const std::vector<uint8_t> data = loudData();
    OneChip ref("OPL2EX");
    ref.setMemory(data);
    const std::vector<float> played = ref.play();

    {
        OneChip c("OPL2EX");
        std::vector<uint8_t> rom = data;
        check(c.map(0, rom, FM_ACCESS_ROM) == FM_OK && c.play() == played, "a ROM block is played");
        c.writeByChip(std::vector<uint8_t>(64, 0x12));
        check(rom == data, "chip writes to a ROM block are dropped");
    }
    {
        OneChip c("OPL2EX");
        std::vector<uint8_t> ram(1024, 0);
        check(c.map(0, ram, FM_ACCESS_RAM) == FM_OK, "SetMemoryEx(RAM)");
        std::copy(data.begin(), data.end(), ram.begin());
        check(c.play() == played, "a RAM block is read in place: later changes are played");
        // KEY OFF を観測するまで FM の書き込みが待たされている間も、待たない
        write(c.eng, c.id, { { 0xB0, 0x20 }, { 0xB0, 0x00 }, { 0xB0, 0x20 } });
        c.writeByChip(std::vector<uint8_t>(64, 0x12));
        check(std::count(ram.begin(), ram.end(), uint8_t{0x12}) == 64 && ram[63] == 0x12,
              "chip writes are in the RAM block as soon as Write returns");
    }
    {
        OneChip c("OPL2EX"), half("OPL2EX");
        std::vector<uint8_t> lower(data.begin(), data.begin() + 512), upper(data.begin() + 512, data.end());
        std::vector<uint8_t> zeroed = data;
        std::fill(zeroed.begin(), zeroed.begin() + 512, uint8_t{0});
        half.setMemory(zeroed);
        c.setMemory(std::vector<uint8_t>(1024, 0x77));
        c.map(512, upper, FM_ACCESS_ROM);
        check(c.play() == half.play(), "while a block is mapped, unmapped addresses read 0 and SetMemory's data is hidden");
        c.map(0, lower, FM_ACCESS_RAM);
        OneChip fresh("OPL2EX");
        fresh.map(0, lower, FM_ACCESS_RAM);
        fresh.map(512, upper, FM_ACCESS_ROM);
        check(fresh.play() == played, "two blocks make one memory");
        fresh.setMemory(data);
        check(fresh.unmap(500, 20) == FM_OK && fresh.play().size() == played.size(), "unmap");
        OneChip again("OPL2EX");
        std::vector<uint8_t> other(1024, 0x77);
        again.setMemory(data);
        again.map(0, other, FM_ACCESS_ROM);
        again.unmap(1023, 1);
        check(again.play() == played, "SetMemory's data is seen again after every block is unmapped");
    }
    {
        OneChip c("OPL2EX");
        std::vector<uint8_t> block(0x100);
        auto map = [&](uint32_t base, uint32_t size, int access) {
            return FmEngine_SetMemoryEx(c.eng, c.id, "ADPCM_B", base, block.data(), size,
                                        static_cast<FmMemoryAccess>(access));
        };
        check(map(0x100, 0, FM_ACCESS_ROM) == FM_ERR_INVALID_ARG && c.unmap(0, 0) == FM_ERR_INVALID_ARG &&
              map(0x100, 0x100, 2) == FM_ERR_INVALID_ARG, "SetMemoryEx rejects size 0 and an unknown access");
        check(map(0x100, 0x100, FM_ACCESS_ROM) == FM_OK &&
              map(0x000, 0x101, FM_ACCESS_ROM) == FM_ERR_INVALID_ARG &&
              map(0x1FF, 0x001, FM_ACCESS_RAM) == FM_ERR_INVALID_ARG &&
              map(0x180, 0x010, FM_ACCESS_RAM) == FM_ERR_INVALID_ARG &&
              map(0x000, 0xFFFFFFFF, FM_ACCESS_RAM) == FM_ERR_INVALID_ARG, "SetMemoryEx rejects an overlap");
        check(map(0x000, 0x100, FM_ACCESS_RAM) == FM_OK && map(0x200, 0x100, FM_ACCESS_ROM) == FM_OK &&
              map(0xFFFFFF80, 0x100, FM_ACCESS_ROM) == FM_OK && map(0xFFFFFFFF, 1, FM_ACCESS_ROM) == FM_ERR_INVALID_ARG,
              "adjacent blocks and the end of the 32bit space are not an overlap");
        check(c.unmap(0x1FF, 1) == FM_OK && map(0x100, 0x100, FM_ACCESS_RAM) == FM_OK &&
              map(0x200, 1, FM_ACCESS_RAM) == FM_ERR_INVALID_ARG, "unmap removes only the blocks it touches");
    }
}

int main() {
    testQuery();
    testAddChip();
    testUnknownChipId();
    testParts();
    testGainAndPan();
    testGenerateArgs();
    testMemoryNames();
    testSetMemory();
    testSetMemoryEx();

    std::printf("%s (%d failure%s)\n", g_fail ? "FAILED" : "ALL PASSED", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
