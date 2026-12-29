#pragma once
// FmChip.h
// Y8960拡張チップ (拡張OPL2部/拡張OPLL部) を、FmEngine が扱う FmChip
// インターフェースにラップする。
//
// 対象はこの2チップだけで、Y8960 のほかのブロックは持たない
// (理由は doc/Y8960emu_Architecture.md の「スコープ」参照)。
//
// 依存: ymfm-fix (https://github.com/madscient/ymfm-fix)
//       opl2ex.h / opllex.h (本プロジェクト src/)
//       C++17以上

#include "opl2ex.h"
#include "opllex.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// =========================================================
//  チップ種別列挙
// =========================================================
enum class ChipType {
    OPL2EX,   // 拡張OPL2部 (YM3812相当 + ADPCM-B)
    OPLLEX,   // 拡張OPLL部 (YM2413相当 + プリセット音色バンク切替)
};

// =========================================================
//  外部メモリの表
//  FmEngine_GetMemoryName が返す名前と並び (添字が index)。
//  OPL2EX は FmEngineApi 仕様書の表に無いチップで、名前はエンジンが決める。
//  同じチップ名を提供する DSAemuEngine と揃えて ADPCM_B にしてある。
// =========================================================
struct MemoryList {
    const char* const* names;
    uint32_t           count;
};

inline MemoryList chipMemories(ChipType type) {
    static const char* const kOpl2Ex[] = { "ADPCM_B" };
    switch (type) {
        case ChipType::OPL2EX: return { kOpl2Ex, 1 };
        case ChipType::OPLLEX: return { nullptr, 0 };
    }
    return { nullptr, 0 };
}

// チップが持たない名前と nullptr は false
inline bool hasChipMemory(ChipType type, const char* name) {
    if (!name) return false;
    const MemoryList m = chipMemories(type);
    for (uint32_t i = 0; i < m.count; ++i)
        if (std::strcmp(m.names[i], name) == 0) return true;
    return false;
}

// =========================================================
//  AdpcmMemory
//  拡張OPL2部の ADPCM-B から見えるメモリ。割り当てが1つも無い間は
//  チップ自身の RAM が、ある間は割り当てだけが見える。
// =========================================================
class AdpcmMemory {
public:
    static constexpr uint32_t kSize = ymfm::y8960_adpcm::MEMORY_SIZE;

    AdpcmMemory() : m_ram(kSize, 0) {}

    // チップ自身の RAM の先頭へ複製する。kSize を超えた分は捨てる
    void load(const uint8_t* data, uint32_t size) {
        std::copy_n(data, std::min(size, kSize), m_ram.data());
    }

    // 既存の割り当てと重なるなら false
    bool map(uint32_t base, uint8_t* data, uint32_t size, bool writable) {
        for (const auto& r : m_mapped)
            if (overlaps(r, base, size)) return false;
        m_mapped.push_back({ base, size, data, writable });
        return true;
    }

    void unmap(uint32_t base, uint32_t size) {
        m_mapped.erase(
            std::remove_if(m_mapped.begin(), m_mapped.end(),
                           [=](const Region& r) { return overlaps(r, base, size); }),
            m_mapped.end());
    }

    std::vector<ymfm::y8960_adpcm::region> visible() {
        if (m_mapped.empty()) return { { 0, kSize, m_ram.data(), true } };
        return m_mapped;
    }

private:
    using Region = ymfm::y8960_adpcm::region;

    // base + size は 32bit を超えることがある
    static bool overlaps(const Region& r, uint32_t base, uint32_t size) {
        return base < uint64_t{r.base} + r.size && r.base < uint64_t{base} + size;
    }

    std::vector<uint8_t> m_ram;
    std::vector<Region>  m_mapped;
};

// =========================================================
//  LinearResampler
//  チップのネイティブレートの波形を、線形補間で出力レートに変える。
//  補間に使う2標本と位相を持ち越すので、process() をどう区切っても
//  出力は同じになる。
// =========================================================
class LinearResampler {
public:
    void setup(uint32_t src_rate, uint32_t dst_rate) {
        m_step  = (uint64_t{src_rate} << 32) / dst_rate;
        m_phase = kOne;
        m_prev = m_next = {};
    }

    // next(l, r) がネイティブレートの次の標本を返す。取り出した数を返す
    template<typename NextFn>
    uint32_t process(NextFn&& next, float* out_l, float* out_r, uint32_t count) {
        uint32_t taken = 0;
        for (uint32_t i = 0; i < count; ++i) {
            for (; m_phase >= kOne; m_phase -= kOne) {
                m_prev = m_next;
                next(m_next.l, m_next.r);
                ++taken;
            }
            const float frac = static_cast<float>(m_phase) * (1.0f / 4294967296.0f);
            out_l[i] = m_prev.l + (m_next.l - m_prev.l) * frac;
            out_r[i] = m_prev.r + (m_next.r - m_prev.r) * frac;
            m_phase += m_step;
        }
        return taken;
    }

private:
    static constexpr uint64_t kOne = uint64_t{1} << 32;

    struct Sample { float l = 0.0f, r = 0.0f; };

    uint64_t m_step  = kOne;
    uint64_t m_phase = kOne;
    Sample   m_prev, m_next;
};

// =========================================================
//  FmChip インターフェース
// =========================================================
class FmChip {
public:
    virtual ~FmChip() = default;
    virtual void     write(uint8_t reg, uint8_t value) = 0;
    // 出力レートで count サンプルを書き、チップが進んだサンプル数を返す
    virtual uint32_t generate(float* out_l, float* out_r, uint32_t count) = 0;
    virtual void     setTargetRate(uint32_t target_rate) = 0;
    virtual uint32_t nativeRate() const = 0;
    virtual ChipType type()  const = 0;
    virtual uint32_t clock() const = 0;
    const char*      name()  const;

    uint32_t    memoryCount() const { return chipMemories(type()).count; }
    const char* memoryName(uint32_t index) const {
        const MemoryList m = chipMemories(type());
        return index < m.count ? m.names[index] : nullptr;
    }

    // チップが見るメモリ。持たないチップは nullptr。
    // 中身の割り当てを変えたら memoryChanged() を呼ぶこと。
    virtual AdpcmMemory* memory()        { return nullptr; }
    virtual void         memoryChanged() {}

    // KEY ON/OFF を観測するまで待たせる対象 (FmEngine::write 参照) に
    // ならず、書いた瞬間にチップの状態が変わるレジスタ
    virtual bool isImmediate(uint8_t reg) const = 0;

    // この書き込みで KEY ON/OFF が変わる演算子のビットマスク
    // (ビット 2n がチャンネル n のモジュレータ、2n+1 がキャリア)。
    // 直前の状態を覚えて比べるので、write() と同じ順序で1回ずつ呼ぶこと。
    virtual uint32_t keyTransition(uint8_t reg, uint8_t value) = 0;
};

// =========================================================
//  NullYmfmInterface
//  タイマと IRQ は音に影響せず、FmEngineApi から見えないので動かさない
// =========================================================
class NullYmfmInterface : public ymfm::ymfm_interface {
public:
    void ymfm_set_timer(uint32_t, int32_t) override {}
    void ymfm_sync_mode_write(uint8_t)     override {}
    void ymfm_sync_check_interrupts()      override {}
    void ymfm_update_irq(bool)             override {}
};

// =========================================================
//  FmChipBase<ChipImpl>
//  2チップに共通の、書き込み・レート変換・スケーリング
// =========================================================
template<typename ChipImpl>
class FmChipBase : public FmChip {
public:
    explicit FmChipBase(uint32_t clock)
        : m_chip(m_iface), m_clock(clock)
    {
        m_chip.reset();
        m_native_rate = m_chip.sample_rate(m_clock);
    }

    void write(uint8_t reg, uint8_t value) override {
        m_chip.write(0, reg);
        m_chip.write(1, value);
    }

    uint32_t generate(float* out_l, float* out_r, uint32_t count) override {
        return m_resampler.process(
            [this](float& l, float& r) {
                typename ChipImpl::output_data out;
                m_chip.generate(&out);
                l = static_cast<float>(out.data[0]) * kScale;
                r = static_cast<float>(out.data[1]) * kScale;
            },
            out_l, out_r, count);
    }

    void setTargetRate(uint32_t target_rate) override {
        m_resampler.setup(m_native_rate, target_rate);
    }

    uint32_t nativeRate() const override { return m_native_rate; }
    uint32_t clock()      const override { return m_clock; }

protected:
    // ymfm のリズムの割り当て。どちらのチップもレジスタのビットの並びは同じ
    static uint32_t rhythmKeys(uint8_t value) {
        if (!(value & 0x20)) return 0;
        uint32_t keys = 0;
        if (value & 0x10) keys |= 3u << 12;  // BD : ch6 の両方
        if (value & 0x08) keys |= 2u << 14;  // SD : ch7 のキャリア
        if (value & 0x04) keys |= 1u << 16;  // TOM: ch8 のモジュレータ
        if (value & 0x02) keys |= 2u << 16;  // CYM: ch8 のキャリア
        if (value & 0x01) keys |= 1u << 14;  // HH : ch7 のモジュレータ
        return keys;
    }

    uint32_t changeMelodyKey(uint32_t channel, bool on) {
        const uint32_t before = keys();
        const uint32_t mask   = 3u << (2 * channel);
        m_melody_keys = on ? (m_melody_keys | mask) : (m_melody_keys & ~mask);
        return before ^ keys();
    }

    uint32_t changeRhythm(uint8_t value) {
        const uint32_t before = keys();
        m_rhythm = value;
        return before ^ keys();
    }

    // メロディとリズムのレジスタから決まる、いま KEY ON の演算子
    virtual uint32_t keys() const = 0;

    // m_chip のコンストラクタが m_iface に触れるので、m_iface を先に宣言する
    NullYmfmInterface m_iface;
    ChipImpl m_chip;
    uint32_t m_melody_keys = 0;
    uint8_t  m_rhythm      = 0;

private:
    // チップの出力は 16bit で飽和する。1チップの飽和を -6 dB に置き、
    // DSAemuEngine の OPL2EX と音量を揃える
    static constexpr float kScale = 1.0f / 65536.0f;

    uint32_t          m_clock;
    uint32_t          m_native_rate = 0;
    LinearResampler   m_resampler;
};

// =========================================================
//  拡張OPL2部
// =========================================================
class Opl2exChip final : public FmChipBase<ymfm::y8960opl2ex> {
public:
    explicit Opl2exChip(uint32_t clock) : FmChipBase(clock) { memoryChanged(); }

    ChipType type() const override { return ChipType::OPL2EX; }

    AdpcmMemory* memory()        override { return &m_memory; }
    void         memoryChanged() override { m_chip.adpcm().set_regions(m_memory.visible()); }

    // ADPCM-B のレジスタ。サンプルメモリへの書き込みは、FM_ACCESS_RAM で
    // 割り当てたブロックに、FmEngine_Write から戻った時点で届いている
    bool isImmediate(uint8_t reg) const override {
        return reg == 0x04 || (reg >= 0x07 && reg <= 0x12) || reg == 0xff;
    }

    uint32_t keyTransition(uint8_t reg, uint8_t value) override {
        if (reg == 0xbd) return changeRhythm(value);
        if (reg >= 0xb0 && reg <= 0xb8) return changeMelodyKey(reg - 0xb0u, (value & 0x20) != 0);
        return 0;
    }

private:
    // リズムモードの ch6-8 は、0xB6-0xB8 の KEY ON が効かない
    uint32_t keys() const override {
        return (m_rhythm & 0x20) ? ((m_melody_keys & 0xfff) | rhythmKeys(m_rhythm)) : m_melody_keys;
    }

    AdpcmMemory m_memory;
};

// =========================================================
//  拡張OPLL部
// =========================================================
class OpllexChip final : public FmChipBase<ymfm::y8960opllex> {
public:
    using FmChipBase::FmChipBase;

    ChipType type() const override { return ChipType::OPLLEX; }

    bool isImmediate(uint8_t) const override { return false; }

    uint32_t keyTransition(uint8_t reg, uint8_t value) override {
        const uint32_t index = ymfm::opllex_registers::decode_address(reg);
        if (index == 0x0e) return changeRhythm(value);
        if ((index & 0xf0) == 0x20) return changeMelodyKey(index & 0x0f, (value & 0x10) != 0);
        return 0;
    }

private:
    uint32_t keys() const override { return m_melody_keys | rhythmKeys(m_rhythm); }
};

// =========================================================
//  チップ名の表
// =========================================================
struct ChipEntry {
    const char* name;
    ChipType    type;
};

inline const ChipEntry* chipTable() {
    static const ChipEntry kTable[] = {
        { "OPL2EX", ChipType::OPL2EX },
        { "OPLLEX", ChipType::OPLLEX },
        { nullptr,  ChipType::OPL2EX },  // sentinel
    };
    return kTable;
}

inline uint32_t chipTableSize() {
    uint32_t n = 0;
    for (const ChipEntry* e = chipTable(); e->name; ++e) ++n;
    return n;
}

inline const char* chipNameByIndex(uint32_t index) {
    return index < chipTableSize() ? chipTable()[index].name : nullptr;
}

// 未知の名前と nullptr は nullptr
inline const ChipEntry* findChip(const char* name) {
    if (!name) return nullptr;
    for (const ChipEntry* e = chipTable(); e->name; ++e)
        if (std::strcmp(e->name, name) == 0) return e;
    return nullptr;
}

inline const char* FmChip::name() const {
    for (const ChipEntry* e = chipTable(); e->name; ++e)
        if (e->type == type()) return e->name;
    return nullptr;
}

// =========================================================
//  ファクトリ関数
//  clock (Hz) が 0 なら nullptr。既定のクロックは持たない。F-Number などの
//  レジスタ値は、呼び出し側がクロックを前提に計算するため。
// =========================================================
inline std::unique_ptr<FmChip> createChip(ChipType type, uint32_t clock) {
    if (clock == 0) return nullptr;
    switch (type) {
        case ChipType::OPL2EX: return std::make_unique<Opl2exChip>(clock);
        case ChipType::OPLLEX: return std::make_unique<OpllexChip>(clock);
    }
    return nullptr;
}

inline std::unique_ptr<FmChip> createChipByName(const char* name, uint32_t clock) {
    const ChipEntry* e = findChip(name);
    return e ? createChip(e->type, clock) : nullptr;
}
