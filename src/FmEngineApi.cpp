// FmEngineApi.cpp
// FmEngineApi.h で宣言した C ファサードの実装。
// このファイルだけが FmEngine の C++ ヘッダを include する。
// DLL 境界をまたぐのは POD 型と不透明ポインタだけ。

#include "FmEngineApi.h"
#include "FmEngine.h"

#include <new>

// =========================================================
//  内部構造体 (ハンドルの実体)
// =========================================================
struct FmEngineOpaque {
    FmEngine engine;
    explicit FmEngineOpaque(uint32_t sr) : engine(sr) {}
};

// 例外を C の呼び出し側へ漏らさない
template<typename Fn>
static FmResult safeCall(Fn&& fn) {
    try { return fn(); }
    catch (const std::bad_alloc&) { return FM_ERR_ALLOC; }
    catch (...)                   { return FM_ERR_UNAVAILABLE; }
}

static FmResult okOrInvalid(bool ok) { return ok ? FM_OK : FM_ERR_INVALID_ARG; }

// =========================================================
//  エンジン生成・破棄
// =========================================================
FMENGINE_API FmEngineHandle FMENGINE_CALL
FmEngine_Create(uint32_t sample_rate) {
    try { return new FmEngineOpaque(sample_rate); }
    catch (...) { return nullptr; }
}

FMENGINE_API void FMENGINE_CALL
FmEngine_Destroy(FmEngineHandle h) {
    delete h;
}

// =========================================================
//  対応チップ問い合わせ (エンジンによらないので、ハンドルは見ない)
// =========================================================
FMENGINE_API uint32_t FMENGINE_CALL
FmEngine_Inquiry(FmEngineHandle) {
    return chipTableSize();
}

FMENGINE_API const char* FMENGINE_CALL
FmEngine_GetSupportedChip(FmEngineHandle, uint32_t index) {
    return chipNameByIndex(index);
}

// =========================================================
//  チップ追加
// =========================================================
FMENGINE_API FmResult FMENGINE_CALL
FmEngine_AddChip(FmEngineHandle h, const char* name,
                 uint32_t clock, uint32_t* out_id) {
    if (!h || !name || clock == 0) return FM_ERR_INVALID_ARG;
    const ChipEntry* entry = findChip(name);
    if (!entry) return FM_ERR_UNKNOWN_CHIP;
    return safeCall([&] {
        const uint32_t id = h->engine.addChip(entry->type, clock);
        if (out_id) *out_id = id;
        return FM_OK;
    });
}

// =========================================================
//  チップ情報取得
// =========================================================
FMENGINE_API const char* FMENGINE_CALL
FmEngine_GetChipName(FmEngineHandle h, uint32_t chip_id) {
    const FmChip* chip = h ? h->engine.chip(chip_id) : nullptr;
    return chip ? chip->name() : nullptr;
}

FMENGINE_API uint32_t FMENGINE_CALL
FmEngine_GetSampleRate(FmEngineHandle h) {
    return h ? h->engine.sampleRate() : 0;
}

// =========================================================
//  レジスタ書き込み (どちらのチップもバンクは1つなので、port は見ない)
// =========================================================
FMENGINE_API FmResult FMENGINE_CALL
FmEngine_Write(FmEngineHandle h, uint32_t chip_id,
               uint8_t reg, uint8_t value, uint32_t) {
    if (!h) return FM_ERR_INVALID_ARG;
    return safeCall([&] { return okOrInvalid(h->engine.write(chip_id, reg, value)); });
}

// =========================================================
//  ゲイン
// =========================================================
FMENGINE_API FmResult FMENGINE_CALL
FmEngine_SetGain(FmEngineHandle h, uint32_t chip_id,
                 float gain_l, float gain_r) {
    if (!h) return FM_ERR_INVALID_ARG;
    return safeCall([&] { return okOrInvalid(h->engine.setGain(chip_id, gain_l, gain_r)); });
}

FMENGINE_API FmResult FMENGINE_CALL
FmEngine_GetGain(FmEngineHandle h, uint32_t chip_id,
                 float* out_gain_l, float* out_gain_r) {
    if (!h) return FM_ERR_INVALID_ARG;
    return safeCall([&] {
        float l, r;
        if (!h->engine.getGain(chip_id, l, r)) return FM_ERR_INVALID_ARG;
        if (out_gain_l) *out_gain_l = l;
        if (out_gain_r) *out_gain_r = r;
        return FM_OK;
    });
}

// =========================================================
//  部位ごとのゲイン (どちらのチップも出力の端子は1組で、部位を持たない)
// =========================================================
FMENGINE_API uint32_t FMENGINE_CALL
FmEngine_GetPartCount(FmEngineHandle, uint32_t) {
    return 0;
}

FMENGINE_API const char* FMENGINE_CALL
FmEngine_GetPartName(FmEngineHandle, uint32_t, uint32_t) {
    return nullptr;
}

FMENGINE_API FmResult FMENGINE_CALL
FmEngine_SetPartGain(FmEngineHandle, uint32_t, const char*, float, float) {
    return FM_ERR_INVALID_ARG;
}

FMENGINE_API FmResult FMENGINE_CALL
FmEngine_GetPartGain(FmEngineHandle, uint32_t, const char*, float*, float*) {
    return FM_ERR_INVALID_ARG;
}

// =========================================================
//  外部メモリ
// =========================================================
FMENGINE_API uint32_t FMENGINE_CALL
FmEngine_GetMemoryCount(FmEngineHandle h, uint32_t chip_id) {
    const FmChip* chip = h ? h->engine.chip(chip_id) : nullptr;
    return chip ? chip->memoryCount() : 0;
}

FMENGINE_API const char* FMENGINE_CALL
FmEngine_GetMemoryName(FmEngineHandle h, uint32_t chip_id, uint32_t index) {
    const FmChip* chip = h ? h->engine.chip(chip_id) : nullptr;
    return chip ? chip->memoryName(index) : nullptr;
}

FMENGINE_API FmResult FMENGINE_CALL
FmEngine_SetMemory(FmEngineHandle h, uint32_t chip_id,
                   const char* memory,
                   const uint8_t* data, uint32_t size) {
    if (!h || (!data && size != 0)) return FM_ERR_INVALID_ARG;
    return safeCall([&] { return okOrInvalid(h->engine.setMemory(chip_id, memory, data, size)); });
}

FMENGINE_API FmResult FMENGINE_CALL
FmEngine_SetMemoryEx(FmEngineHandle h, uint32_t chip_id,
                     const char* memory, uint32_t base,
                     uint8_t* data, uint32_t size, FmMemoryAccess access) {
    if (!h || size == 0) return FM_ERR_INVALID_ARG;
    if (data && access != FM_ACCESS_ROM && access != FM_ACCESS_RAM) return FM_ERR_INVALID_ARG;
    return safeCall([&] {
        return okOrInvalid(h->engine.mapMemory(chip_id, memory, base, data, size,
                                               access == FM_ACCESS_RAM));
    });
}

// =========================================================
//  波形生成
// =========================================================
FMENGINE_API FmResult FMENGINE_CALL
FmEngine_Generate(FmEngineHandle h, float* out_l, float* out_r, uint32_t samples) {
    if (!h || !out_l || !out_r) return FM_ERR_INVALID_ARG;
    return safeCall([&] {
        h->engine.generate(out_l, out_r, samples);
        return FM_OK;
    });
}
