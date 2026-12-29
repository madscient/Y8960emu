#pragma once
// FmEngine.h
// 複数の FmChip を管理し、レジスタ書き込み API と
// オーディオコールバック向けのサンプル生成 API を提供する。

#include "FmChip.h"
#include <algorithm>
#include <array>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

// =========================================================
//  FmEngine
//  公開メソッドはどのスレッドから呼んでもよい。generate() は kBlock サンプル
//  ごとに排他を手放すので、長く生成していても、ほかのスレッドの write() は
//  その間に入れる。
// =========================================================
class FmEngine {
public:
    static constexpr uint32_t kDefaultSampleRate = 48000;

    explicit FmEngine(uint32_t sample_rate = kDefaultSampleRate)
        : m_sample_rate(sample_rate ? sample_rate : kDefaultSampleRate) {}

    // clock はマスタークロック (Hz)。0 なら UINT32_MAX を返す。
    uint32_t addChip(ChipType type, uint32_t clock) {
        return registerChip(createChip(type, clock));
    }

    // 未知の名前か clock が 0 なら UINT32_MAX を返す。
    uint32_t addChipByName(const char* name, uint32_t clock) {
        return registerChip(createChipByName(name, clock));
    }

    uint32_t sampleRate() const { return m_sample_rate; }

    size_t chipCount() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_chips.size();
    }

    // 範囲外は nullptr。返したチップはエンジンが在る間は有効
    const FmChip* chip(uint32_t id) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return id < m_chips.size() ? m_chips[id].chip.get() : nullptr;
    }

    // 以下、未知の chip_id は false

    bool setGain(uint32_t chip_id, float gain_l, float gain_r) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (chip_id >= m_chips.size()) return false;
        m_chips[chip_id].gain_l = gain_l;
        m_chips[chip_id].gain_r = gain_r;
        return true;
    }

    bool getGain(uint32_t chip_id, float& out_l, float& out_r) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (chip_id >= m_chips.size()) return false;
        out_l = m_chips[chip_id].gain_l;
        out_r = m_chips[chip_id].gain_r;
        return true;
    }

    // チップ自身のメモリの先頭へ data を複製する。チップが持たない名前も false
    bool setMemory(uint32_t chip_id, const char* memory,
                   const uint8_t* data, uint32_t size) {
        std::lock_guard<std::mutex> lock(m_mutex);
        AdpcmMemory* mem = findMemory(chip_id, memory);
        if (!mem) return false;
        mem->load(data, size);
        return true;
    }

    // メモリの [base, base + size) に data を割り当てる。data が nullptr なら、
    // その範囲と重なる割り当てをすべて外す。
    // チップが持たない名前と、既存の割り当てとの重なりも false
    bool mapMemory(uint32_t chip_id, const char* memory, uint32_t base,
                   uint8_t* data, uint32_t size, bool writable) {
        std::lock_guard<std::mutex> lock(m_mutex);
        AdpcmMemory* mem = findMemory(chip_id, memory);
        if (!mem) return false;
        if (data) {
            if (!mem->map(base, data, size, writable)) return false;
        } else {
            mem->unmap(base, size);
        }
        m_chips[chip_id].chip->memoryChanged();
        return true;
    }

    // レジスタ書き込み。
    //
    // ymfm はキーオン/オフのレジスタ書き込みを即座にエンベロープへ反映せず、
    // 次のサンプル生成時 (fm_operator::clock_keystate) にその時点のキー状態
    // だけを見る。サンプルを生成しないまま同じ演算子に KEY OFF → KEY ON を
    // 書くと、KEY OFF が一度も観測されず、リリースも再アタックも起きない。
    // 逆順ならノートオンが無音のまま消える。
    //
    // そこで、まだ観測されていない変化に重なる書き込みは m_deferred に待たせ、
    // 前の状態のまま minKeyTicks() 分を生成してから適用する。別の演算子
    // どうし (和音、同時に鳴る打楽器) は重ならないので待たせない。待たせて
    // いる間は、後続の書き込みも順序を保つため並ばせる。
    //
    // 待ちは generate() の呼び出しをまたいで数えるので、重なりが多いと
    // 書き込みの適用が遅れて累積する (1回あたり最大 minKeyTicks())。
    // 未観測の状態を捨てずに観測させることを、発音タイミングの正確さより
    // 優先している。前の状態を1サンプルしか生成しないと、KEY OFF のリリースが
    // 聞こえる前に KEY ON で戻り、アタックも立ち上がる前に次の状態に
    // 切り替わり得るため、最低限の時間を確保する。
    bool write(uint32_t chip_id, uint8_t reg, uint8_t value) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (chip_id >= m_chips.size()) return false;
        FmChip& chip = *m_chips[chip_id].chip;

        if (chip.isImmediate(reg)) {
            chip.write(reg, value);
            return true;
        }

        const RegWrite w{ chip_id, reg, value, chip.keyTransition(reg, value) };
        if (m_deferred.empty() && !collides(w)) {
            apply(w);
        } else {
            if (m_deferred.empty()) m_hold = minKeyTicks();
            m_deferred.push_back(w);
        }
        return true;
    }

    void generate(float* out_l, float* out_r, uint32_t samples) {
        while (samples > 0) {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_hold == 0) releaseDeferred();

            uint32_t n = std::min(samples, kBlock);
            if (m_hold > 0) {
                n = std::min(n, m_hold);
                m_hold -= n;
            }
            mix(out_l, out_r, n);
            out_l   += n;
            out_r   += n;
            samples -= n;
        }
    }

private:
    static constexpr uint32_t kBlock = 256;

    struct Slot {
        std::unique_ptr<FmChip> chip;
        float    gain_l = 1.0f;
        float    gain_r = 1.0f;
        uint32_t unseen = 0;   // KEY ON/OFF の変化をチップがまだ観測していない演算子
    };

    struct RegWrite {
        uint32_t chip_id;
        uint8_t  reg;
        uint8_t  value;
        uint32_t transition;
    };

    uint32_t registerChip(std::unique_ptr<FmChip> chip) {
        if (!chip) return UINT32_MAX;
        chip->setTargetRate(m_sample_rate);
        std::lock_guard<std::mutex> lock(m_mutex);
        Slot slot;
        slot.chip = std::move(chip);
        m_chips.push_back(std::move(slot));
        return static_cast<uint32_t>(m_chips.size() - 1);
    }

    AdpcmMemory* findMemory(uint32_t chip_id, const char* memory) {
        if (chip_id >= m_chips.size()) return nullptr;
        FmChip& chip = *m_chips[chip_id].chip;
        return hasChipMemory(chip.type(), memory) ? chip.memory() : nullptr;
    }

    // KEY ON/OFF の書き込みが重なったときに、先に生成するサンプル数 (約2ms)
    uint32_t minKeyTicks() const { return std::max(m_sample_rate / 500, 1u); }

    bool collides(const RegWrite& w) const {
        return (m_chips[w.chip_id].unseen & w.transition) != 0;
    }

    void apply(const RegWrite& w) {
        m_chips[w.chip_id].chip->write(w.reg, w.value);
        m_chips[w.chip_id].unseen |= w.transition;
    }

    // 待ちが明けた先頭の書き込みを適用し、次に重なるものの手前まで進める
    void releaseDeferred() {
        while (!m_deferred.empty()) {
            apply(m_deferred.front());
            m_deferred.pop_front();
            if (!m_deferred.empty() && collides(m_deferred.front())) {
                m_hold = minKeyTicks();
                break;
            }
        }
    }

    void mix(float* out_l, float* out_r, uint32_t count) {
        std::fill_n(out_l, count, 0.0f);
        std::fill_n(out_r, count, 0.0f);
        for (Slot& slot : m_chips) {
            // 出力レートがチップより高いと、チップが1サンプルも進まないことがある
            if (slot.chip->generate(m_work_l.data(), m_work_r.data(), count) > 0)
                slot.unseen = 0;
            for (uint32_t s = 0; s < count; ++s) {
                out_l[s] += m_work_l[s] * slot.gain_l;
                out_r[s] += m_work_r[s] * slot.gain_r;
            }
        }
        for (uint32_t s = 0; s < count; ++s) {
            out_l[s] = std::clamp(out_l[s], -1.0f, 1.0f);
            out_r[s] = std::clamp(out_r[s], -1.0f, 1.0f);
        }
    }

    const uint32_t            m_sample_rate;
    mutable std::mutex        m_mutex;      // 以下のすべてを守る
    std::vector<Slot>         m_chips;
    std::deque<RegWrite>      m_deferred;
    uint32_t                  m_hold = 0;   // m_deferred の先頭を適用するまでに生成するサンプル数
    std::array<float, kBlock> m_work_l{};
    std::array<float, kBlock> m_work_r{};
};
