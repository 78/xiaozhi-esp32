# XIAO ESP32-C6 firmware license audit

確認日：2026-12-10（Asia/Tokyo）

## 1. 監査対象

- Repository: `78/xiaozhi-esp32`; working copy `main`, HEAD `4477b3bc53a004988f9b0deb85e317c12f8f45c4`（監査時点のmain）。
- 作業開始前からの差分: `main/CMakeLists.txt`, `main/Kconfig.projbuild`, `scripts/build.py`, `main/boards/seeed/xiao-esp32-c6/`と監査資料。今回のフォント作業で`main/CMakeLists.txt`と`main/idf_component.yml`を変更し、第三者通知・監査資料・CSVを更新した。2026-12-10にcommit `4477b3b` をForkのmainへpush済み。ユーザー報告により実機書き込み・基本動作テストも完了。
- Board: Seeed Studio XIAO ESP32-C6, target `esp32c6`, ESP-IDF 6.0.1, ESP-SR 2.4.7, Python 3.13.13。
- `sdkconfig`: `CONFIG_USE_ESP_WAKE_WORD=y`, `CONFIG_SR_WN_WN9S_HILEXIN=y`, `CONFIG_SR_WN_WN9S_HIESP` not set; `CONFIG_LIBC_PICOLIBC=y`.
- `dependencies.lock` pins resolved component versions. It is not itself an inventory of firmware contents.

## 2. 実際にビルドしたファームウェア

- Target/board: ESP32-C6 / `xiao-esp32-c6`.
- `build/xiaozhi.bin`: 2,210,864 bytes; SHA-256 `8504B07BC561FE39B3E8C92A556230FA75390BE1C0C0E02BF8D8DA69D3CA9162`.
- `build/generated_assets.bin`: 395,915 bytes; SHA-256 `F91AE2F3A5E8684FABE83C6C3A93635FDED5FFFCC7686A8B1B8813B2CFA0D4DE`.
- `build/merged-binary.bin`: 3,541,643 bytes; SHA-256 `325A3A72A24E645F02461139541B9A29D29EFDF6A0C9FB859729ED9545A26B45`.
- `build/flash_args` flashes app at `0x10000`, generated assets at `0x300000`; `partitions/v2/4m.csv` reserves 2.9375 MiB factory app and 1 MiB assets. The build log reports app image `0x21bc30` bytes and `0xd43d0` bytes free (28%) in the app partition. Merged image fits in 4 MB.
- Current build `sdkconfig` has `CONFIG_LANGUAGE_JA_JP=y`, `CONFIG_SR_WN_WN9S_HILEXIN=y`, `CONFIG_SR_WN_WN9S_HIESP` unset, and 4MB flash. Build log `build/log/idf_py_stdout_output_9516` records `Processing language: ja-JP`, `wakenet models: wn9s_hilexin`, and `Added wakenet model: wn9s_hilexin`. This verifies configuration/packaging, not physical display output.
- The resulting binaries were produced by the current `ja-JP` build. `build/xiaozhi.bin` is 2,210,864 bytes; generated assets are 395,915 bytes and merged binary is 3,541,643 bytes. The app partition build summary leaves 0xd43d0 bytes (about 28%). Recorded pre-change Japanese baseline was 2,210,112 bytes for app and same 395,915/3,541,643-byte assets/merged binary: app difference +752 bytes; because the baseline build is not reproducible evidence captured in this session, this delta is descriptive and not proof of causation. Both merged images fit the fixed 4MB layout.

### Japanese locale and fonts

2026-12-10 PR #1 adds the display-only Japanese label `ハイ・レイシン` and a `WAKE_WORD_DISPLAY_NAME` locale entry so the glyphs are included in the locale's font-generation input. This source change has not yet been rebuilt; the binary hashes above describe the earlier tested firmware and do not include this PR change.

The current build uses Japanese locale (`CONFIG_LANGUAGE_JA_JP=y`) while retaining the existing `wn9s_hilexin` wake word; this font task did not change ESP-SR or wake-word configuration. Japanese locale sound files are included by the asset build and remain a separate licensing item.

The C6 board selects `font_noto_sans_basic_14_1` / `font_material_symbols_14_1` in `main/CMakeLists.txt`; the 128×64 display uses a 16-pixel line box (four rows) per the Noto font component documentation. `78/xiaozhi-fonts` says the basic charset is built from the locale's `language.json` strings. The generated 14px font source confirms an explicit subset containing selected hiragana, katakana, and kanji—not all kana or all Japanese kanji. The expected static UI glyph coverage therefore depends on the strings actually used by this locale. For variable Japanese conversation text, `main/assets.cc` advertises `glyph_push: true` with charset `basic`; `main/protocols/protocol.cc::AddClientCapabilities` sends the font descriptor, and `main/protocols/text_glyph_payload.cc` parses pushed glyphs. Actual Japanese server responses with pushed kanji have not been verified. If the service does not send compatible glyph payloads, characters outside the installed subset are not guaranteed to render.

The C6 build continues to use 128×64 `OledDisplay`; the change does not alter its driver, UI layout, emotion icon/animation routines, or state transitions. `main/CMakeLists.txt` selects `font_noto_sans_basic_14_1` and `font_material_symbols_14_1`; the OLED also references `font_material_symbols_30_1` and `font_noto_emoji_30_1`. The generated Japanese charset is a curated subset, not complete hiragana/katakana or all JIS/Unicode kanji. Static UI strings are expected to be part of the generated locale charset; arbitrary Japanese conversation text is not guaranteed unless its glyph is in the subset or supplied through the existing glyph-push mechanism. 2026-12-10：ユーザー報告ではフォント変更版を含む現行ファームウェアの実機テストは完了し、問題なし。任意の日本語文字の網羅性やglyph-pushの全ケース、長時間安定性等は別途評価項目として残る。

## 3. 含有物の識別方法と限界

判定根拠は `sdkconfig`, `dependencies.lock`, `main/CMakeLists.txt`, C6 board config, component manifests, `build/xiaozhi.map`, `build/project_description.json`, asset-generation log and flash argsです。Component Managerが依存解決したこと、コンポーネントがコンパイルされたこと、mapにアーカイブメンバーがリンクされたこと、バイナリ/asset領域へデータを埋め込んだことを区別しました。

`build/xiaozhi.map`にESP-IDF本体と複数の外部アーカイブが記録されています。今回のC6 mapには`78__xiaozhi-fonts`はありますが、`espressif2022__esp_emote_expression` / `esp_emote_gfx`はありません。`font_maison_neue*`および`font_puhui*`もありません。map上で`font_noto_sans_basic_14_1`, `font_material_symbols_14_1`, `font_material_symbols_30_1`, `font_noto_emoji_30_1`はリンク済みです。`font_noto_emoji_30_4`はアーカイブメンバーの記載のみで配置アドレス0のため最終リンク対象ではありません。別の一般的モデムコードは実行時に使われない場合があります。

## 4. ライセンス一覧

| Component / material | Resolved version | License / status | Firmware inclusion evidence | Commercial redistribution assessment |
|---|---:|---|---|---|
| Xiaozhi ESP32 repo code | HEAD `aef367f` | MIT (`LICENSE`) | `libmain.a` and project sources | 商用利用・改変・バイナリ配布可。著作権・許諾表示保持。商標権は別問題。 |
| ESP-IDF built-in code | 6.0.1 | Apache-2.0 default, with third-party exceptions per `docs/en/COPYRIGHT.rst` and source headers | linked IDF archives in map | Apache obligations apply; component exceptions/runtime libraries must be handled individually. Source publication of proprietary app not required by Apache alone. |
| ESP-SR and WakeNet9s | 2.4.7 | ESPRESSIF MIT; “use on all ESPRESSIF SYSTEMS products” restriction | C6 `libwakenet.a`; selected model packaged in assets; runtime loaded | On Espressif C6 platform compatible with product limitation, subject to notices. Phrase/model rights and model binary resale remain separately unverified; written Espressif terms required. |
| `espressif/cjson` | 1.7.19~2 | MIT | `libespressif__cjson.a` | MIT notice required. |
| `espressif/dl_fft` | 0.8.0 | MIT per resolved package metadata | `libespressif__dl_fft.a` | Include matching-version original notice/license. |
| `espressif/esp-dsp` | 1.8.0 | Apache-2.0 | `libespressif__esp-dsp.a` | Include license, notices, retain attribution; no app source-publication obligation. |
| `espressif/esp_audio_codec` | 2.5.0 | Espressif Modified MIT (Espressif products only) | `libespressif__esp_audio_codec.a` | C6 is Espressif silicon/product; retain full restrictive notice. |
| `espressif/esp_audio_effects` | 1.3.0~1 | Espressif Modified MIT (Espressif products only) | `libespressif__esp_audio_effects.a` | Same limitation/notices. |
| `espressif/esp_codec_dev` | lock value | Apache-2.0 | `libespressif__esp_codec_dev.a` | Include matching license/NOTICE. |
| `espressif/esp_image_effects`, `esp_new_jpeg` | lock values | ESPRESSIF MIT | map archives | Preserve component notices; confirm applicable Espressif-product scope in each fixed version. |
| `espressif/esp_mmap_assets`, `button`, `mqtt` | lock values | Apache-2.0 per package LICENSE/manifest | map archives | Apache obligations; preserve notices. |
| `espressif2022/esp_emote_expression`, `esp_emote_gfx` | expression 1.0.2; gfx lock value | Apache-2.0 per package metadata | Excluded from this C6 dependency graph and map | Not in the audited C6 binary; do not infer from repository/other-board presence. |
| `78/esp-wifi-connect` | 4.0.0 | MIT | map archive | Include notice. |
| `78/esp-ml307`, `78/uart-eth-modem`, `78/uart-uhci` | 3.8.3 / 0.7.1 / 0.4.1 | Apache-2.0 per available manifests/files; `uart-uhci` original file needs acquisition/check | map archives | Include exact pinned-version Apache text/notices. Unused runtime function does not erase linked code distribution. |
| `lvgl/lvgl` | 9.5.0 | MIT | `liblvgl__lvgl.a` | Include copyright/permission notice. |
| `laride/heatshrink` | lock value | ISC | map archive | Preserve ISC copyright and permission text. |
| Noto Sans JP glyph subset | `78/xiaozhi-fonts` 2.0.0; source commit `d45dbc64052d57048f20ab1770074172ce9eb53b` | SIL OFL 1.1; package manifest identifies `Noto_Sans_JP/static/NotoSansJP-ExtraLight.ttf`; copyright Adobe 2014–2021, Reserved Font Name `Source` | `font_noto_sans_basic_14_1` linked; `font_noto_sans_common_14_1.bin` generated into Japanese assets | Commercial embedding/bundling allowed subject to OFL: include copyright and complete OFL text, do not sell font alone, and avoid reserved name for modified font. This is a generated glyph subset/format conversion, not an unmodified font file. |
| Noto Emoji subset | `78/xiaozhi-fonts` 2.0.0 | OFL 1.1 per upstream Noto Emoji font | `_30_1` linked from OLED; `_30_4` not linked (address 0 in map) | Include upstream copyright/OFL for included glyph subset; exact Noto Emoji source metadata should be retained in release notice. |
| Google Material Symbols | `78/xiaozhi-fonts` 2.0.0 | Apache-2.0 upstream | 14_1 and 30_1 linked; 30_4 unlinked | Include Google copyright, Apache license and any applicable NOTICE; no endorsement implied. |
| Maison Neue Book / Puhui Basic fonts | `esp_emote_expression` 1.0.2 source package | **Unconfirmed upstream** | Not present in C6 map; emote renderer and dependency excluded for C6 | Not included in this audited C6 binary. Other-board builds require a separate assessment. |
| Japanese and common sound assets | `main/assets/locales/ja-JP/`, `main/assets/common/` | **Unconfirmed** | Selected by `CONFIG_LANGUAGE_JA_JP`; asset-generation log and `generated_assets.bin` | Rights holder, performer/recording and redistribution permissions not established; obtain proof or replace. |
| WakeNet model `wn9s_hilexin` | ESP-SR 2.4.7 model asset | Software package license does not settle model/word mark terms | build packaging log, assets partition, startup model load | ESP-SR customization docs identify “HI Leixi” among commercial-use words, but ask sales to agree terms. Obtain written confirmation for model embedding, binary redistribution, Japan sales and product/advertising phrase. |
| GCC/Picolibc runtime | toolchain paired with IDF 6.0.1 | map has `libgcc.a`, `libstdc++.a`, `libc.a`; sdkconfig selects Picolibc. Individual runtime/exception/COPYING files still need bundle-specific review. | linked archives / compiler path in map | Do not infer firmware GPL obligation from archive names alone; preserve applicable runtime license notices and verify exception coverage for the exact runtime modules. |

### Embedded sound file list

Japanese locale: `main/assets/locales/ja-JP/` provides the locale OGG files; `main/assets/common/` provides `exclamation.ogg`, `low_battery.ogg`, `popup.ogg`, `success.ogg`, and `vibration.ogg`. The `ja-JP` asset-generation log and resulting `generated_assets.bin` establish these as build inputs. The English locale OGGs are not selected in this build. Exact record-level enumeration of the assets image was not extracted.

### Fonts/visual assets

There are no board-specific photographic/bitmap user-facing images selected in the C6 build log; asset builder says `emoji_collection: None`. OLED emoji glyphs are a separate linked Noto font. The current C6 map contains no Maison Neue/Puhui assets. Embedded Japanese OGG rights remain unverified.

## 5. GPL/copy-left check

No GPL/AGPL application component was identified among the selected `dependencies.lock` records and C6 map archives reviewed. Toolchain `libgcc`/`libstdc++` are GCC runtime components traditionally distributed under GPL with GCC Runtime Library Exception; Picolibc is separately licensed. Their presence does not, by itself, establish that the Xiaozhi application must be published under GPL. The exact runtime archive notices/exceptions must accompany distribution and applicability must be checked against the installed Espressif toolchain files. LGPL/AGPL linkage was not identified in the reviewed map, but this is not a complete SBOM scanner result.

## 6. Wake Word review

`managed_components/espressif__esp-sr/Kconfig.projbuild` exposes `CONFIG_SR_WN_WN9S_HILEXIN` (“Hi,乐鑫”). Its model directory `_MODEL_INFO_` says `wakenet9s_tts2h8_嗨乐鑫_3_0.630_0.635`; C6 Kconfig build selects `wn9s_hilexin`, not the `hiesp` variant. The build log confirms only `wn9s_hilexin` was added to the generated model package. User's report indicates pronunciation caused the initial no-response; startup hint shown was `嗨乐鑫` (roughly “hai le xin”).

The model phrase associated with `wn9s_hilexin` is Espressif's `Hi,乐鑫` / `嗨乐鑫`. The device UI maps this model-provided label to the Japanese display string `ハイ・レイシン`; this is a display-only localization, not a Japanese-trained wake phrase. The installed ESP-SR 2.4.7 source contains `wn9l_ja_konnichihaesp_tts3`, but official target documentation says WakeNet9/9l targets ESP32 / ESP32-S3 / ESP32-P4, while WakeNet9s is the C6-compatible family; the Japanese `wn9l` model is therefore not a valid C6 substitution. Newer ESP-SR v2.6.x introduces WakeNet10s on C6, but its published Japanese `wn10_ja_konnichihaesp` Kconfig entry is gated to ESP32-S3/P4/S31; no public C6 Japanese `wn10s` model was confirmed. For “こんにちはESP” on C6, ask Espressif for a tested C6-compatible custom model and its version/config and commercial binary redistribution terms. Until then, do not relabel `wn9s_hilexin` as a Japanese wake word.

ESP-SR customization document says commercial-use wake words include “HI Leixi” and asks customers to contact Sales to agree terms for customization/pricing. Its README also says third-party names/logos belong to their owners and user is responsible for lawful rights/authorization. Thus (1) binary model embedding and redistribution, (2) Japanese product sale, and (3) naming in packaging/marketing remain **not approved by this audit** without written rights-holder terms. Software license alone is insufficient.

## 7. 未確認事項

1. Rights holder and commercial redistribution grant for each `.ogg` sound.
2. Verify release package contains full upstream OFL text and copyright statements for the included Noto Sans JP and Noto Emoji glyph subsets; component manifest's Apache-2.0 applies to package code, not all upstream fonts.
3. Exact source font metadata/version attribution for Material Symbols and complete Apache license/NOTICE inclusion should be checked against the pinned source bundle.
4. Written Espressif terms specifically covering `wn9s_hilexin` model embedding in distributable binary and Japanese commercial kit sale, and right to call the product/wake feature “Hi, Lexin”.
5. Bundle and include exact fixed-version LICENSE/NOTICE files for all linked components plus Espressif toolchain runtime notices. CSV lists reviewed components, not an exhaustive machine-generated legal SBOM.
6. Current service/cloud/API terms are outside this firmware-license scope and must be separately audited before promising an end-user service.

## 8. 販売前の対応

### Must do

- ESPRESSIFへ書面で `wn9s_hilexin` model embedding/binary redistribution, Japan sale and phrase/mark use permissionsを確認し、回答・契約を保管。
- For the Japanese phrase “こんにちはESP” (or final wording), ask Espressif whether it can supply a C6-targeted WakeNet9s/10s model, which ESP-SR version/config it requires, and what commercial embedding/binary redistribution rights apply. Do not use the S3/P4-gated Japanese model option on C6.
- Japanese OGGの各音声素材に権利者・入手元・ライセンス証憑を特定。許可が証明できなければ置換・除外。
- Noto Sans JP/Noto EmojiのOFL原文・著作権表示を配布物に含め、Material SymbolsのApache表示・本文を同梱。
- `THIRD_PARTY_NOTICES.md`に記した各LICENSE/COPYING/NOTICE原文をリリースイメージ/公開ソースへ同梱し、古い版/例外条項の存在するコンポーネントを配布直前に再照合。
- 提供するbinaryを今回の監査したSHA256と同一にするか、異なる場合は再buildし、SBOM・map・hashを取り直す。

### Recommended

- lockfile/manifest/map/assets manifest/firmware hashをバージョン付きリリースごとに保存し、自動SBOM生成結果と人手レビューを併用。
- 「XIAO ESP32-C6向け非公式互換キット」など事実説明に限定し、Xiaozhiロゴ・キャラクター・公式認定を示唆する表現を避ける。MIT/Apacheは商標権を付与しない。
- 音声素材とフォントはビルド用資産台帳から出所・バージョン・チェックサムを追跡する。

### 現時点では不要と判断したもの

- 現状把握したリンク依存だけから、製品のソース全体をGPL公開しなければならないとの結論は出ない。確認したOSS義務に従って当該ライセンス・ソースの提供要件を満たす。

### 権利者・専門家に要確認

- Espressif (モデル/phrase/marketing grant)、音声録音の権利者。Maison Neue/PuhuiはこのC6 binaryに含まれず、他ターゲットの販売時だけ別途確認。
- 中国語モデル名称と英語の商品記載の商標調査・日本での表示可否は商標専門家または権利者に照会。
- 商用流通前の最終ライセンス表・バイナリ配布方法はOSSライセンス専門家にレビュー依頼。

## 9. 結論

- **Open source software license**: Xiaozhi MIT自体は商用利用・改変・バイナリ再配布を許す。リンクした主要コンポーネントにも一般に商用可能なライセンスが確認できるが、Espressif restricted MIT variants, notices, font and sound exceptions remain.
- **製品全体**: 現状は**販売前に要確認**。モデル個別条件と日本語OGG音声素材の権利が未解決。Notoフォントは配布条件確認済みだが、OFL/Apache本文・著作権表示を製品配布物へ実際に同梱する必要がある。
- 日本語locale / `wn9s_hilexin`のC6ビルドは成功。OLEDの実機視認性・文字の欠落・画面遷移は未検証。
- 対応する場合は、まず音声/フォントの証憑を確定し、Espressifの明示的許諾を取得した後に、第三者通知と該当原文を含む配布パッケージを作ること。

## 10. 参照資料（一次情報優先）

- Xiaozhi LICENSE: https://github.com/78/xiaozhi-esp32/blob/main/LICENSE
- ESP-SR 2.4.7 LICENSE / README / Kconfig: https://github.com/espressif/esp-sr/blob/v2.4.7/LICENSE ; https://github.com/espressif/esp-sr/tree/v2.4.7 ; https://github.com/espressif/esp-sr/blob/v2.4.7/Kconfig.projbuild
- Espressif Wake Word customization (commercial use/terms): https://github.com/espressif/esp-sr/blob/v2.4.7/docs/en/wake_word_engine/ESP_Wake_Words_Customization.rst
- ESP-IDF v6.0.1 license and third-party copyright guide: https://github.com/espressif/esp-idf/blob/v6.0.1/LICENSE ; https://github.com/espressif/esp-idf/blob/v6.0.1/docs/en/COPYRIGHT.rst
- LVGL 9.5.0: https://github.com/lvgl/lvgl/blob/v9.5.0/LICENCE.txt
- Material Symbols: https://github.com/google/material-design-icons/blob/master/LICENSE
- Noto font upstream: https://github.com/notofonts
- 78 font package pinned source: https://github.com/78/noto-fonts/tree/d45dbc64052d57048f20ab1770074172ce9eb53b
- ESP Component Registry fixed component versions: https://components.espressif.com/
