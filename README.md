# Y8960emu

[Y8960](https://github.com/hra1129/Y8960_Cartridge)（MSX用サウンドカートリッジ
Y8960 Cartridge に搭載される統合音源チップ）のソフトウェアエミュレーター。

[ymfm-fix](https://github.com/madscient/ymfm-fix)（[ymfm](https://github.com/aaronsgiles/ymfm)
の非公式フォーク）をコアとして、Y8960固有の拡張ブロック（拡張OPL2部・拡張OPLL部）を
個別クラスとして実装し、[FmEngineApi](https://github.com/madscient/FMEngineTest)
互換のDLL (`Y8960emuEngine`) にまとめたもの。

設計の詳細は [`doc/Y8960emu_Architecture.md`](doc/Y8960emu_Architecture.md)、
開発経緯は [`doc/CHANGELOG.md`](doc/CHANGELOG.md) を参照。

## 対応チップ

`FmEngine_AddChip()` に渡すチップ名文字列と、対応するY8960の機能ブロック。
`clock` は必ず指定する（既定のクロックは持たない。0 は `FM_ERR_INVALID_ARG`）。
例: `FmEngine_AddChip(handle, "OPL2EX", 3579545, &chip_id)`
（3,579,545 Hz は MSX のマスタークロック）。

| チップ名 | Y8960の機能ブロック | 実装クラス | 内容 |
|---|---|---|---|
| `OPL2EX` | 拡張OPL2部 | `ymfm::y8960opl2ex` | YM3812相当 + ADPCM-B + チャンネルごとの定位 |
| `OPLLEX` | 拡張OPLL部 | `ymfm::y8960opllex` | YM2413相当 + チャンネルごとのプリセット音色バンクと定位 |

Y8960 のほかのブロックは持たない（[スコープ](#スコープ)参照）。

## 出力

どちらのチップもステレオで、チャンネルごとに定位のレジスタを持つ。何も書かなければ
中央で、L と R に同じ音が出る。

| チップ | レジスタ | 対象 |
|---|---|---|
| `OPL2EX` | `0xF6`-`0xFE` | ch0-ch8 |
| `OPL2EX` | `0xFF` | ADPCM |
| `OPLLEX` | `0x50`-`0x58` | ch0-ch8 |

値は 1 が左端、128 が中央、255 が右端で、間は等パワーでつなぐ（中央では L と R が
それぞれ約 0.71 倍）。0 は 1 と同じ。リズムの音は、使うチャンネルの定位に従う
（BD は ch6、HH と SD は ch7、TOM と CYM は ch8）。

チップ全体の音量と左右の比は `FmEngine_SetGain(handle, chip_id, gain_l, gain_r)` で
変える。

1チャンネルの最大の振幅は、左端か右端に寄せたとき、`OPL2EX` の FM が約 0.062、
`OPLLEX` のメロディが約 0.058、リズムはそれぞれの2倍。全チップを足した後、
±1.0 で切り詰める。

## 拡張OPL2部 (OPL2EX)

YM3812 のレジスタに、ADPCM-B（`0x07`-`0x12`）と定位（`0xF6`-`0xFF`）を足したもの。
波形選択（`0xE0`-`0xF5`）は、YM3812 と同じく、`0x01` の bit5（WSE）を 1 にした
ときだけ有効。

Y8960 の RTL に合わせてあり、YM3812 と次の点が違う。

- KSL（`0x40`-`0x55` の bit7-6）は、1 が 1.5dB/oct、2 が 3dB/oct。YM3812 は逆で、
  1 が 3dB/oct、2 が 1.5dB/oct
- `0x08` の CSM と NOTE-SEL、`0x01` のテストのビットは効かない
- リズムモードの間、ch6-ch8 の KEY ON（`0xB6`-`0xB8` の bit5）と、リズムの音の
  EGT（サステインの保持）は効かない
- トップシンバルの位相の基準が違い、YM3812 より小さい音になる

ADPCM-B のサンプルメモリは 256KB の RAM。`FmEngine_SetMemory` で書き込むか、
`0x07` を `0x60` にして `0x0F` から書き込む。再生は、開始アドレス（`0x09`-`0x0A`）×4
バイト目から終了アドレス（`0x0B`-`0x0C`）×4+3 バイト目まで。`0x08` の bit0（ROM）を
立てると、メモリは 0 として読まれる。

## 拡張OPLL部 (OPLLEX)

標準OPLL(YM2413)のレジスタに、チャンネルごとの音色バンク（`0x40`-`0x48`）と定位
（`0x50`-`0x58`）を足したもの。チャンネルごとに異なるバンクを同時に鳴らせる。

| バンク | プリセット |
|---|---|
| 0 | OPLL (YM2413 標準) |
| 1 | OPLL-X (YM2423相当) |
| 2 | OPLL-P (YMF281相当) |
| 3 | VRC7 (DS1001相当) |

リズムの音色は4バンク共通。

プリセット音色データはコンストラクタが自動設定する。メロディ15音色分は
[Copyright free OPLL(x) ROM patches](https://github.com/plgDavid/misc/wiki/Copyright-free-OPLL(x)-ROM-patches)
(CC BY-SA)、リズム3音色分は同一出典を採用している ymfm
(`ym2413::s_default_instruments`) から転記したもの。差し替えたい場合は、C++ から
`y8960opllex::set_bank_instrument_data()` を使う（DLL 越しには設定できない）。

## FmEngineApi の対応範囲

仕様は [FMEngineTest](https://github.com/madscient/FMEngineTest) の
`docs/FmEngineApi.md`。`src/FmEngineApi.h` は同リポジトリの
`include/FmEngineApi.h` の写しで、直接は編集しない。

ヘッダが宣言する19関数をすべてエクスポートする。仕様に定めの無い応答は、同じ
チップ名を提供する [DSAemuEngine](https://github.com/madscient/DSAemuEngine) と
揃えてあり、2つの DLL は同じ呼び出し方で差し替えられる。

- `FmEngine_Create` の `sample_rate` が 0 なら 48000 Hz
- どちらのチップも部位を持たない（`FmEngine_GetPartCount` は 0）
- `FmEngine_Write` の `port` は見ない
- 未知の `chip_id` は `FM_ERR_INVALID_ARG`（数を返す関数は 0、名前を返す関数は `NULL`）

### 外部メモリ

| チップ名 | 外部メモリの名前 | 内容 |
|---|---|---|
| `OPL2EX` | `ADPCM_B` | ADPCM-B のサンプルメモリ（256KB） |
| `OPLLEX` | なし（`FmEngine_GetMemoryCount` は 0） | |

`FmEngine_SetMemory` は、チップが持つ RAM の先頭へ `data` を複製する。戻った後は
`data` を解放してよい。256KB を超えた分は捨てる。

`FmEngine_SetMemoryEx` は、呼び出し側のメモリをチップに割り当てる。複製しないので、
割り当てを外すまで解放しないこと。

- `FM_ACCESS_RAM` のブロックは、チップからの書き込み（`0x0F`）で書き換わる。
  `FmEngine_Write` から戻った時点で届いている
- `FM_ACCESS_ROM` のブロックへのチップからの書き込みは捨てる
- 割り当てが1つでもある間は、割り当てた範囲だけが見える。ほかの番地は 0 として読まれ、
  `FmEngine_SetMemory` で書いた内容も見えない。割り当てをすべて外すと、また見える
- 2個の `OPL2EX` に同じブロックを割り当てると、メモリを共有する

### KEY OFF と KEY ON を続けて書いたとき

同じ音の KEY OFF と KEY ON（またはその逆）を、間に `FmEngine_Generate` を挟まずに
書くと、後の書き込みは約2ms 後に効く。前の状態を音に出すためで、その間に書いた
FM のレジスタは、順序を保って一緒に待つ。`OPL2EX` の ADPCM のレジスタは待たない。

## スコープ

対象は拡張OPL2部と拡張OPLL部だけ。Y8960 のほかのブロックは、次の FmEngineApi 互換の
DLL をアプリケーション側で併用する。

| Y8960のブロック | DLL | チップ名 |
|---|---|---|
| SSG（2回路、チャンネルごとの音量と定位） | [DSAemuEngine](https://github.com/madscient/DSAemuEngine) | `SSGEX` |
| SCC（チャンネルごとの定位） | 同上 | `SCCEX` |
| turboR PCM | 同上 | `TRPCM` |
| 1ビット音（キークリック） | 同上 | `KEYCLICK` |
| OPM | [YMEngine](https://github.com/madscient/YMEngine) | `OPM` |

DSAemuEngine も `OPL2EX` と `OPLLEX` を提供する。コアが違い（emu8950 / emu2413 の
フォーク）、同じ書き込みでも波形は一致しない。

## ビルド

```bash
git submodule update --init --recursive
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

成果物: `build/bin/Y8960emuEngine.dll`（Windows。Visual Studio ジェネレータでは
`build/bin/<構成名>/` の下）/ `build/libY8960emuEngine.so`（Linux）

サブモジュールの取得元が ymfm になっている作業ツリーでは、先に
`git submodule sync --recursive` を実行する。

Linux上でCMakeを使わず直接ビルドする場合:

```bash
g++ -std=c++17 -O2 -fPIC -fvisibility=hidden -DFMENGINE_EXPORTS \
  -I src -I extern/ymfm/src -shared -o libY8960emuEngine.so \
  src/FmEngineApi.cpp src/opl2ex.cpp src/opllex.cpp src/y8960_adpcm.cpp \
  extern/ymfm/src/ymfm_opl.cpp \
  extern/ymfm/src/ymfm_adpcm.cpp extern/ymfm/src/ymfm_pcm.cpp
```

## テスト

`smoke_test` は DLL を、ほかは C++ のソースを直接リンクする。いずれも、全件通れば
終了コード 0。

```bash
g++ -std=c++17 -O2 -I src _test/smoke_test.cpp -L. -lY8960emuEngine -o smoke_test
LD_LIBRARY_PATH=. ./smoke_test

for t in rtl_vector_test stream_test keyoff_retrigger_test chip_clock_test opl2ex_wse_test opllex_bank_test; do
  g++ -std=c++17 -O2 -I src -I extern/ymfm/src _test/$t.cpp \
    src/opl2ex.cpp src/opllex.cpp src/y8960_adpcm.cpp \
    extern/ymfm/src/ymfm_opl.cpp extern/ymfm/src/ymfm_adpcm.cpp extern/ymfm/src/ymfm_pcm.cpp -o $t
  ./$t
done
```

| テスト | 見るもの |
|---|---|
| `smoke_test` | DLL の全関数の応答、定位、音量、外部メモリ |
| `rtl_vector_test` | 2チップの出力が、Y8960 の RTL の出力と標本ごとに一致すること |
| `stream_test` | `Generate` をどう区切っても、同じ波形が正しい音程で出ること |
| `keyoff_retrigger_test` | 続けて書いた KEY OFF → KEY ON で、KEY OFF が効くこと |
| `chip_clock_test` | クロック 0 の拒否と、渡したクロックが効くこと |
| `opl2ex_wse_test` | 波形選択が WSE に従うこと |
| `opllex_bank_test` | 音色バンクの切り替えが、ほかのチャンネルに影響しないこと |

## 既知の違い

Y8960 の RTL と、エンベロープの段が進む時刻が最大で3サンプル（約 60µs）違う。
このため、鳴り始めた後の波形は RTL と標本単位では一致しない区間がある。大きさは
`doc/CHANGELOG.md` に記録してある。

## ライセンス

本プロジェクト自体は `LICENSE`（MIT）に従う。

- `src/opllex.*` と `src/opl2ex.*` は、ymfm（BSD 3-Clause License）のソースを基にした
  部分を含む。ライセンスの文面は `extern/ymfm/LICENSE`
- `src/y8960_adpcm.*` は、[DSAemuEngine](https://github.com/madscient/DSAemuEngine)
  （MIT License）の ADPCM の実装を C++ に移したもの

`src/opllex.cpp` に内蔵しているOPLLプリセット音色データ
(`s_opll_instruments` / `s_opllx_instruments` / `s_opllp_instruments` / `s_vrc7_instruments`) のみ、
出典が異なるライセンス（CC BY-SA, Attribution-ShareAlike）のため、
このデータを含む形で再配布する場合は出典を明記すること:

> "Copyright free OPLL(x) ROM patches"
> https://github.com/plgDavid/misc/wiki/Copyright-free-OPLL(x)-ROM-patches
> David Viens, Hubert Lamontagne 作, CC BY-SA
