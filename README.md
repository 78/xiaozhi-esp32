# Xiaozhi AIコンパニオンキット（XIAO ESP32-C6）

Seeed Studio XIAO ESP32-C6を使った、XiaozhiベースのDIY音声AIコンパニオンキットです。マイクで音声を入力し、Wi-Fi経由で音声AIサービスと接続して、スピーカーから応答します。128×64 OLEDにはキャラクターを表示します。

本リポジトリでは、XIAO ESP32-C6向けのハードウェア構成、配線、ファームウェアのビルド・書き込み方法をまとめています。

> 本プロジェクトは非公式の個人開発プロジェクトです。XiaozhiおよびSeeed Studioの公式製品・認定品・提携品ではありません。

## 主な機能

- I2Sマイクによる音声入力とスピーカーからの音声応答
- Wi-Fi経由での音声AIサービスとの接続
- 128×64 OLEDへのキャラクター表示と目のアニメーション
- 日本語UI
- XIAO ESP32-C6向けの専用ボード設定
- Wake Wordモデル `wn9s_hilexin` を使用

Wake Wordの画面表示は「ハイ・レイシン」としています。これは表示上の日本語表記であり、認識モデル自体は変更していません。実際の呼びかけ語はモデルの仕様に従います。

## 必要な部品

- Seeed Studio XIAO ESP32-C6
- MS3625 I2S MEMSマイクモジュール
- MAX98357A I2Sアンプモジュール
- 小型パッシブスピーカー
- 128×64 SSD1306 I2C OLEDディスプレイ
- ミニブレッドボード
- ジャンパーワイヤー
- USBデータ通信対応ケーブル（書き込み・電源用）

※USBケーブル・電源は別途用意してください。モジュールの外観や端子配置は購入先・製品によって異なる場合があります。

## 配線

| XIAO端子 | ESP32-C6 GPIO | 接続先 |
| --- | ---: | --- |
| D0 | GPIO0 | MS3625 BCLK、MAX98357A BCLK |
| D1 | GPIO1 | MS3625 WS、MAX98357A LRC |
| D2 | GPIO2 | MS3625 SD |
| D3 | GPIO21 | MAX98357A DIN |
| D4 | GPIO22 | OLED SDA |
| D5 | GPIO23 | OLED SCL |
| D7 | GPIO17 | アクションボタン |

- マイクとアンプはBCLKおよびWSを共有します。
- 音声入出力はI2S、サンプリング周波数24 kHzです。
- OLEDはI2Cアドレス `0x3C` を使用します。異なるアドレスのモジュールでは設定変更が必要です。
- スピーカーはMAX98357Aの `SPK+` と `SPK-` の間に接続してください。`SPK-` をGNDに接続しないでください。
- 通電前に各モジュールの電源・GND・信号線を確認してください。

## 開発環境

- ESP-IDF v6.0.1以降
- ESP-IDFが要求するバージョンのPython
- Git
- USB接続可能なXIAO ESP32-C6

Arduino framework / PlatformIOではなくESP-IDFを使用します。依存コンポーネントはESP-IDF Component Managerで管理されます。

## ビルド

1. ESP-IDF v6.0.1以降をインストールし、ターミナルでESP-IDF環境を有効にします。
2. リポジトリを取得します。

```sh
git clone --recurse-submodules https://github.com/downtheline0141/xiaozhi-c6-companion.git
cd xiaozhi-c6-companion
```

3. リポジトリのルートでビルドします。

```sh
python scripts/build.py seeed/xiao-esp32-c6 --name xiao-esp32-c6
```

ボード設定により、ESP32-C6、4 MB Flash、日本語ロケール（ja-JP）、Wake Wordモデル `wn9s_hilexin` が選択されます。

## 書き込み

XIAO ESP32-C6をUSBでPCに接続し、シリアルポートを確認します。

```sh
idf.py -p PORT flash monitor
```

`PORT` は実際のポート名（例：Windowsでは `COM12`）に置き換えてください。別ボード・別パーティション構成向けのファームウェアを書き込まないでください。

この4 MBパーティション構成にはOTA用の2つ目のアプリ領域がありません。ファームウェアの更新はUSBシリアル経由で行います。

### ブラウザからの書き込み

購入者向けのブラウザ書き込みページを `docs/installer/` に用意しています。GitHub Pagesを `main` ブランチの `/docs` から公開すると、次のURLで利用できます。

`https://downtheline0141.github.io/xiaozhi-c6-companion/installer/`

- PC版ChromeまたはEdgeと、データ通信対応USBケーブルが必要です。
- 完成済みのmerged binaryをあらかじめ配置し、購入者はブラウザから直接書き込みます。購入者側でのダウンロードやビルドは不要です。
- 配布バイナリは `docs/installer/firmware/merged-binary.bin`、固定manifestは `docs/installer/manifest.json` に置きます。現在は正式バイナリ未配置のため、まだ書き込みには使用できません。
- 詳細は [ブラウザ書き込みページの公開・運用手順](docs/installer/README.md) と [販売前チェックリスト](docs/installer/SELLER_QA_CHECKLIST.md) を参照してください。

## トラブルシューティング

- **書き込み時にポートが見つからない：** USBケーブルがデータ通信に対応しているか、ドライバー、ポート番号、接続状態を確認してください。
- **OLEDに何も表示されない：** VCC/GND、SDA（GPIO22）、SCL（GPIO23）、I2Cアドレス `0x3C` を確認してください。
- **音声を認識しない：** MS3625のSD、BCLK、WSの配線と電源を確認してください。
- **音声が出ない：** MAX98357AのDIN、BCLK、LRC、電源、スピーカー接続を確認してください。スピーカーはSPK+/SPK-間に接続します。
- **Wi-Fiやサービスに接続できない：** 初回起動時の案内に従ってWi-Fiを設定し、ネットワークとサービス側の設定を確認してください。

## 開発状況

- ESP-IDF 6.0.1でビルド成功。
- XIAO ESP32-C6実機への書き込みと基本動作を確認済み。
- フォント変更を含む従来ファームウェアの実機テストは完了し、ユーザー報告では問題なし。
- Wake Word表示のカタカナ化はソースへ反映済み。ただし、この変更を含むファームウェアの再ビルド・実機確認は未実施。

## ライセンス・第三者素材

このForkは [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) をベースにしています。上流リポジトリのトップレベルライセンスはMITですが、ファームウェアに含まれるすべてのモデル、音声素材、フォント、ライブラリ、商標、クラウドサービスが一律に許諾されるわけではありません。

- [FIRMWARE_LICENSE_AUDIT.md](FIRMWARE_LICENSE_AUDIT.md)：調査範囲、確認根拠、未解決事項
- [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)：第三者コンポーネント・素材の通知情報
- [firmware_license_inventory.csv](firmware_license_inventory.csv)：コンポーネント・素材の一覧と確認状況

日本語OGG音声素材の権利・再配布条件、WakeNetモデルのバイナリへの組み込み・再配布条件、一部依存コンポーネントの正確なライセンス通知は未確認または追加確認が必要です。**現時点で、ファームウェア全体の商用再配布・キット販売に必要な権利確認が完了したとはしていません。** 販売・バイナリ配布前に監査資料の未解決事項を確認してください。

## 関連リンク

- 上流プロジェクト：[78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)
- ESP-SR：[espressif/esp-sr](https://github.com/espressif/esp-sr)
- ボード固有の設定：[main/boards/seeed/xiao-esp32-c6](main/boards/seeed/xiao-esp32-c6)
- English README：[README_en.md](README_en.md)
