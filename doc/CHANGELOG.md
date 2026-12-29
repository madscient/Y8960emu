# CHANGELOG

WIPからの主な変更点の記録（開発経緯）。最終的な仕様は `README.md` および
`Y8960emu_Architecture.md` を参照。

## スコープ変更: 拡張SSG部（dual_ssg）を削除

当初は拡張SSG部（`ymfm::y8960ssg`, `src/dual_ssg.h/.cpp`）を本プロジェクトの
スコープに含め、SSG1/SSG2の2回路を1つの`FmChip`インスタンスに内包する設計で
実装していた。しかし以下の理由により、DCSG/SCCと同様にスコープ外とし、
`dual_ssg.h/.cpp` および関連コードを削除した。

- SSGはY8960においても機能拡張が無い（単体のYM2149相当を2回路搭載しているだけ）。
  拡張のないチップをこのプロジェクトで再実装する意味は薄く、
  [DSAemuEngine](https://github.com/madscient/DSAemuEngine) が
  FmEngineApi準拠のDLLとして `SSG` のチップ名文字列を既に提供している。
- 出力ミキシング方針（機能ブロックごとに `FmEngine_SetGain()` でパンを
  指定する）を採用したことで、OPL2/OPLLは実機のI/Oポート構成に合わせて
  `AddChip`を2回呼べば自然にパン設定できる一方、SSGは実機が単一I/Oポート対
  (`7FEAh`/`7FEBh`)でSSG1/SSG2を共有する構造のため、1インスタンスに2回路を
  内包する現行設計のままでは`SetGain`がSSG1/SSG2に対して同一のパンにしか
  ならないという非対称な問題が判明した。DSAemuEngineの`SSG`を使えば
  OPL2/OPLLと同様に`AddChip`を2回呼ぶ形に統一でき、この非対称性も解消できる。

削除したファイル: `src/dual_ssg.h`, `src/dual_ssg.cpp`。
`FmChip.h`・`CMakeLists.txt`・`_test/smoke_test.cpp`からも関連記述を削除。

## Layer 1: 拡張チップ実装 (src/)

### dual_ssg.h/.cpp （削除済み。以下は削除前の開発記録）
- `write()` の演算子優先順位バグ (`offset & 1 == 0` は `==` が `&` より優先されるため
  常に偽側に倒れていた) を `(offset & 1) == 0` に修正。
- 旧WIPは `ssg_resampler`（ymfm内部でFM系チップにSSGを内蔵する際の補助クラス）を
  誤用しておりコンパイル不可だった。単独チップとして `ssg_engine` を直接
  `clock()`/`output()` する `generate()` に書き直した。

### opl2ex.h/.cpp
- 当初 `ym3812` を「継承」する設計だったが、「合成」に変更した。
  ymfm内部の `fm_engine_base<opl_registers_base<N>>` は out-of-line
  テンプレート実装 (`ymfm_fm.ipp`) に依存しており、ymfm本体の.cpp群の外から
  直接叩くとビルド環境によってはリンクエラーになることが判明したため。
  `ym3812` の公開APIのみを経由する設計に変更して回避した。
  ADPCM-Bレジスタのルーティングは `ymfm::y8950` の実装（`ymfm_opl.cpp`）に準拠。

### opllex.h/.cpp
- **v1→v2の設計変更。** v1は `opll_base` を継承し、BANKレジスタ書き込み時に
  `set_instrument_data()` でチップ全体の音色テーブルを丸ごと差し替える方式だったが、
  これだと**あるチャンネルのBANK書き込みが他の全チャンネルの音色まで巻き込んで
  変えてしまう（後勝ち）**という、機能の目的（チャンネルごとに独立して
  OPLL/OPLL-X/OPLL-P/VRC7を選べること）そのものを壊す欠陥があった。
  v2では `ymfm::opll_registers` を丸ごとフォークした `opllex_registers` を新設し、
  チャンネルごとに現在のBANK選択を保持したうえで、音色キャッシュ計算時に
  「そのチャンネルが選んでいるバンクのテーブル」を参照するよう変更。
  これによりチャンネルごとに異なるバンクを"同時に"鳴らせるようになった。
  `opllex_bank_test.cpp` で無関係チャンネルへの影響がないこと、
  自チャンネルのBANK切替が実際に音色を変えることを回帰テストしている。
- リズムチャンネル(ch6-8, リズムモード時)もメロディチャンネルと同じ
  `ch_bank()`参照ロジックを分岐せず共通で使う設計とした
  （特別扱いする理由がない限り分岐を増やさない方針）。
- プリセット音色データは [Copyright free OPLL(x) ROM patches](https://github.com/plgDavid/misc/wiki/Copyright-free-OPLL(x)-ROM-patches)
  (David Viens, Hubert Lamontagne 作, CC BY-SA) のメロディ15音色分を4バンク分すべて転記。
  リズム3音色分は一次情報に個別記載が無かったため、同じ出典を採用している
  `ymfm::ym2413` のデフォルト音色データのリズム部分をそのまま転記した
  （4バンク共通。実機のリズム音色がバンクごとに異なるかどうかは未確認）。

## Layer 2〜4: DLLファサード (src/)

- `FmChip.h`: 新規作成。[YMEngine](https://github.com/madscient/YMEngine)
  (madscient) の実装パターンを踏襲し、`ChipType::Y8960_SSG` / `Y8960_OPL2` /
  `Y8960_OPLLX` を追加。
- `FmEngine.h` / `FmEngineApi.h` / `FmEngineApi.cpp` / `FmEngineApi.def` / `FmEngineApi.rc`:
  YMEngineから無変更で流用（チップ非依存の汎用層のため）。
- 出力ミキシング方針の決定: 当初「実機ミキサー仕様待ちの暫定」としていたが、
  実機はチップ外側に独立したデジタルミキサーを持ち機能ブロックごとに
  パンポットを指定する設計であることを踏まえ、チップ内部ではモノラル(L=R)を
  返すだけにとどめ、パン/ゲインは呼び出し側が `FmEngine_SetGain()` で
  指定する方針を最終仕様として確定した。

## スコープ決定

- DCSG / SCC は本プロジェクトのスコープ外と決定。Y8960でもこの2チップは
  機能拡張が無く、[DSAemuEngine](https://github.com/madscient/DSAemuEngine)
  （FmEngineApi準拠、チップ名 `DCSG` / `SCC` を提供）がアプリ側で利用可能なため。
- SSG も同様の理由に加え、実機のI/Oポート構造上の非対称性（本ページ冒頭参照）から、
  後日スコープ外に変更（DSAemuEngineの`SSG`を利用する方針に統一）。

## 命名の変更: チップ名シンボルとDLL名

- チップ名シンボルから`Y8960_`接頭辞を外し、`Y8960_OPL2` → `OPL2EX`、
  `Y8960_OPLLX` → `OPLLEX` に変更（`ChipType` enum・`FmEngine_AddChip()`に
  渡すチップ名文字列・`FmClock`定数・`FmChip::name()`の戻り値）。
  DLL名にすでにY8960が含まれており、チップ名側で重ねる必要がないため。
  ymfm派生クラス名 (`ymfm::y8960opl2ex` / `ymfm::y8960opllex`) は変更していない。
- CMakeターゲット名を `Y8960EngineApi` → `Y8960emuEngine` に変更。
  あわせて `FmEngineApi.def` の`LIBRARY`名と `FmEngineApi.rc` の
  `ProductName`/`InternalName`/`OriginalFilename` に残っていたYMEngine由来の
  `YMFMEngine` を修正した。

## 修正: 短い間隔の KEY OFF → KEY ON で KEY OFF が無視される

症状: 同じチャンネルに KEY OFF と KEY ON を短い間隔で書き込むと、KEY OFF が
効かず（リリースも再アタックも起きず）前の音がそのまま続く。

原因: `FmEngine::generate()` がキューの書き込みを全部適用してから一括生成して
いた。ymfm はキーオンビットの書き込みを即座にエンベロープへ反映せず、次の
サンプル生成時 (`fm_operator::clock_keystate`) にその時点のキー状態だけを見る
ため、1バッファ内の KEY OFF → KEY ON は「ずっと KEY ON」に見える。

対処: 兄弟リポジトリ YMEngine で同じ症状に入れた修正
（同一チャンネル衝突時のみ約2ms先行生成する方式、リズムレジスタの打楽器別
スロット分解を含む）を移植した。
- `FmChip::keyOnTransitionMask()` を追加し、`FmChipImpl` でチップ種別ごとに
  キーオン関連ビット (OPL2EX: 0xB0-0xB8 bit5 / 0xBD bit0-5、
  OPLLEX: 0x20-0x28 bit4 / 0x0E bit0-5) の変化をチャンネルスロットに変換。
- YMEngine 版からの差分: 対象を Y8960 の2チップに限定。両チップとも
  port によらず同一レジスタ空間なので、直前値キャッシュは port で分けない。
  OPL2 のチャンネルキーオンは 0xB0-0xBF ではなく実在する 0xB0-0xB8 に絞った。
- ADPCM-B の START (reg 0x07) は ymfm 側で書き込み時に即時処理される
  (`adpcm_b_channel::write` → `load_start()`) ため対象外とした。

見送り: `LinearResampler::process()` は毎回 +2 の余裕分を含めてチップを
進めるが、実際に消費した分しか位相から引かないため、呼び出しを分割するほど
チップ時間が出力時間より先行する可能性がある（コードを読んだ見立て・未検証。
YMEngine も同一実装）。本修正で衝突時に分割呼び出しが増えるが、今回の症状とは
別問題として手を付けていない。

## 修正: KEY OFF → KEY ON の衝突が多い／呼び出しが細かいと KEY OFF が消える

利用側（Y8960Sequencer）からの報告。前項の対策は、先行生成をその呼び出しの
`samples` の中でしか行わず、使い切った後の衝突は間を空けずに書き込んでいた。
- 衝突が多い: 240 サンプルずつの呼び出しで5チャンネル以上が同時に
  KEY OFF → KEY ON すると 96 サンプル × 数回で余地が尽き、後ろの
  チャンネル（リズム 0x0E など）の KEY OFF が消える。
- 呼び出しが細かい: generate(1) などでは先行生成が端数しか取れず、KEY OFF が
  1サンプル程度しか観測されない（リリースが聞こえない）。

対処: 衝突した書き込みを保留し、前の状態のまま `minKeyOnTickSamples()` 分を
生成し終えてから適用する。保留中の生成は呼び出しをまたいで数え、後続の書き込み
も保留が解けるまで適用しない。未観測の追跡（`m_keyDirtyMask`）は呼び出しの頭
ではなく、1サンプル以上生成した時点で打ち切るようにした。

見送り: 利用側の案「余地が尽きたら衝突した書き込み以降を次の呼び出しの頭で
適用する」は採らなかった。余地が尽きる直前に適用した書き込み（例: KEY OFF）は
まだ1サンプルも生成されていないので、次の呼び出しの頭で続き（KEY ON）を適用
すると、やはり観測されないため。
代償: 衝突1回ごとに適用が最大約2ms遅れ、同じ呼び出しに衝突が N 回あると最大
N × 約2ms 遅れる（設計から導いた値・遅れ量は測っていない）。この代償は
「KEY OFF/ON の状態は最低約2ms観測させる」を前提にしている。発音タイミングを
優先するなら、衝突時に生成する長さを縮めることになる。

## ymfm を 17decfa → 81aec25 に更新

上流の4コミットのうち、本DLLに効くのは 2252890（OPL2 の WSE ビットを実機どおり
扱う）だけ。81aec25（OPN）・6cc0c4a（OPZ）・e9f57df（サンプルのビルド）は、
本DLLがビルドしないファイルへの変更。

- OPL2EX: 波形選択（reg 0xE0-0xF5）が、reg 0x01 bit5（WSE）=1 のときだけ効く
  ようになった。以前は WSE と無関係に効いていた（`ymfm_opl.cpp` の
  `cache_operator_data()` が WSE を見ていなかった）。拡張OPL2部は YM3812 相当
  なので、実機に近づく変更として取り込んだ。この判断は「Y8960 の拡張OPL2部が
  YM3812 と同じく WSE を持つ」限り成立する。WSE を立てずに波形選択していた
  曲は、サインで鳴るようになる。`opl2ex_wse_test.cpp` を追加（17decfa では
  WSE=0 の項が FAIL）。
- OPLLEX: 影響なし。フォーク元の `opll_registers` と、フォークが借りている
  `ymfm_opl.h` の共通関数は変わっていない（上流の `ymfm_opl.h` の差分は
  `opl_registers_base` のコメント1行と `op_waveform()` のみ）。
  `opllex_bank_test.cpp` は更新前後とも全項 OK。

## FmEngineApi の改定に追従

FMEngineTest `ca502c5` の `docs/FmEngineApi.md` と `include/FmEngineApi.h` に
合わせた。本DLLが追従していなかった改定は次の3つ。

- `FmEngine_AddChip` の clock=0（標準クロック）の廃止
- 外部メモリを名前の文字列で指定する方式への変更
- `FmEngine_GetNativeRate` の廃止

### 変更点

- `src/FmEngineApi.h` を、FMEngineTest の `include/FmEngineApi.h` の写しに
  差し替えた。以後このファイルは直接編集せず、正本が変わったら写し直す。
- `FmEngine_AddChip`: clock が 0 なら `FM_ERR_INVALID_ARG` を返す。`FmClock` と
  `ChipEntry::defaultClock` を削除し、`createChip()` / `createChipByName()` /
  `FmEngine::addChip()` / `addChipByName()` のクロックの既定引数を無くした。
  引数の検査を名前の検索より先に行い、メモリ確保の失敗は例外を外へ出さずに
  `FM_ERR_ALLOC` で返す（YMEngine `7d8ed2d` と同じ形）。
- `FmEngine_GetNativeRate` を削除した。`FmChip::nativeRate()` は残してある
  （`chip_clock_test.cpp` が、クロックが届いたことを見るのに使う）。
- 外部メモリ: `FmEngine_GetMemoryCount` / `FmEngine_GetMemoryName` を追加し、
  `FmEngine_SetMemory` の第3引数を名前の文字列にした。`FmMemoryType` と
  `FmEngine_GetMemorySize` を削除した。OPL2EX が `ADPCM_B` を1つ持ち、OPLLEX は
  持たない。
- エクスポートは14関数（必須11、外部メモリ3）。変更前から
  `FmEngine_GetNativeRate` と `FmEngine_GetMemorySize` が減り、
  `FmEngine_GetMemoryCount` と `FmEngine_GetMemoryName` が増えた。

`FmEngine_SetMemory` は、引数の形のほかに次の挙動が変わった。変更前の挙動は
コードを読んだもので、走らせたのは OPL2EX に番号 2 を渡した場合だけ。

- 変更前は、どの番号を渡しても、どちらのチップでも `FM_OK` を返していた
  （`MemoryYmfmInterface::getRegion()` が ADPCM-B の領域に読み替える。OPLLEX では
  渡したメモリは使われない）。変更後は、OPL2EX に `ADPCM_B` を渡したときだけ
  受け付け、それ以外は `FM_ERR_INVALID_ARG` を返す。
- 未知の chip_id は `FM_ERR_INVALID_ARG` を返す。変更前は `assert` だけだった。

### 互換性

- **番号で指定する形でビルドした呼び出し側を、このDLLと組み合わせてはいけない。**
  DLL は第3引数の番号を文字列のポインタとして読む。
  **確認済み**: 変更前の形（第3引数に整数 2）で `FmEngine_SetMemory` を呼ぶ小さな
  プログラムを変更後のDLLに当てると、アクセス違反で落ちる。変更前のDLLでは
  `FM_OK` が返る（対照）。
  Y8960Sequencer `13050cb` は、チップを用意する処理の中で、2回路の OPL2EX
  それぞれにこの形で `FmEngine_SetMemory` を呼ぶ（ソースを読んだ。組み合わせて
  走らせてはいない）。呼び出し側は、`FmEngine_GetMemoryCount` の有無でDLLの
  世代を見分け、名前で指定する形に直す必要がある。
- clock に 0 を渡していた呼び出し側は `FM_ERR_INVALID_ARG` になる。変更前の
  既定値は、両チップとも 3,579,545 Hz だった。
- `FmEngine_GetNativeRate` / `FmEngine_GetMemorySize` を読み込む呼び出し側は、
  シンボルが見つからない。

前提: 番号で指定する形の呼び出し側と、このDLLを組み合わせて使わないこと
（仕様側の決定の前提と同じ）。

やり直しの値段: 外部メモリの名前 `ADPCM_B` を変えるなら、このリポジトリでは
`FmChip.h` の表の1行と `smoke_test.cpp`、README、設計書。ただし名前は外に出る値で、
DSAemuEngine の OPL2EX と揃えてあるので、変えるときは DSAemuEngine と、名前を
書いたアプリケーションにも及ぶ。

### 仕様に定めが無く、こちらで決めたこと

- OPL2EX の外部メモリの名前は `ADPCM_B`。OPL2EX は仕様書の「外部メモリの名前」の
  表に無いチップで、名前はエンジンが決める。同じチップ名を提供する DSAemuEngine
  `c3c2d18` が OPL2EX に `ADPCM_B` を使っているので、それに揃えた
  （DSAemuEngine の README とソースを読んだ）。
- 部位ごとのゲインの4関数はエクスポートしない。OPL2EX も OPLLEX も、チップの
  外のミキサーへモノラルで出す設計で、部位に分ける出力が無い。DSAemuEngine の
  OPL2EX / OPLLEX も部位を持たない（同上）。
- `FmEngine_SetMemory` の `data` が NULL のときと `size` が 0 のときは、変更前と
  同じく `FM_ERR_INVALID_ARG`（仕様はこの場合を定めていない）。
- `data` を複製せずに参照するのは、変更前のまま。複製か参照かを仕様は
  エンジンに任せているが、Y8960Sequencer `13050cb` は渡した後でメモリの中身を
  書くので（ソースを読んだ）、参照であることに依存している。チップからの
  書き込みを捨てるのも変更前のままで、こちらは仕様の定め（エンジンは `data` に
  書き込まない）にあたる。どちらも `smoke_test.cpp` に確認を足した。

### 見送ったこと

- `FmEngine_SetMemoryEx`（任意）のエクスポート。理由: 今回は既存の関数を改定に
  合わせる作業で、未実装の任意の関数を足すのは別の作業になる。仕様は、外部
  メモリのバスが外に出ているチップを扱うエンジンにエクスポートを勧めている。
  無い間は、チップからの書き込みを呼び出し側のメモリに反映させる構成（RAM の
  共有）を表せない。読み出しの共有は、同じ `data` を2回路に渡せばできる。
  足すときの値段: `MemoryYmfmInterface` に割り当ての表（番地の範囲、ポインタ、
  ROM か RAM か）を持たせ、重なりの検出と解除を書き、`.def` とテストを足す。
  YMEngine `ac29207` に番号で指定する形の実装がある（コミットの題と、テストの
  ファイルがあることしか見ていない）。
- ヘッダが正本の写しのままであることの自動検査（FMgenEngine の
  `cmake/CheckApiHeader.cmake` にあたるもの）。理由: 今回の作業の範囲外。今回は
  `diff` で正本との一致を確かめた。
- `FmEngine_Write` / `FmEngine_SetGain` / `FmEngine_GetGain` の chip_id の範囲検査。
  今は `assert` だけ（コードを読んだ）。仕様が未知の chip_id の戻り値を定めて
  いるのは外部メモリの関数だけなので、今回は触っていない。

### 確認

**確認済み**（Windows、MSVC 19.51 x64、Release。ymfm はこのリポジトリが記録して
いる `81aec25`。DLL は `CMakeLists.txt` から NMake Makefiles ジェネレータで
ビルドし、テストは `cl` で直接ビルドした）:

- `src/FmEngineApi.h` は、FMEngineTest `ca502c5` の `include/FmEngineApi.h` と
  一致する（`diff`）。
- DLL のエクスポートは14関数（`dumpbin /exports`）。仕様書の「エクスポート
  シンボル一覧」と突き合わせると、必須11のうち11、外部メモリ3のうち3、部位
  ごとのゲイン4のうち0で、`FmEngine_SetMemoryEx` は無い。一覧に無いエクスポートは
  無い。Visual Studio 18 2026 ジェネレータでビルドしたDLLも同じ14関数で、
  `smoke_test` が全項 OK。
- エクスポートされるのは `FmEngineApi.cpp` が定義した関数で、`FmEngineApi.def` から
  1行抜いてもエクスポートは変わらない（MSVC）。
- ビルドの警告は変更前と同じ2件（`FmEngine.h` の C4324、`FmEngineApi.cpp` の
  C4005）。
- `smoke_test` / `chip_clock_test` / `keyoff_retrigger_test` / `opl2ex_wse_test` /
  `opllex_bank_test` が全項 OK。後ろの3本の出力は、下の「動作確認」に記録して
  あったものと一字一句同じ（クロックに 3,579,545 Hz を明示しても、既定値だった
  ときと出力が変わらない）。
- 追加した項は、その挙動が無ければ落ちる（対照）。ソースの写しを1か所ずつ壊して
  ビルドし、走らせた:
  - clock=0 の検査を外す → `smoke_test` の clock=0 の2項と、`chip_clock_test` の
    reject 2項が FAIL
  - 名前を比べずに受け付ける → `smoke_test` の名前の拒否と `SetMemory(PCM)` の
    2項が FAIL
  - `FmEngine_SetMemory` が `FM_OK` を返すだけでメモリをつながない →
    `the chip plays it` が FAIL（差 0.0000）
  - `data` を複製する → `data is referenced` が FAIL
  - チップからの書き込みを通す → `chip writes never reach` が FAIL（4 bytes changed）
  - 変更前のソース（`28073e5`）に `chip_clock_test` を当てる → reject 2項が FAIL
- FMEngineTest `ca502c5` の `src/main.cpp` をビルドしたテストツールが、変更後の
  DLLをロードできる。OPL2EX と OPLLEX を 3,579,545 Hz で鳴らすパッチ（同リポジトリの
  `opl2.json` / `opll.json` の内容を、チップ名だけ替えて使った）を WAV に書き出すと、
  変更前のDLLで書き出したものとバイト一致する（無音ではない）。ログには、変更後の
  DLLで `[MEM] OPL2EX ADPCM_B` の行が、変更前のDLLで
  `FmEngine_GetMemoryCount is not exported` の断りが出る。
- MinGW-w64 の g++ 8.3.0 でも、README の直接ビルドのコマンドの形でDLLと
  `smoke_test` / `chip_clock_test` をビルドでき、全項 OK。

**未検証**:

- Linux / macOS でのビルド（手元に無い）。
- `FmEngine_AddChip` が `FM_ERR_ALLOC` を返す経路（メモリ確保を失敗させていない）。
- 実際のアプリケーションとの組み合わせ。名前で指定する形に直した呼び出し側は、
  上のテストとテストツールしか無い。

## Y8960 の RTL・ymfm-fix・DSAemuEngine への追従

3つをまとめて行った。

- Y8960_Cartridge の RTL `88f29ad`（v0.9.23）に、2チップの振る舞いを合わせた
- サブモジュール `extern/ymfm` を、aaronsgiles/ymfm `81aec25` から
  madscient/ymfm-fix `7293cf7` に替えた
- `FmEngineApi` の応答を DSAemuEngine `ac4bc13` に揃えた

### 外から見える変化

- **音量が約 9 dB 下がる**。中央の定位で L と R が 0.707 倍になったぶん（3 dB）と、
  チップの出力のスケールを DSAemuEngine に揃えたぶん（6 dB）。以前の音量で鳴らすなら
  `FmEngine_SetGain` に約 2.8 を渡す。最後の切り詰めも、なだらかな飽和（1.5 で
  頭打ち）から ±1.0 の切り詰めに変えた。
- 出力がステレオになった。定位のレジスタは OPL2EX が `0xF6`-`0xFF`、OPLLEX が
  `0x50`-`0x58`。以前は、機能ブロックごとに `SetGain` で定位する前提でモノラルに
  していた。RTL がチャンネルごとの定位を持ったので、その前提が無くなった。
- `FmEngine_SetMemory` は `data` を複製する。以前は参照だった。渡した後に中身を書く
  呼び出し側は、`FmEngine_SetMemoryEx` で `FM_ACCESS_RAM` として割り当てる形に直す
  必要がある。以前の版が参照を保った理由だった Y8960Sequencer は、`90b6e17` では
  本エンジンを使わず DSAemuEngine を使っている（ソースを読んだ）。
- 部位ごとのゲインの4関数と `FmEngine_SetMemoryEx` をエクスポートした（19関数）。
- `FmEngine_Create(0)` は 48000 Hz、`FmEngine_Generate` の 0 サンプルは `FM_OK`、
  `FmEngine_SetMemory` の `size` 0 は `FM_OK`、`FmEngine_AddChip` の `out_id` と
  `FmEngine_GetGain` の出力は `NULL` でもよい、`FmEngine_Inquiry` と
  `FmEngine_GetSupportedChip` はハンドルを見ない、`Write` / `SetGain` / `GetGain` は
  未知の `chip_id` で `FM_ERR_INVALID_ARG`（以前は `assert` だけ）。
- `FmEngine_Write` は 4096 件で頭打ちの待ち行列を通さない。以前は、1回の `Generate` の
  間に 4096 件を超えて書くと、超えた分が黙って捨てられた。
- 音の変化は、下の RTL との一致と、ymfm-fix の修正（OPL2 / OPLL のエンベロープ、位相、
  ビブラート、リズム、番地のミラー）による。

### 修正: Generate を呼ぶたびに音が飛び、音程が上がる

`LinearResampler::process()` は、呼ぶたびに余分に作った標本を捨てていた。前に
「見立て・未検証」と書いた件で、実際に起きていた。OPL2EX の正弦波（440 Hz）の
音程のずれ（セント、**確認済み**。変更前と後の DLL を同じ書き込みで鳴らし、
零交差から求めた）:

| 1回の Generate のサンプル数（48000 Hz） | 64 | 256 | 480 | 512 | 1024 | 4800 |
|---|---|---|---|---|---|---|
| 変更前 | +44.2 | +12.0 | +6.4 | +5.5 | +2.3 | +0.5 |
| 変更後 | −0.03 | −0.03 | −0.03 | −0.03 | −0.03 | −0.03 |

補間に使う2標本と位相を持ち越し、要る標本だけをチップから取り出す形にした。
残る −0.03 は、チップのレート（クロック / 72）を整数に切り捨てているぶん。

### RTL との突き合わせ

**方法**: RTL の `opllex` と `opl2`（ADPCM を含む）を Yosys の `write_cxxrtl` で C++ に
変換し、同じ書き込みの台本を RTL と `y8960opllex` / `y8960opl2ex` に流して、
標本ごとに比べた。RTL と本体の一定の遅れ（3〜5標本）は合わせた。残差は、差の2乗和を
RTL の出力の2乗和で割った値。変換した RTL と道具はリポジトリに入れていない
（RTL が GPL を含むため）。作り直すには、上の2モジュールを変換し、クロックと書き込みを
与える駆動部を書く。

**OPLLEX**（**確認済み**）

| 台本 | 結果 |
|---|---|
| 正弦波（定位 0 / 1 / 64 / 128 / 200 / 255）、AM、PM | 2万標本まで全標本が一致 |
| プリセット 4バンク × 15 音色（各 5500 標本） | 59 音色が残差 0.021 以下。OPLL-P の 15 番だけ大きい |
| BD / SD / TOM | 残差 0.018 / 0.0013 / 0.002 |
| HH / CYM | 1打目は一致。打ち直すたびに位相がずれ、3打で残差 0.46 / 0.14 |
| テストレジスタ（bit ごと） | 残差 0.001〜0.06 |
| 番地のミラー | 99.9% の標本が一致 |

OPLL-P の 15 番は、変調器のフィードバックが最大で、1標本の差が時間とともに広がる。

**OPL2EX**（**確認済み**）

| 台本 | 結果 |
|---|---|
| 正弦波、波形 0-3、KSL 1-3、テストのビット | 99.9% 以上の標本が一致（違いは打鍵の瞬間の1標本） |
| WSE の切り替え | 99.7% |
| FM（CON 0 / 1、FB 0 / 4 / 7） | 98.8〜99.95% |
| AM / PM | 99.8% / 97% 前後。PM の残りは 27 以下の差 |
| エンベロープ（減衰、立ち上がり、KSR、遅い減衰） | 残差 0.00006〜0.00045 |
| リズム5音、減衰しない設定 | 99.4%（違いは打鍵の前後の数標本だけ） |
| リズム5音、減衰する設定、位相を揃えて打つ | 残差 0.0004〜0.01 |
| ADPCM（再生、繰り返し、CPU からの直接合成、書き込み） | 93〜100% が一致。残りは打ち始めの時刻の1標本差 |

DSAemuEngine `e6aacef` は、別に RTL を走らせて、OPLLEX の HH と CYM の位相について
同じ結論（混ぜる相手と時点）に達している（コミットを読んだ）。

**残っている違い**

- エンベロープの段が進む時刻が、演算子によって最大3標本（約 60µs）違う。
- チャンネルをまたぐ打鍵の時刻が、書き込みの間隔によって1標本違う。HH と CYM は2つの
  チャンネルの位相を混ぜるので、これがそのまま波形の違いになる。

RTL のエンベロープは OPL2 側が jtopl で、2標本ごとの近似を含む。ymfm-fix は実チップの
測定に合わせてあるので、標本単位で RTL に寄せることはしなかった。

### RTL に合わせた結果、YM3812 と違うもの

どれもカートリッジで足した変更ではなく、RTL の元の jtopl にある
（**確認済み（読解）**。カートリッジの写しと、jotego/jtopl の `526eacd` で、該当する行が
同じ）。RTL か jtopl が直ったら、合わせて直す。

| 所 | RTL と本エンジン | YM3812 | 直す値段 |
|---|---|---|---|
| KSL の 1 と 2 | 1 が 1.5dB/oct、2 が 3dB/oct（YM2413 の並び） | 逆 | `opl2ex.cpp` の KSL の1行と、`rtl_vectors.h` の作り直し |
| `0x08` の NOTE-SEL | 効かない（コードの注記は「未実装」） | 効く | `opl2ex.cpp` の `cache_operator_data()` のキーコード |
| `0x08` の CSM | 効かない（ビットを覚えるだけ） | 効く | `opl2ex.h` の `csm()` と、タイマを動かすこと |
| CYM の基準の位相 | `0x80`（YMF262 の値） | `0x100` | `y8960opl2ex::generate()` の1行 |
| リズムモードの `0xB6`-`0xB8` の KEY ON | 効かない | リズムの KEY と OR | `opl2ex.cpp` と `FmChip.h` の KEY の計算 |
| リズムの音の EGT | 効かない | 効く | `opl2ex.cpp` の1行 |

YM3812 の列の根拠:

- 6つとも、YM3812-LLE（nukeykt、`fmopl2.c`）を読んだ。KSL は、YM3812 Application
  Manual の表 3-4 も同じ。
- 6つとも、実物の YM3812 でも確かめた（**確認済み**。2026-12-30、1個、3本ずつ録音。
  基準は録る前に決めた）。

| 所 | 実物の YM3812 | jtopl `526eacd`（HDL のシミュレーション） |
|---|---|---|
| KSL 1 / 2 の減衰（F-num 960、ブロック 4） | 12.0 / 6.0 dB | 6.0 / 12.0 dB |
| NOTE-SEL | 0 で F-num の b9、1 で b8 | 効かない |
| CYM の振れ幅（TOM の正弦波の振幅を1） | 2.00（`0x100`） | 1.42（`0x80`） |
| リズム中の `0xB6`-`0xB8` の KEY ON（5つの太鼓） | 鳴る（太鼓のビットと 0.2 dB 以内） | 鳴らない |
| リズム中の EGT 1（5つの太鼓） | SL で留まる | 落ち続ける（EGT 0 と同じ） |
| CSM | 18 オペレータの全部が、タイマー1の始動と、あふれのたびに短くキーオンする | 鳴らない |

CSM の細かい動き（実物の YM3812）: 動いているタイマーに CSM のビットだけを立てても、次の
あふれまで鳴らない。タイマー1のマスクは関係なく、タイマー2では鳴らない。AR 15 の音は鳴り、
AR 13 と 12 は鳴らない（キーオンがごく短い）。レジスタで押したままの音は鳴り直さない。

リズム中の KEY ON は、YM3812 Application Manual（20 ページ）が 0 にするよう求めている
使い方なので、仕様どおりの曲では違いが出ない。

jtopl に出ている課題は、KSL（jotego/jtopl#23）、CYM（jotego/jtopl#24）、リズムの2つ
（jotego/jtopl#25）、CSM（jotego/jtopl#27）、NOTE-SEL（jotego/jtopl#21）。NOTE-SEL の向きの
測定値は、#21 に書いた。CSM と NOTE-SEL は、jtopl の README にも未実装と書いてある。
NOTE-SEL は、カートリッジの `history.md` にも既知の残差として載っている。

上流の jtopl の `jtopl_acc.v` には、チャンネル 1〜3 のキャリアを 3・2・2 dB 下げる段もある
（実物の YM3812 は9チャンネルとも同じ。jotego/jtopl#26）。カートリッジは
`opl2_patch/jtopl_acc.v` に差し替えていてこの段を持たないので、本エンジンにも無い。

KSL は、DSAemuEngine の OPL2EX が YM3812 と同じ向きなので、2つのエンジンで違う
（**確認済み**。1オクターブの減衰が、本エンジンは KSL 1 で 1.55 dB、2 で 3.05 dB、
DSAemuEngine は 3.02 dB と 1.88 dB）。NOTE-SEL と CSM も、DSAemuEngine の文書では効く
（文書を読んだ）。

### 決めたことと前提

- **RTL を正とする**。仕様書と RTL が違うときは RTL に合わせる。前提: 本エンジンの
  目的が、カートリッジで鳴る音の再現であること。
- **エンベロープと位相は ymfm-fix に従う**。前提: RTL がこの部分の実チップとの違いを
  意図していないこと。
- **音量は DSAemuEngine の OPL2EX に揃える**。OPLLEX は RTL の OPL2 部との比を保った
  結果、DSAemuEngine の OPLLEX より約 0.6 dB 小さい。やり直しの値段は `FmChip.h` の
  `kScale` 1つと `smoke_test.cpp` の期待値2つ。ただし聞こえる音量が変わる。
- **ADPCM は DSAemuEngine の実装を移した**（`src/y8960/Y8960Opl2exAdpcm.{h,c}`、
  `d539f31`）。ymfm の `adpcm_b_engine` は YM2608 / Y8950 の挙動で、RTL の番地の計算、
  フラグ、出力のフィルタと違う。
- **ADPCM のレジスタは KEY OFF/ON の待ちに並ばせない**。`FM_ACCESS_RAM` のブロックが
  `FmEngine_Write` から戻った時点で書き換わるようにするため（DSAemuEngine と同じ）。
  代償として、待ちが起きている間に書いた FM と ADPCM の間で、最大約2ms × 重なりの
  回数だけ時刻がずれる。
- **排他を1つの mutex にした**。以前のロックフリーの待ち行列は、書き込みのスレッドが
  1つであることを前提にし、あふれた書き込みを捨てていた。前提: `Generate` が
  256 サンプル（48000 Hz で 5.3ms ぶん）を作る間、ほかのスレッドが待てること。
  2チップで中央値 0.23ms だった（1台の PC で測った）。
- **チップを `ym3812` の合成から `opl_registers_base<2>` のフォークに変えた**。
  チャンネルごとの出力と、KSL や EGT の違いは、`ym3812` の公開 API からは作れない。
  サブモジュールを上げるときに、写した関数の差分を見る手間が増える。

### 見送ったこと

- **SSG・SCC・turboR PCM・1ビット音・OPM を足すこと**。理由: DSAemuEngine と YMEngine が
  FmEngineApi 準拠で提供している。スコープ外とした以前の根拠のうち、「SSG と SCC には
  拡張が無い」と「OPL2 部と OPLL 部は2回路ある」は、いまの RTL には当てはまらない
  （SSG はチャンネルごとの音量と定位、SCC は定位を持ち、OPL2 部と OPLL 部は1回路。
  トップの RTL を読んだ）。DCSG は RTL から無くなった。
- **`y8960opl2ex` のステータスとデータの読み出し、状態の保存**。以前のクラスには
  あったが、C ABI から呼ばれず、試験も無かったので落とした。`y8960_adpcm` の
  `status()` と `read_data()` は残してある。足すなら、FM のステータスとの合成と
  `y8960_adpcm` の保存を書き、RTL の読み出しと突き合わせる。
- **レート変換を線形補間より良いものにすること**。今回の3つの依頼に入らない。

### 確認

**確認済み**:

- MSVC（Visual Studio 2022、x64、Release）と g++ 10.2（Debian）の両方で組め、
  `_test/` の7本が全項 OK。エクスポートは19関数。
- `src/FmEngineApi.h` は、FMEngineTest `de5b472` と DSAemuEngine `ac4bc13` のものと
  一致する（`cmp`）。
- DSAemuEngine の DLL と本 DLL に、引数の端の値を含む 49 項目の呼び出しをして、応答が
  全部同じ。変更前の DLL は、呼べた 26 項目では同じで、8 項目が違い、残りは関数が無いか
  `assert` だけだった。
- 音量の差（打鍵の 50ms 後からの RMS、DSAemuEngine `ac4bc13` に対して）: OPL2EX の
  FM と BD / TOM は 0.01 dB 以内、SD / CYM / HH は 0.2〜0.6 dB 小さい、ADPCM は
  0.1 dB 小さい。OPLLEX は 0.6〜1.3 dB 小さい（最も違うのは OPLL-X の 3 番）。
  OPLLEX の BD は 50ms でほぼ消える（−94 dBFS）ので、この比べ方では分からない。
- テストの判別力: 本体を1か所ずつ壊した 37 の版は、どれも7本のうちの1本以上が
  落ちる（壊さない版は全項 OK）。壊したのは、音量・飽和・定位・RTL に合わせた各所・
  KEY の待ち・外部メモリ・レート変換。
- 変更前のソースに新しいテストを当てると、`stream_test` が 10 項、
  `keyoff_retrigger_test` がミラーの番地の 6 項で落ちる。
- 生成中に、ほかの3つのスレッドから `Write`・`SetGain`・`SetMemoryEx` などを呼び続けて、
  ThreadSanitizer の報告が無い。`setGain` の排他だけを外した版では報告が出る（対照）。
- 7本のテストと上の呼び続ける試験を、AddressSanitizer と UndefinedBehaviorSanitizer を
  付けて走らせた。報告は1種類だけで、`smoke_test` が `FmEngine_SetMemoryEx` に範囲外の
  `access` を渡す項で出る（列挙型の値域の外の読み出し）。`FmEngineApi.h` は写しなので
  型を変えていない。最適化した MSVC と g++ の版で、この値はどちらも拒否される。
- README の g++ のコマンドを抜き出して走らせると、`.so` が警告なしで組め、試験が全項
  通る。Linux の CMake の成果物は `build/libY8960emuEngine.so`（要求の版だけを 3.18 に
  下げた写しで組んだ）。

**未検証**:

- 実機のカートリッジの録音との比較。比べた相手は RTL のシミュレーションだけ。
- 実際のアプリケーションとの組み合わせ。
- 新しい音の聴感。
- macOS でのビルド。
- `FM_ERR_ALLOC` を返す経路（メモリ確保を失敗させていない）。

`_test/rtl_vectors.h` は、上の台本のうち RTL と全標本が一致する 48 標本の区間を、
RTL の出力から切り出したもの（47 本）。2本だけ、打鍵の時刻が1標本ずれる台本に許容幅を付けて
ある（`steady-key` は 20、`steady-egt` は 160。振幅は 3400 と 4700）。

## 動作確認（`40298b9` 時点）

`smoke_test.cpp`:
```
supported chips: 2
  - OPL2EX
  - OPLLEX
[OK] GetSupportedChip is null past the last chip
[OK] GetSampleRate
[OK] AddChip(OPL2EX) -> 0, id=0
[OK] AddChip(OPLLEX) -> 0, id=1
[OK] AddChip(NOSUCHCHIP) -> -2 (expect -2)
[OK] AddChip(OPL2EX, clock=0) -> -1 (expect -1)
[OK] rejected AddChip adds no chip
[OK] SetGain / GetGain round trip
[OK] OPL2EX has one external memory, ADPCM_B
[OK] OPLLEX has no external memory
[OK] unknown chip_id: GetMemoryCount is 0, GetMemoryName is null
[OK] SetMemory rejects a name the chip does not have, the wrong case, and null
[OK] SetMemory rejects a chip without the memory and an unknown chip_id
[OK] SetMemory(ADPCM_B) -> 0 and the chip plays it (max diff from no memory 0.1940)
[OK] SetMemory(PCM) -> -1 and the output stays as with no memory (max diff 0.0000)
[OK] data is referenced, not copied: bytes written after SetMemory are played (max diff 0.0000)
[OK] chip writes never reach the data given to SetMemory (0 bytes changed)
[OK] Generate -> 0
[OK] NaN check
[OK] Inf check
ALL PASSED (0 failures)
```

`chip_clock_test.cpp`:
```
[OK] reject OPL2EX clock=0
[OK] reject OPLLEX clock=0
[OK] reject unknown name
[OK] pass OPL2EX clock 3579545 -> 3579545, 7159090 -> 7159090; native 49715 -> 99431
[OK] pass OPLLEX clock 3579545 -> 3579545, 7159090 -> 7159090; native 49715 -> 99431
ALL PASSED (0 failures)
```

`opllex_bank_test.cpp`:
```
[OK] ch1 BANK=OPLL write does not affect ch0 output
[OK] ch1 BANK=VRC7 write does not affect ch0 output
[OK] ch0 actually produces sound (sanity check)
[OK] ch0's own BANK change actually alters ch0 output (control test)
[OK] rhythm channel (BD) follows its own channel's BANK too
[OK] default (CC BY-SA) presets produce sound
[OK] default presets differ across all 4 banks
```

`keyoff_retrigger_test.cpp`:
```
[OK] OPL2EX batch dip : held=0.1238 min1ms=0.0011 tail=0.1238
[OK] OPL2EX crowd dip : held=0.1238 min1ms=0.0013 tail=0.1238
[OK] OPL2EX tiny  dip : held=0.1238 min1ms=0.0000 tail=0.1238
[OK] OPLLEX batch dip : held=0.1100 min1ms=0.0013 tail=0.1101
[OK] OPLLEX crowd dip : held=0.1100 min1ms=0.0009 tail=0.1101
[OK] OPLLEX tiny  dip : held=0.1100 min1ms=0.0000 tail=0.1101
[OK] OPLLEX batch hit : attack=0.2184 held=0.0000 after OFF/ON=0.2168
[OK] OPLLEX crowd hit : attack=0.2184 held=0.0000 after OFF/ON=0.2151
[OK] OPLLEX tiny  hit : attack=0.2184 held=0.0000 after OFF/ON=0.2148
```
batch は `9c687c8` より前のヘッダで FAIL、crowd は `9c687c8` で3件とも FAIL
（リズムは `after OFF/ON=0.0000`）、tiny は `9c687c8` で OPL2EX のみ FAIL
（OPLLEX は `9c687c8` でも通る）。

`opl2ex_wse_test.cpp`:
```
[OK] WSE=0: waveform select ignored (min=-0.1245, expect < -0.05)
[OK] WSE=1: half-sine selected    (min=0.0004, expect > -0.01)
```
