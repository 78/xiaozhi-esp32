# Xiaozhi AIコンパニオンキット — XIAO ESP32-C6版

[English](README.md)

[78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)をベースに、**Seeed Studio XIAO ESP32-C6**向けに移植・調整した非公式DIY音声AIコンパニオンキットである。

このリポジトリは、実装・動作確認した特定のハードウェア構成を対象とする。上流プロジェクト全体の汎用READMEではない。

> 本プロジェクトは独立したコミュニティ製作物であり、Seeed StudioまたはXiaozhi公式の製品・認定品・提携品ではない。両者からの推奨・保証を受けたものでもない。

## 1. ハードウェア構成

| 部品 | 仕様 |
|---|---|
| マイコンボード | Seeed Studio XIAO ESP32-C6 |
| マイク | MS3625 I2S MEMSマイクモジュール |
| オーディオアンプ | MAX98357A I2Sアンプ |
| スピーカー | アンプ出力に接続する小型パッシブスピーカー |
| ディスプレイ | 128×64 SSD1306 I2C OLED |
| 組み立て部材 | ミニブレッドボード、ジャンパーワイヤー |
| 電源・書き込み | XIAOボードのUSB接続（USBケーブルは別途用意） |

### 配線

| XIAO端子 | ESP32-C6 GPIO | 信号・接続先 |
|---|---:|---|
| D0 | GPIO0 | I2S BCLK（マイク・アンプ共通） |
| D1 | GPIO1 | I2S WS/LRCLK（マイク・アンプ共通） |
| D2 | GPIO2 | マイク SD / データ出力 |
| D3 | GPIO21 | MAX98357A DIN |
| D4 | GPIO22 | OLED SDA |
| D5 | GPIO23 | OLED SCL |
| D7 | GPIO17 | アクションボタン入力 |

マイクとアンプはBCLKおよびWSを共有する。ファームウェアでは24 kHzのI2S全二重音声として設定している。

**スピーカーの注意：** スピーカーはMAX98357AのSPK+とSPK-の間に接続する。SPK-をGNDへ接続してはならない。

OLEDドライバはI2Cアドレス0x3Cに設定している。通電前に使用するディスプレイモジュールのアドレスを確認すること。

## 2. ファームウェア設定

- ターゲット：esp32c6
- ボード定義：seeed/xiao-esp32-c6
- ビルド名：xiao-esp32-c6
- ESP-IDF：v6.0.1以降
- ディスプレイ：SSD1306、128×64
- 言語：日本語（ja-JP）
- Flash：4 MB、パーティションテーブル：partitions/v2/4m.csv
- Wake Wordモデル：wn9s_hilexin

画面に表示するWake Word案内は、認識モデルとは独立して日本語向けに表記を変更する。表示文字列の変更によってモデルIDや音声認識動作は変更しない。

## 3. ビルド方法

ESP-IDF 6.0.1以降の開発環境を用意し、サブモジュールを含めてリポジトリを取得する。

~~~bash
git clone --recurse-submodules https://github.com/downtheline0141/xiaozhi-c6-companion.git
cd xiaozhi-c6-companion
~~~

ESP-IDF環境を有効化したターミナルで、以下を実行する。

~~~bash
python scripts/build.py seeed/xiao-esp32-c6 --name xiao-esp32-c6
~~~

ボード設定により4 MB Flash構成と日本語ロケールが選択される。ビルドスクリプトがプロジェクトのビルド処理を実行し、ファームウェアイメージを生成する。

## 4. 書き込み方法

XIAO ESP32-C6をUSBでPCに接続し、シリアルポートを確認する（Windowsの例：COM12、Linuxの例：/dev/ttyACM0）。ESP-IDF環境を有効化した状態で以下を実行する。

~~~bash
idf.py -p PORT flash monitor
~~~

PORTは実際のポート名に置き換える。esptoolで生成済みmerged imageを書き込む場合は、ビルドで生成されたflash offsetsと引数を使用すること。オフセットを推測したり、別ボード・別パーティション構成のイメージを使用したりしないこと。

4 MBのパーティション構成はfactoryアプリ領域とassets領域を持つが、OTA用の2つ目のアプリスロットはない。ファームウェア更新はUSBシリアル経由の書き込みを前提とする。

## 5. 開発状況

- ESP-IDF 6.0.1でビルド成功。
- XIAO ESP32-C6実機への書き込みと基本動作を確認済み。
- フォント変更を含む現行ファームウェアの実機テストは完了しており、ユーザー報告では問題なし。
- Wake Wordのカタカナ表示変更はPR #1で提案中であり、まだ再ビルド・実機確認を行っていない。
- 日本語ロケールとOLED表示を有効化済み。
- 日本語グリフの網羅性、長時間安定性、音響・エコー性能、電源余裕などの追加評価まで完了したとはしていない。

## 6. ライセンス・第三者素材について

上流XiaozhiリポジトリのトップレベルライセンスはMITである。ただし、このライセンスだけで、同梱されるすべてのモデル、音声素材、フォント、ロゴ、商標、クラウドサービスの権利が許諾されるわけではない。

本Forkでは、ビルド対象に基づく暫定的な調査資料を公開している。

- FIRMWARE_LICENSE_AUDIT.md：監査範囲、根拠、未解決事項
- THIRD_PARTY_NOTICES.md：第三者コンポーネント・素材の通知案
- firmware_license_inventory.csv：コンポーネント・素材の一覧と確認状況

一部のリンク済みライブラリはOSSライセンスを特定しているが、それぞれの表示義務や利用条件に従う必要がある。NotoフォントのサブセットとMaterial Symbolsにも個別のライセンス条件がある。

**再配布・商用販売について未解決の項目：** 日本語および共通OGG音声素材の権利者・再配布条件、WakeNetモデルデータの組み込み・バイナリ再配布に関する個別条件、一部の第三者コンポーネントやランタイムの正確なバージョンに対応する通知・ライセンス本文は、未確認または書面確認が必要である。詳細は監査資料に記載している。このリポジトリに含まれていることや上流のMITライセンスを、ファームウェア全体の商用配布許諾と解釈してはならない。

ソースコードの公開と、コンパイル済みファームウェアの配布・販売は別の論点である。バイナリ配布やキット販売の前に未解決項目を確認し、適用されるライセンス本文・著作権表示を配布物へ同梱すること。

## 7. 上流・関連プロジェクト

- 上流プロジェクト：[78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)
- 音声認識：[espressif/esp-sr](https://github.com/espressif/esp-sr)
- ボード固有の配線・設定：[main/boards/seeed/xiao-esp32-c6](main/boards/seeed/xiao-esp32-c6)
