// keyoff_retrigger_test.cpp
// 回帰テスト: 同じチャンネルへの KEY OFF → KEY ON を続けて書いても、
// KEY OFF が観測されることを確認する。次の4つの条件で見る。
//   batch : 1回の generate() にまとめて渡す
//   crowd : 先に他の5チャンネルが同じく KEY OFF → KEY ON し、
//           generate() を 240 サンプルずつ呼ぶ (衝突が多く1回の呼び出しに収まらない)
//   tiny  : generate() を 1 サンプルずつ呼ぶ。出力レートがチップより高いと、
//           チップが1サンプルも進まない呼び出しが混ざる
//   gap   : KEY OFF と KEY ON の間に generate() を 1 サンプルだけ呼ぶ。
//           チップが進まない間に当たるように、呼ぶ位置をずらして見る。
//           hit だけ (進んだときは KEY OFF が1サンプルで終わり、dip は出ない)
//
// 判定は2種類。
//   dip : 減衰しない持続音。KEY OFF が観測されればリリースで音量が一度大きく
//         落ちてから戻る。観測されない (または一瞬しか観測されない) と落ちない。
//   hit : 減衰しきった打楽器。KEY OFF が観測されれば再び打撃が立ち上がる。
//
#include "FmEngine.h"
#include "test_clocks.h"
#include <cmath>
#include <cstdio>
#include <vector>

static float peak(const std::vector<float>& v, size_t from, size_t to) {
    float p = 0.0f;
    for (size_t i = from; i < to; ++i) p = std::fmax(p, std::fabs(v[i]));
    return p;
}

// 1ms 窓ごとのピークの最小値。発音は約3.1kHz (1窓に約15周期) なので、
// 波形の位相では窓ピークが落ちない。
static float minWindowPeak(const std::vector<float>& v, uint32_t rate) {
    const size_t kWin = rate / 1000;
    float m = 1e9f;
    for (size_t i = 0; i + kWin <= v.size(); i += kWin / 2)
        m = std::fmin(m, peak(v, i, i + kWin));
    return m;
}

// off_reg が 0 なら、KEY OFF も reg に書く
struct Write3 { uint8_t reg, on, off, off_reg = 0; };

// 対象チャンネルは ch0。モジュレータは TL=63 で無音、キャリアは AR=15 /
// DR=0 / SL=0 の持続音で RR=15 (KEY OFF で即座に消える)。
// ch1-5 は衝突を起こすためだけのチャンネルで、音は出さない
// (OPL2EX はリセット値の AR=0 でアタックしない。OPLLEX は F-Number=0)。
static void setupOpl2ex(FmEngine& eng, uint32_t id) {
    eng.write(id, 0x20, 0x21); eng.write(id, 0x40, 0x3F); eng.write(id, 0x60, 0xFF); eng.write(id, 0x80, 0x0F);
    eng.write(id, 0x23, 0x21); eng.write(id, 0x43, 0x00); eng.write(id, 0x63, 0xF0); eng.write(id, 0x83, 0x0F);
    eng.write(id, 0xA0, 0x00);
}
static const Write3 kOpl2exTarget = { 0xB0, 0x3E, 0x1E };
static const Write3 kOpl2exOthers[] = {
    { 0xB1, 0x20, 0x00 }, { 0xB2, 0x20, 0x00 }, { 0xB3, 0x20, 0x00 },
    { 0xB4, 0x20, 0x00 }, { 0xB5, 0x20, 0x00 },
};

static void setupOpllex(FmEngine& eng, uint32_t id) {
    eng.write(id, 0x00, 0x21); eng.write(id, 0x01, 0x21);
    eng.write(id, 0x02, 0x3F); eng.write(id, 0x03, 0x00);
    eng.write(id, 0x04, 0xFF); eng.write(id, 0x05, 0xF0);
    eng.write(id, 0x06, 0x0F); eng.write(id, 0x07, 0x0F);
    eng.write(id, 0x10, 0x00); eng.write(id, 0x30, 0x00);
}
static const Write3 kOpllexTarget = { 0x20, 0x1F, 0x0F };
// 0x29 は 0x20 のミラー
static const Write3 kOpllexMirrorTarget = { 0x29, 0x1F, 0x0F, 0x20 };
static const Write3 kOpllexOthers[] = {
    { 0x21, 0x10, 0x00 }, { 0x22, 0x10, 0x00 }, { 0x23, 0x10, 0x00 },
    { 0x24, 0x10, 0x00 }, { 0x25, 0x10, 0x00 },
};

// リズムモードの BD。ch6-8 の F-Number/Block は MSX-MUSIC の慣用値。
static void setupOpllexRhythm(FmEngine& eng, uint32_t id) {
    eng.write(id, 0x16, 0x20); eng.write(id, 0x26, 0x05);
    eng.write(id, 0x17, 0x50); eng.write(id, 0x27, 0x05);
    eng.write(id, 0x18, 0xC0); eng.write(id, 0x28, 0x01);
    eng.write(id, 0x36, 0x00); eng.write(id, 0x37, 0x00); eng.write(id, 0x38, 0x00);
    eng.write(id, 0x0E, 0x20);
}
static const Write3 kOpllexRhythmTarget = { 0x0E, 0x30, 0x20 };

// リズムモードの BD。モジュレータは TL=63、キャリアは速く減衰する。
static void setupOpl2exRhythm(FmEngine& eng, uint32_t id) {
    eng.write(id, 0x30, 0x01); eng.write(id, 0x50, 0x3F); eng.write(id, 0x70, 0xF0); eng.write(id, 0x90, 0x00);
    eng.write(id, 0x33, 0x01); eng.write(id, 0x53, 0x00); eng.write(id, 0x73, 0xF6); eng.write(id, 0x93, 0x55);
    eng.write(id, 0xA6, 0x20); eng.write(id, 0xB6, 0x09);
    eng.write(id, 0xBD, 0x20);
}
static const Write3 kOpl2exRhythmTarget = { 0xBD, 0x30, 0x20 };

enum class Judge { Dip, Hit };

struct Case {
    const char* chip;
    void (*setup)(FmEngine&, uint32_t);
    Write3 target;
    const Write3* others;
    size_t otherCount;
    Judge judge;
};

enum class Mode { Batch, Crowd, Tiny, Gap };

static const char* modeName(Mode m) {
    switch (m) {
        case Mode::Batch: return "batch";
        case Mode::Crowd: return "crowd";
        case Mode::Tiny:  return "tiny ";
        case Mode::Gap:   return "gap  ";
    }
    return "";
}

static bool run(const Case& c, Mode mode, uint32_t rate, uint32_t shift = 0) {
    FmEngine eng(rate);
    const uint32_t id = eng.addChipByName(c.chip, kTestClock);
    c.setup(eng, id);
    for (size_t i = 0; i < c.otherCount; ++i) eng.write(id, c.others[i].reg, c.others[i].on);
    eng.write(id, c.target.reg, c.target.on);

    std::vector<float> l(rate), r(rate);
    eng.generate(l.data(), r.data(), rate);
    if (shift) eng.generate(l.data() + rate - shift, r.data(), shift);
    const float attack = peak(l, 0, 2048);
    const float held   = peak(l, rate - 2048, rate);

    if (mode == Mode::Crowd)
        for (size_t i = 0; i < c.otherCount; ++i) {
            eng.write(id, c.others[i].reg, c.others[i].off);
            eng.write(id, c.others[i].reg, c.others[i].on);
        }
    eng.write(id, c.target.off_reg ? c.target.off_reg : c.target.reg, c.target.off);
    if (mode == Mode::Gap) {
        float gapL, gapR;
        eng.generate(&gapL, &gapR, 1);
    }
    eng.write(id, c.target.reg, c.target.on);

    const uint32_t chunk = (mode == Mode::Crowd) ? 240 : (mode == Mode::Tiny) ? 1 : 4096;
    std::vector<float> l2(rate / 10), r2(rate / 10);
    for (uint32_t pos = 0; pos < l2.size(); pos += chunk) {
        const uint32_t n = std::min<uint32_t>(chunk, static_cast<uint32_t>(l2.size()) - pos);
        eng.generate(l2.data() + pos, r2.data() + pos, n);
    }

    bool ok;
    if (c.judge == Judge::Dip) {
        const float dip  = minWindowPeak(l2, rate);
        const float tail = peak(l2, l2.size() - rate / 100, l2.size());
        ok = held > 0.02f && dip < held * 0.3f && tail > held * 0.8f;
        std::printf("[%s] %-6s %6u Hz %s dip : held=%.4f min1ms=%.4f tail=%.4f\n",
                    ok ? "OK" : "FAIL", c.chip, rate, modeName(mode), held, dip, tail);
    } else {
        const float retrig = peak(l2, 0, l2.size());
        ok = attack > 0.02f && held < attack * 0.1f && retrig > attack * 0.5f;
        std::printf("[%s] %-6s %6u Hz %s hit : attack=%.4f held=%.4f after OFF/ON=%.4f\n",
                    ok ? "OK" : "FAIL", c.chip, rate, modeName(mode), attack, held, retrig);
    }
    return ok;
}

int main() {
    const Case cases[] = {
        { "OPL2EX", setupOpl2ex,       kOpl2exTarget,       kOpl2exOthers, 5, Judge::Dip },
        { "OPLLEX", setupOpllex,       kOpllexTarget,       kOpllexOthers, 5, Judge::Dip },
        { "OPLLEX", setupOpllex,       kOpllexMirrorTarget, kOpllexOthers, 5, Judge::Dip },
        { "OPL2EX", setupOpl2exRhythm, kOpl2exRhythmTarget, kOpl2exOthers, 5, Judge::Hit },
        { "OPLLEX", setupOpllexRhythm, kOpllexRhythmTarget, kOpllexOthers, 5, Judge::Hit },
    };
    bool ok = true;
    for (const Case& c : cases)
        for (uint32_t rate : { 48000u, 192000u }) {
            for (Mode m : { Mode::Batch, Mode::Crowd, Mode::Tiny })
                ok = run(c, m, rate) && ok;
            if (c.judge == Judge::Hit)
                for (uint32_t shift = 0; shift < 4; ++shift)
                    ok = run(c, Mode::Gap, rate, shift) && ok;
        }
    return ok ? 0 : 1;
}
