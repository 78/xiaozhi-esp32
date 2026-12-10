# Third-Party Notices — XIAO ESP32-C6 firmware

監査スナップショット：2026-12-10 / `main` / `4477b3bc53a004988f9b0deb85e317c12f8f45c4` / ESP-IDF 6.0.1 / `espressif/esp-sr` 2.4.7。

2026-12-09にESP-IDF 6.0.1で`seeed/xiao-esp32-c6 --name xiao-esp32-c6 --language ja-JP`をビルドしました。`sdkconfig`は`CONFIG_LANGUAGE_JA_JP=y`、`CONFIG_SR_WN_WN9S_HILEXIN=y`、4MB Flash設定です。`build/xiaozhi.bin`は2,210,864 bytes、`build/generated_assets.bin`は395,915 bytes、`build/merged-binary.bin`は3,541,643 bytesです（詳細は監査書）。C6のリンクマップにMaison Neue/Puhuiまたは`esp_emote_expression`はありません。

> **配布前レビューが必要です。** この一覧は確認できたC6リンク・埋め込み物の通知案です。音声OGG、`Hi, Lexin`モデル個別の配布許諾、Noto系フォントの元ライセンス本文・著作権表示の製品配布物への同梱確認が未完了です。未確認物の権利者確認と、各ライセンス本文の製品配布物への同梱が済むまで、これを完全な配布用通知とみなさないでください。

## 適用範囲

対象は `build/xiaozhi.bin` と `build/generated_assets.bin`。`build/xiaozhi.map` に現れるリンク済みアーカイブ、ビルドログに記録された生成・埋め込み資産を基準にしています。全ターゲット用依存一覧は含有一覧ではありません。

## 確認できた通知・ライセンス

### Xiaozhi ESP32 firmware

Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd.; Project Contributors. MIT License。改変・商用利用・再配布可。配布コピーまたは相当部分に著作権表示とMIT許諾表示を保持してください。商標許諾は含みません。

出典：[`LICENSE`](LICENSE) / https://github.com/78/xiaozhi-esp32/blob/main/LICENSE

### ESP-IDF 6.0.1

Espressif SystemsのESP-IDFコードはApache License 2.0。著作権表示、ライセンス本文、改変ファイル表示、該当するNOTICEの保持等が必要です。IDF内の一部コードは異なるライセンスです。実際にリンクされたIDF構成要素ごとの表示・本文を確認し、Apache-2.0だけで一括処理しないでください。

出典：ESP-IDF `LICENSE`、`docs/en/COPYRIGHT.rst`。https://github.com/espressif/esp-idf/blob/v6.0.1/LICENSE / https://github.com/espressif/esp-idf/blob/v6.0.1/docs/en/COPYRIGHT.rst

### ESP-SR 2.4.7 / WakeNet9s

Copyright (c) 2018 ESPRESSIF SYSTEMS (SHANGHAI) PTE LTD. ESPRESSIF MIT License。許諾文はEspressif Systems製品上での使用を前提とします。C6上で使用・再配布する場合も著作権表示と許諾表示を保持してください。**これはソフトウェアの表示であり、ウェイクワードモデル `wn9s_hilexin` の個別配布・商品化条件や「Hi, Lexin」名称の商標許諾を代替しません。販売条件を書面で確認してください。**

出典：`managed_components/espressif__esp-sr/LICENSE` / https://github.com/espressif/esp-sr/blob/v2.4.7/LICENSE ; Wake Word案内 https://github.com/espressif/esp-sr/blob/v2.4.7/docs/en/wake_word_engine/ESP_Wake_Words_Customization.rst

### ESP-SR依存物

- `espressif/cjson` 1.7.19~2 — MIT、Copyright (c) 2009-2017 Dave Gamble and cJSON contributors。著作権・許諾表示を保持。`managed_components/espressif__cjson/LICENSE`。
- `espressif/dl_fft` 0.8.0 — component manifest上MIT。C6 mapで利用を確認。上流のバージョン固定LICENSE本文と著作権者を販売パッケージに含めること。
- `espressif/esp-dsp` 1.8.0 — Apache-2.0。LICENSE本文・著作権表示等を保持。`managed_components/espressif__esp-dsp/LICENSE`。

出典：https://components.espressif.com/components/espressif/cjson/versions/1.7.19~2 ; https://components.espressif.com/components/espressif/dl_fft/versions/0.8.0 ; https://github.com/espressif/esp-dsp/tree/v1.8.0

### その他のリンク済みコンポーネント

下記はC6リンクマップにアーカイブメンバーが記録されています。各配布コピーに該当バージョンの原本LICENSE/NOTICEを同梱してください。

| コンポーネント | バージョン | 確認されたライセンス | 対応 |
|---|---:|---|---|
| `78/esp-wifi-connect` | 4.0.0 | MIT | `managed_components/78__esp-wifi-connect/LICENSE` を同梱 |
| `78/esp-ml307` | 3.8.3 | Apache-2.0 | C6 mapでリンク記録あり。ハードウェア未使用でもリンクされた分の本文を同梱 |
| `78/uart-eth-modem` | 0.7.1 | Apache-2.0 | 同上 |
| `78/uart-uhci` | 0.4.1 | Apache-2.0 | `LICENSE`ファイル有無を確認し、正式配布物の原本を入手・同梱 |
| `78/xiaozhi-fonts` | 2.0.0 | component manifest Apache-2.0。含むフォントには個別ライセンスあり | 下記のフォント注意を参照 |
| `espressif/esp_audio_codec` | 2.5.0 | Espressif Modified MIT | 「Espressif製品でのみ使用」の制限を保持。C6はEspressif製品 |
| `espressif/esp_audio_effects` | 1.3.0~1 | Espressif Modified MIT | 同上 |
| `espressif/esp_codec_dev` | lock解決版 | Apache-2.0 | 原本NOTICEを確認・同梱 |
| `espressif/esp_image_effects` | lock解決版 | ESPRESSIF MIT | 表示を保持。C6製品上で使用 |
| `espressif/esp_new_jpeg` | lock解決版 | ESPRESSIF MIT | 表示を保持。該当バージョン本文を同梱 |
| `espressif/esp_mmap_assets` | lock解決版 | Apache-2.0 | LICENSE本文を同梱 |
| `espressif/button` | 4.2.3 | Apache-2.0 | LICENSE本文を同梱 |
| `espressif/mqtt` | lock解決版 | Apache-2.0 | LICENSE本文を同梱 |
| `espressif2022/esp_emote_expression` | 1.0.2 | manifest上Apache-2.0 | C6では条件付き依存から除外。C6 `build/xiaozhi.map`にもリンクなし。他ターゲットへの影響は別途構成に従う |
| `espressif2022/esp_emote_gfx` | lock解決版 | Apache-2.0 | C6の依存解決・リンクから除外。別ターゲットでは該当構成に応じLICENSE本文を同梱 |
| `laride/heatshrink` | lock解決版 | ISC | 著作権・ISC本文を保持 |
| `lvgl/lvgl` | 9.5.0 | MIT | Copyright (c) 2025 LVGL Kft。著作権・許諾表示を保持 |

`lock解決版` は `dependencies.lock` の実際のバージョン値を参照してください。ファームウェア再ビルド時には更新差分を再監査してください。

### フォント・アイコン

- `font_noto_sans_basic_14_1`（アプリへリンク）および`font_noto_sans_common_14_1.bin`（日本語assetsへ生成・収録）— `78/xiaozhi-fonts` 2.0.0の固定ソースは`Noto_Sans_JP/static/NotoSansJP-ExtraLight.ttf`を含むことをmanifestで確認。サブセット化済みLVGLデータ。元フォントの表示は`Copyright 2014-2021 Adobe, with Reserved Font Name 'Source'`、SIL OFL 1.1。フォントを単体販売せず、OFL本文・著作権表示を同梱し、改変フォントの名称にReserved Font Name “Source”を使わないこと。
- `font_noto_emoji_30_1`（OLEDから参照されリンク）、`font_noto_emoji_30_4`（mapにはあるがアドレス0で未リンク）— Noto Emojiの生成サブセット。OFL 1.1。製品に実際に含む30_1の著作権・OFL表示を同梱。30_4は今回のC6バイナリへの含有とみなさない。
- `font_material_symbols_14_1`、`font_material_symbols_30_1` — mapでリンク確認。Material SymbolsはApache-2.0。Googleの著作権表示、Apacheライセンス本文、該当NOTICEを同梱。`font_material_symbols_30_4`は未リンク（map上アドレス0）。
- Maison Neue/PuhuiのフォントデータはC6のCMakeソース対象から`display/emote_display.cc`を除外し、C6では`esp_emote_expression`を依存解決対象外としたため、今回のmapに含まれません。このC6成果物の表示義務対象としては扱いません。

出典：`78/xiaozhi-fonts` manifestと生成済み`src/font_noto_sans_basic_14_1.c` / `cbin/font_noto_sans_common_14_1.bin`（固定commit `d45dbc64052d57048f20ab1770074172ce9eb53b`）；Noto Sans JP OFL https://github.com/google/fonts/blob/main/ofl/notosansjp/OFL.txt ; Material Symbols https://github.com/google/material-design-icons/blob/master/LICENSE。

### 音声素材とモデルデータ

- `main/assets/locales/en-US/`のOGGは今回の日本語ビルドでは選択されません。`main/assets/locales/ja-JP/`の`0.ogg`–`9.ogg`および通知音と、`main/assets/common/`の共通効果音はassets生成対象です。音声素材ごとの著作権者・許諾は**未確認**で、配布前に証憑が必要です。
- `wn9s_hilexin`は今回のC6ビルドログで選択・生成対象になったことを確認。モデルデータのファームウェア埋め込み・再配布・商品販売について、ESP-SRソフトウェアライセンスとは別にEspressifへ書面確認が必要です。実機テストは2026-12-10に完了し、ユーザー報告では現行ファームウェアに問題なし。ただし、この動作確認はモデルデータの再配布権・商用利用許諾を意味しません。

## GNUランタイム

リンクマップに`libgcc.a`、`libstdc++.a`、`libc.a`が存在し、sdkconfigはPicolibcを選択しています。コンパイラランタイム、Picolibc、newlib互換部分ごとに配布元のCOPYING/例外条項をビルドツールチェーン版に合わせて同梱・確認してください。ここでアプリ全体をGPL対象と判定していません。標準runtime exceptionは適用される個別モジュール・条件を確認して利用してください。

## 同梱原文

MIT/BSD/Apache-2.0/ISC/OFLの原文は、適用される各ライブラリ・素材の上記固定バージョンに添付されたLICENSE/COPYING/NOTICEを変更せず配布物にまとめてください。単なる外部URLは、バイナリ購入者へのライセンス同梱の代替にしないでください。本文の照合と未確認素材の解消後に、このファイルを最終配布用へ更新してください。
