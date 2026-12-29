# Y8960emu アーキテクチャ設計書

版: 2.0
対象リポジトリ: `Y8960emu`

本書は実装済みの最終アーキテクチャを説明する。開発経緯（バグ修正・設計変更の経緯）と、
RTL との突き合わせの結果は `CHANGELOG.md` を参照。

## 0. 参照資料

| 資料 | 内容 |
|---|---|
| [Y8960_Cartridge](https://github.com/hra1129/Y8960_Cartridge) `fpga/Y8960_Cartridge_TangPrimer25K` | RTL。仕様書に無い振る舞いと、仕様書と違う所は、これを正とする。合わせた版は `88f29ad` |
| 同 `doc/spec/Y8960_Specifications.xlsx` | レジスタ仕様(xlsx)。`OPLL-EX` / `OPL2+ADPCM` シートを使用 |
| [FMEngineTest](https://github.com/madscient/FMEngineTest) `docs/FmEngineApi.md` | 成果物DLLが準拠するC ABI仕様 |
| 同 `include/FmEngineApi.h` | C ABIのヘッダの正本。本リポジトリの `src/FmEngineApi.h` はその写し（直接編集しない） |
| [DSAemuEngine](https://github.com/madscient/DSAemuEngine)（madscient） | 同じチップ名 `OPL2EX` / `OPLLEX` を別のコアで提供するDLL。C ABI の応答をこれに揃える。ADPCM の実装の移植元 |
| [YMEngine](https://github.com/madscient/YMEngine)（madscient） | 標準ymfmチップをFmEngineApi準拠DLLにする実装。`OPM` を提供 |
| `extern/ymfm`（[madscient/ymfm-fix](https://github.com/madscient/ymfm-fix), submodule） | コアDSP実装。FM のエンジン(`fm_engine_base`)と、OPL2 / OPLL のレジスタの解釈を利用 |

RTL は GPL のコードを含む。本プロジェクトは RTL を振る舞いの情報としてだけ使い、
コードも表も写さない。

## 1. スコープ

対象は、Y8960 が YM3812 / YM2413 に独自の拡張をした2ブロックだけ。

| Y8960機能ブロック | チップ名文字列 | 実装クラス |
|---|---|---|
| 拡張OPL2部 | `OPL2EX` | `ymfm::y8960opl2ex` |
| 拡張OPLL部 | `OPLLEX` | `ymfm::y8960opllex` |

SSG・SCC・turboR PCM・1ビット音は DSAemuEngine（`SSGEX` / `SCCEX` / `TRPCM` /
`KEYCLICK`）、OPM は YMEngine（`OPM`）が、どちらも FmEngineApi 準拠のDLLとして提供して
いる。SSG と SCC に足された音量と定位のレジスタも、DSAemuEngine のチップが持つ。
Y8960 を使うアプリケーションが、必要なDLLを併用する想定とする。

## 2. レイヤー構成

```
┌─────────────────────────────────────────────┐
│ Layer 4: FmEngineApi.cpp / .h / .def          │  ← DLL公開Cファサード（不透明ハンドル）
├─────────────────────────────────────────────┤
│ Layer 3: FmEngine.h                           │  ← 複数チップ管理・排他・ゲイン・ミックス
├─────────────────────────────────────────────┤
│ Layer 2: FmChip.h                             │  ← チップごとのラッパー・外部メモリ・レート変換
├─────────────────────────────────────────────┤
│ Layer 1: y8960opl2ex / y8960opllex            │  ← チップ本体（opl2ex / opllex / y8960_adpcm / y8960_pan）
├─────────────────────────────────────────────┤
│ Layer 0: extern/ymfm                          │  ← fm_engine_base / fm_operator
└─────────────────────────────────────────────┘
```

## 3. Layer 1: チップ本体

### 3.1 共通の方針

- レジスタの意味、演算子の出力の桁、出力の合成、定位、リズムの位相とノイズ、
  リセット直後の LFO とノイズの状態は、RTL に合わせる。
- エンベロープと位相の刻みは ymfm-fix のものを使う。ymfm-fix は実チップの測定に
  合わせてあり、RTL のエンベロープとは、段が進む時刻が少し違う。
- ymfm のレジスタの解釈クラス（`opl_registers_base<2>` / `opll_registers`）は、
  内部状態が private で継承では変えられないので、フォークして
  `opl2ex_registers` / `opllex_registers` にしてある。`ymfm_opl.cpp` の static 関数と
  OPLL 専用のエンベロープの特殊化も外から使えないので、同じ計算を写してある。
  **サブモジュールを上げるときは、写した関数の差分を見て揃える。**
- チップは `fm_engine_base` から1チャンネルずつ標本を取り出し、定位を掛けて足す。
  リズムの音は `debug_operator()` / `debug_channel()` で演算子を直接引いて作る。
  足した結果は 16bit で飽和させる。

演算子の出力は `fm_operator<…>::compute_volume` を特殊化して作る。ymfm の 14bit の
値のうち RTL の演算子が持つ桁だけを残し、負の値を1の補数にする。このため、鳴って
いない演算子も負の半周期には −1 を出す（OPL2EX）。

### 3.2 y8960_pan（定位）

8bit の値を左右の倍率（1/256 刻み）にする。1 が左端、128 が中央、255 が右端で、間は
等パワー。0 は 1 と同じ。表は式から作る。

### 3.3 y8960opl2ex（拡張OPL2部）

| レジスタ | 行き先 |
|---|---|
| `0x07`, `0x09`-`0x0C`, `0x0F`-`0x12` | `y8960_adpcm` |
| `0x08` | `y8960_adpcm`（64K / ROM）。CSM と NOTE-SEL は効かない |
| `0x04` | FM と ADPCM の両方（IRQ のリセットと覆い） |
| `0xF6`-`0xFE`, `0xFF` | FM の ch0-8 の定位、ADPCM の定位 |
| それ以外 | FM |

`opl2ex_registers` が `opl_registers_base<2>` と違うのは、上の定位のほか、
`0x01` は WSE だけが効くこと、KSL の 1 と 2 の傾きが入れ替わっていること、リズムモードの
ch6-8 で `0xB6`-`0xB8` の KEY ON と EGT が効かないこと。

リズムの HH・SD・CYM は、位相を次のものから作る。RTL のスロットの順番と、位相を取り込む
時点から決まる。

| 音 | 使う位相 |
|---|---|
| HH | 1標本前の HH の位相と、2標本前の CYM の位相、ノイズ |
| SD | 1標本前の HH の位相の bit8 とノイズ |
| CYM | 1標本前の HH の位相と、1標本前の CYM の位相。基準は `0x80` |

ADPCM は、復号・線形補間・低域通過（25タップ）した値に定位を掛け、1/8 にして FM に
足す。

### 3.4 y8960_adpcm（ADPCM-B）

サンプルメモリは 256KB の番地空間で、実体は外から `set_regions()` で渡す区画の表。
どの区画にも入らない番地は、読むと 0、書くと捨てる。DSAemuEngine の
`src/y8960/Y8960Opl2exAdpcm.{h,c}` を C++ に移したもので、振る舞いを変えるときは
両方を見る。

### 3.5 y8960opllex（拡張OPLL部）

- 音色バンク（`0x40`-`0x48`）はチャンネルごとに持つ。`cache_operator_data()` が、
  チャンネルの選んでいるバンクの表を引くので、異なるバンクを同時に鳴らせる。
  リズムチャンネルも分岐せず同じ経路を通る。
- `0x10` 以降の番地は、下位4bit が 9-F のとき ch0-6 のミラーになる
  （`decode_address()`）。`0x40` と `0x50` の組も同じ。
- YM2413 の MO と RO は別々の端子で、カートリッジは RO を逆相で足す。リズムの符号は
  メロディと逆になる。
- HH の位相は、CYM の1標本前の位相と混ぜる。さらに bit5-1 だけは、混ぜた結果の
  1標本前の値から作る。

音色データはコンストラクタが4バンク分を設定する（出典・ライセンスは README 参照）。

## 4. Layer 2: FmChip.h

- `FmChipBase<ChipImpl>` が、書き込み・レート変換・スケーリングの共通部分。
  `Opl2exChip` / `OpllexChip` が、外部メモリと KEY ON の解釈を足す。
- **スケール**: チップの出力（RTL と同じ単位、16bit で飽和）を 1/65536 倍する。
  1チップの飽和が 0.5 になる。`OPL2EX` は DSAemuEngine と同じ音量になる。
- **レート変換** (`LinearResampler`): 線形補間。補間に使う2標本と位相を持ち越し、
  必要になった標本だけをチップから取り出す。`Generate` をどう区切っても出力は同じ。
- **外部メモリ** (`AdpcmMemory`): チップ自身の 256KB の RAM と、割り当ての表を持つ。
  割り当てが1つも無い間は RAM が、ある間は割り当てだけがチップから見える。
  チップが持つ外部メモリの名前は `chipMemories()` の表で決まり、表の添字が
  `FmEngine_GetMemoryName` の index になる。
- **クロック**: 既定のクロックは持たない。`createChip()` / `createChipByName()` は
  clock が 0 なら `nullptr` を返す。
- **タイマと IRQ**: 音に影響せず、C ABI から見えないので動かさない。

## 5. Layer 3: FmEngine.h

- 1つの mutex がチップ・ゲイン・待っている書き込みのすべてを守る。`generate()` は
  256サンプルごとに手放す。
- `write()` は原則その場でチップに書く。

### KEY OFF と KEY ON の重なり

ymfm はキー状態をサンプル生成時にしかエンベロープへ反映しない。標本を作らないまま同じ
演算子に KEY OFF → KEY ON を書くと、KEY OFF が無視される。これを防ぐため、まだ観測されて
いない変化に重なる書き込みが来たら待ち行列に入れ、前の状態のまま約2ms 分を生成してから
適用する。

- 重なりは演算子単位で見る。書き込みで KEY ON/OFF が変わる演算子は、
  `FmChip::keyTransition()` がメロディとリズムのレジスタから計算する。
  和音や、同時に鳴る打楽器は重ならない。
- 待っている間は、後続の FM の書き込みも順序を保って並ばせる。待ちは `generate()` の
  呼び出しをまたいで数える。重なりが多いと、適用が1回につき最大約2ms 遅れて累積する
  （未観測の状態を捨てないことを、タイミングの正確さより優先している）。
- 出力レートがチップより高いと、`generate()` を呼んでもチップが進まないことがある。
  観測済みとみなすのは、チップが1標本以上進んだときだけ。
- ADPCM のレジスタ（`FmChip::isImmediate()`）は待たない。`FM_ACCESS_RAM` のブロックは、
  `FmEngine_Write` から戻った時点で書き換わっている。

## 6. Layer 4: C ファサード

- ヘッダが宣言する19関数をすべてエクスポートする。`FmEngineApi.def` に同じ一覧を書いて
  おく。
- 仕様に定めの無い応答は DSAemuEngine に揃える。引数の検査の順序も同じ
  （`FmEngine_AddChip` は、名前の照合より先に、空の引数と clock 0 を見る）。
- どちらのチップも出力の端子が1組なので、部位を持たない。
- `OPL2EX` は仕様書の外部メモリの表に無いチップで、名前はエンジンが決める。
  DSAemuEngine と揃えて `ADPCM_B` にしてある。
- 例外は C の呼び出し側へ漏らさず、`FM_ERR_ALLOC` / `FM_ERR_UNAVAILABLE` にする。

## 7. ディレクトリ構成

```
Y8960emu/
├── extern/
│   └── ymfm/                      (submodule: ymfm-fix)
├── src/
│   ├── opl2ex.h/.cpp              拡張OPL2部
│   ├── opllex.h/.cpp              拡張OPLL部
│   ├── y8960_adpcm.h/.cpp         拡張OPL2部の ADPCM-B
│   ├── y8960_pan.h                定位
│   ├── FmChip.h                   Layer2: チップラッパー
│   ├── FmEngine.h                 Layer3: 複数チップ管理
│   └── FmEngineApi.h/.cpp/.def/.rc Layer4: DLL公開Cファサード
├── _test/
│   ├── smoke_test.cpp             DLL の全関数の応答、定位、音量、外部メモリ
│   ├── rtl_vector_test.cpp        RTL の出力との標本ごとの一致
│   ├── rtl_vectors.h              上の期待値（RTL のシミュレーションの出力）
│   ├── stream_test.cpp            Generate の区切り方によらず同じ波形が出ること
│   ├── keyoff_retrigger_test.cpp  続けて書いた KEY OFF → KEY ON
│   ├── chip_clock_test.cpp        クロック 0 の拒否と、渡したクロックが届くこと
│   ├── opllex_bank_test.cpp       拡張OPLLのチャンネル独立バンク
│   ├── opl2ex_wse_test.cpp        拡張OPL2の波形選択が WSE に従うこと
│   └── test_clocks.h              テストがチップに渡すクロック
├── doc/
│   ├── CHANGELOG.md
│   └── Y8960emu_Architecture.md   (本書)
├── CMakeLists.txt
└── README.md
```
