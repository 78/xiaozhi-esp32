# XiaoZhi AI（シャオジーAI）· リアルタイム音声・マルチモーダルAI対話システム

（日本語 | [中文](README_zh.md) | [English](README.md)）

[![GitHub Stars](https://img.shields.io/github/stars/78/xiaozhi-esp32?style=social)](https://github.com/78/xiaozhi-esp32/stargazers)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

## はじめに

📖 シャオジーAIの公式ガイド：[English](https://docs.xiaozhi.me/en/) | [中文](https://docs.xiaozhi.me/zh/)

👉 [人間：AIにカメラを装着 vs AI：その場で飼い主が3日間髪を洗っていないことを発見【bilibili】](https://www.bilibili.com/video/BV1bpjgzKEhd/)

👉 [手作りでAIガールフレンドを作る、初心者入門チュートリアル【bilibili】](https://www.bilibili.com/video/BV1XnmFYLEJN/)

**XiaoZhi AI（シャオジーAI）** は、スマートハードウェア向けのリアルタイム音声・マルチモーダルAI対話システムであり、ハードウェア端末、オープンな通信プロトコル、[xiaozhi.me](https://xiaozhi.me) クラウドエージェント基盤、およびデバイス／クラウド両側のMCPエコシステムを統合しています。標準化されたオープンプロトコル（本番環境はデフォルトで [MQTT + UDP](docs/mqtt-udp.md) 暗号化音声ストリーム、開発・デバッグは [WebSocket](docs/websocket.md)）を通じて、リアルタイム音声対話、感情認識、話者認識、音声クローン、長期記憶、ナレッジベース、視覚理解を端末へ提供し、スマートトイ、卓上コンパニオンロボット、スマートホーム、ウェアラブル端末など多様なハードウェアおよび SiFli・Quectel・Linux・Android 等のマルチプラットフォームクライアントに広がっています。

本リポジトリ（[78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)）は、本システムの**公式オープンソースESP32シリーズ端末リファレンス実装および通信プロトコル仕様リポジトリ**です。端末側がオフラインウェイクワード検出、集音・端末側AEC、Opusコーデック、画面表情表示、オンデマンド撮影アップロード、ローカル周辺機器のMCP制御を担当し、クラウド側が音声・視覚理解、LLM応答生成、外部ツール連携を担当します。デフォルトではインターネット経由で公式 [xiaozhi.me](https://xiaozhi.me) に接続しますが、公開プロトコルに従って独自サーバーへ接続することも可能です。

**作れるもの：**

- デスクトップ音声アシスタント、画面で表情を表示するコンパニオンロボット
- ぬいぐるみやストーリーテラーなどのおしゃべりおもちゃ（ホットスポットと [BluFi](docs/blufi.md) の2種類のWi-Fi設定方式に対応）
- AEC対応ハードウェアではリアルタイム全二重対話が可能（詳細は [音声サービスアーキテクチャ](main/audio/README.md) および [音声処理とエコーキャンセレーション AEC（英語）](https://docs.xiaozhi.me/en/development/audio-and-aec.html) を参照）
- デバイス側MCPによるローカル制御（音量、LED、モーター/サーボ、GPIOなど）と、クラウド側MCPによるスマートホーム制御などの機能拡張

**クイックスタート：**

- **まだボードを選んでいない** → [ハードウェアの選び方（英語）](https://docs.xiaozhi.me/en/hardware/choosing-hardware.html)
- **すでに開発ボードを持っている** → [ボード型番と画面仕様からファームウェアを探す（英語）](https://docs.xiaozhi.me/en/firmware/downloads.html)
- **独自のサーバーに接続したい** → 通信プロトコルを確認する（[MQTT + UDP](docs/mqtt-udp.md) 本番環境デフォルト · [WebSocket](docs/websocket.md) 開発・デバッグ用 · [OTA](docs/ota.md)）

## 最近の更新

- 本プロジェクトはESP-IDF v6.0.1以降を必須とし、推奨SDKは[ESP-IDF `release/v6.1`](https://github.com/espressif/esp-idf/tree/release/v6.1)ブランチです。ESP-IDF 5.xはサポートしません。現在のビルド済みファームウェアのダウンロード一覧は[最新リリースページ](https://github.com/78/xiaozhi-esp32/releases/latest)を参照してください。なお、ESP32-S31バリアントにはIDF 6.1以降が必要です。
- MQTTとBluFiの暗号処理をPSA Cryptoへ移行し、IDF 6のコンポーネント分割およびサードパーティ依存関係にも対応しました。
- オーディオパイプラインの並行処理、MQTT/UDPパケット検証、リリースマトリクス選択処理を強化しました。
- ESP-SR 2.4.7を使用すると、ESP32-P4 Rev1とRev3の両方がIDF 6に対応します。

### 実装済み機能

- Wi-Fi、有線Ethernet、USB RNDIS、およびML307/EC801EまたはNT26 Cat.1 4Gに対応し、一部のボードではWi-Fiと4Gを切り替え可能
- [ESP-SR](https://github.com/espressif/esp-sr)によるオフライン音声ウェイクアップとカスタムウェイクワード
- 2種類の通信方式：[MQTT + UDP](docs/mqtt-udp.md)（本番環境デフォルト）と[WebSocket](docs/websocket.md)（主に開発・デバッグ用）
- Opusオーディオストリーミングにより、従来のストリーミングASR + LLM + TTS構成とRealtimeエンドツーエンド音声モデルの両方に対応。AEC対応ハードウェアではリアルタイム全二重対話が可能
- 話者認識、現在話している人を識別 [3D Speaker](https://github.com/modelscope/3D-Speaker)
- OLED / LCDディスプレイで絵文字や豊かな感情表現を表示し、一部のボードではカメラによる視覚入力にも対応
- バッテリー表示と電源管理
- 41言語の画面表示に対応し、音声プロンプトはローカライズ済みリソースを優先して、未収録時は英語へフォールバック
- ESP32、ESP32-C3、ESP32-C5、ESP32-C6、ESP32-S3、ESP32-S31、ESP32-P4チッププラットフォーム
- ホットスポットまたはBluFiによるWi-Fiプロビジョニング
- デバイス側MCPによるデバイス制御（音量・明るさ調整、アクション制御など）
- クラウド側MCPで大規模モデル能力を拡張（スマートホーム制御、PCデスクトップ操作、知識検索、メール送受信など）
- カスタマイズ可能なウェイクワード、フォント、絵文字、チャット背景、オンラインWeb編集に対応 ([カスタムアセットジェネレーター](https://github.com/78/xiaozhi-assets-generator))

<img src="docs/mcp-based-graph.jpg" alt="MCPであらゆるものを制御" width="320">

## ハードウェア

### 対応開発ボード（一部のみ表示）

ビルド済みファームウェアのダウンロード一覧は[最新リリースページ](https://github.com/78/xiaozhi-esp32/releases/latest)を、対応ボードの確認方法は[対応ボードとバリアント（英語）](https://docs.xiaozhi.me/en/hardware/supported-boards.html)を参照してください。各開発ボードの音声入力フォーマットを確認したい場合は、[docs/audio-codec-input-audit.md](docs/audio-codec-input-audit.md) を参照してください。

- <a href="https://oshwhub.com/li-chuang-kai-fa-ban/li-chuang-shi-zhan-pai-esp32-s3-kai-fa-ban" target="_blank" title="立創・実戦派 ESP32-S3 開発ボード">立創・実戦派 ESP32-S3 開発ボード</a>
- <a href="https://github.com/espressif/esp-box" target="_blank" title="楽鑫 ESP32-S3-BOX-3">楽鑫 ESP32-S3-BOX-3</a>
- <a href="https://docs.m5stack.com/zh_CN/core/CoreS3" target="_blank" title="M5Stack CoreS3">M5Stack CoreS3</a>
- <a href="https://docs.m5stack.com/en/atom/Atomic%20Echo%20Base" target="_blank" title="AtomS3R + Echo Base">M5Stack AtomS3R + Echo Base</a>
- <a href="https://gf.bilibili.com/item/detail/1108782064" target="_blank" title="マジックボタン2.4">マジックボタン2.4</a>
- <a href="https://www.waveshare.net/shop/ESP32-S3-Touch-AMOLED-1.8.htm" target="_blank" title="微雪電子 ESP32-S3-Touch-AMOLED-1.8">微雪電子 ESP32-S3-Touch-AMOLED-1.8</a>
- <a href="https://github.com/Xinyuan-LilyGO/T-Circle-S3" target="_blank" title="LILYGO T-Circle-S3">LILYGO T-Circle-S3</a>
- <a href="https://oshwhub.com/tenclass01/xmini_c3" target="_blank" title="エビ兄さん Mini C3">エビ兄さん Mini C3</a>
- <a href="https://oshwhub.com/movecall/cuican-ai-pendant-lights-up-y" target="_blank" title="Movecall CuiCan ESP32S3">CuiCan AIペンダント</a>
- <a href="https://github.com/WMnologo/xingzhi-ai" target="_blank" title="無名科技Nologo-星智-1.54">無名科技Nologo-星智-1.54TFT</a>
- <a href="https://www.seeedstudio.com/SenseCAP-Watcher-W1-A-p-5979.html" target="_blank" title="SenseCAP Watcher">SenseCAP Watcher</a>
- <a href="https://www.bilibili.com/video/BV1BHJtz6E2S/" target="_blank" title="ESP-HI 超低コストロボット犬">ESP-HI 超低コストロボット犬</a>

<div style="display: flex; justify-content: space-between;">
  <a href="docs/v1/lichuang-s3.jpg" target="_blank" title="立創・実戦派 ESP32-S3 開発ボード">
    <img src="docs/v1/lichuang-s3.jpg" width="240" />
  </a>
  <a href="docs/v1/espbox3.jpg" target="_blank" title="楽鑫 ESP32-S3-BOX3">
    <img src="docs/v1/espbox3.jpg" width="240" />
  </a>
  <a href="docs/v1/m5cores3.jpg" target="_blank" title="M5Stack CoreS3">
    <img src="docs/v1/m5cores3.jpg" width="240" />
  </a>
  <a href="docs/v1/atoms3r.jpg" target="_blank" title="AtomS3R + Echo Base">
    <img src="docs/v1/atoms3r.jpg" width="240" />
  </a>
  <a href="docs/v1/magiclick.jpg" target="_blank" title="マジックボタン2.4">
    <img src="docs/v1/magiclick.jpg" width="240" />
  </a>
  <a href="docs/v1/waveshare.jpg" target="_blank" title="微雪電子 ESP32-S3-Touch-AMOLED-1.8">
    <img src="docs/v1/waveshare.jpg" width="240" />
  </a>
  <a href="docs/v1/lilygo-t-circle-s3.jpg" target="_blank" title="LILYGO T-Circle-S3">
    <img src="docs/v1/lilygo-t-circle-s3.jpg" width="240" />
  </a>
  <a href="docs/v1/xmini-c3.jpg" target="_blank" title="エビ兄さん Mini C3">
    <img src="docs/v1/xmini-c3.jpg" width="240" />
  </a>
  <a href="docs/v1/movecall-cuican-esp32s3.jpg" target="_blank" title="CuiCan">
    <img src="docs/v1/movecall-cuican-esp32s3.jpg" width="240" />
  </a>
  <a href="docs/v1/wmnologo_xingzhi_1.54.jpg" target="_blank" title="無名科技Nologo-星智-1.54">
    <img src="docs/v1/wmnologo_xingzhi_1.54.jpg" width="240" />
  </a>
  <a href="docs/v1/sensecap_watcher.jpg" target="_blank" title="SenseCAP Watcher">
    <img src="docs/v1/sensecap_watcher.jpg" width="240" />
  </a>
  <a href="docs/v1/esp-hi.jpg" target="_blank" title="ESP-HI 超低コストロボット犬">
    <img src="docs/v1/esp-hi.jpg" width="240" />
  </a>
</div>

### ブレッドボード手作り実践

詳しい組み立て手順は、以下のガイドをご覧ください：

👉 [ESP32-S3 ブレッドボードガイド（英語）](https://docs.xiaozhi.me/en/hardware/breadboard-esp32-s3.html)

ブレッドボードのデモ：

![ブレッドボードデモ](docs/v1/wiring2.jpg)

## ソフトウェア

### ファームウェア書き込み

初心者の方は、まず開発環境を構築せずに書き込み可能なファームウェアを使用することをおすすめします。

ファームウェアはデフォルトで公式 [xiaozhi.me](https://xiaozhi.me) サーバーに接続します。個人ユーザーはアカウント登録でQwenリアルタイムモデルを無料で利用できます。

👉 [初心者向けファームウェア書き込みガイド（英語）](https://docs.xiaozhi.me/en/firmware/flashing.html)

### 開発環境

- Cursor または VSCode
- ESP-IDFプラグインをインストールしてください。最低要件は[ESP-IDF v6.0.1](https://github.com/espressif/esp-idf/releases/tag/v6.0.1)、推奨は[ESP-IDF `release/v6.1`](https://github.com/espressif/esp-idf/tree/release/v6.1)ブランチです。ESP-IDF 5.xはサポートしません
- LinuxはWindowsよりも優れており、コンパイルが速く、ドライバの問題も少ない
- 本プロジェクトはGoogle C++コードスタイルを採用、コード提出時は準拠を確認してください

`v6.1`リリースタグではなく、`release/v6.1`ブランチを使用してください。このタグではESP32-C3のWi-Fi初期化に失敗する問題が[#2344](https://github.com/78/xiaozhi-esp32/issues/2344)で報告されています。SDKのリビジョンを切り替えた後は、ESP-IDFディレクトリで`git submodule update --init --recursive`を実行し、その`export.sh`を読み込み直してから、本プロジェクトで`idf.py fullclean`を実行して再ビルドしてください。

### 開発者ドキュメント

- [カスタム開発ボードガイド](docs/custom-board.md) - シャオジーAI向けカスタム開発ボードの作成・追加方法
- [音声サービスアーキテクチャ](main/audio/README.md) - 端末側オーディオパイプライン、`AfeAudioEngine` / `LiteAudioEngine`、入力チャネル構成
- [開発ボード音声入力チャネル監査表](docs/audio-codec-input-audit.md) - 各ボードのマイクおよび再生リファレンス（`M` / `MR`）設定一覧
- [OTA設定、アクティベーション、ファームウェア更新](docs/ota.md) - デバイス起動時のHTTP APIおよびプロトコル機能レポート
- [MQTT + UDP ハイブリッド通信プロトコル](docs/mqtt-udp.md) - 本番環境デフォルトの制御・暗号化音声ストリーミングプロトコル
- [MQTT + UDP 疎通プローブ拡張仕様](docs/mqtt-udp-probe.md) - クライアント主導の認証付きUDP双方向疎通確認（`udp_probe`）
- [WebSocket通信プロトコル](docs/websocket.md) - 主に開発・デバッグ向けの通信プロトコル仕様
- [MCPプロトコルIoT制御使用法](docs/mcp-usage.md) - MCPプロトコルでIoTデバイスを制御する方法と例
- [MCPプロトコルインタラクションフロー](docs/mcp-protocol.md) - デバイス側MCPプロトコルのメッセージ構造と実装
- [動的グリフプッシュ拡張プロトコル](docs/glyph-push.md) - 端末フォントにないビットマップ字形をオンデマンド配信する拡張（`glyph_push`）
- [アイドル時単方向音声通知プロトコル](docs/notify.md) - 待機中の端末に対する単方向音声再生と字幕表示（`notify`）
- [BluFi Bluetooth Wi-Fi設定ガイド](docs/blufi.md) - BLEベースのWi-Fiプロビジョニング有効化と動作フロー
- [カスタムアセットパーティション仕様](docs/custom-assets.md) - `assets` パーティション構成と書き込み時の注意点

## 大規模モデル設定

すでにシャオジーAIチャットボットデバイスをお持ちで、公式サーバーに接続済みの場合は、[xiaozhi.me](https://xiaozhi.me) コンソールで設定できます。

👉 [バックエンド操作ビデオチュートリアル（旧インターフェース）](https://www.bilibili.com/video/BV1jUCUY2EKM/)

## 関連オープンソースプロジェクト

個人PCでサーバーをデプロイする場合は、以下のオープンソースプロジェクトを参照してください：

以下のプロジェクトはコミュニティ開発者によって独自にメンテナンスされており、学習および交流のみを目的としています。

- [xinnan-tech/xiaozhi-esp32-server](https://github.com/xinnan-tech/xiaozhi-esp32-server) Pythonサーバー
- [joey-zhou/xiaozhi-esp32-server-java](https://github.com/joey-zhou/xiaozhi-esp32-server-java) Javaサーバー
- [AnimeAIChat/xiaozhi-server-go](https://github.com/AnimeAIChat/xiaozhi-server-go) Golangサーバー
- [hackers365/xiaozhi-esp32-server-golang](https://github.com/hackers365/xiaozhi-esp32-server-golang) Golangサーバー

シャオジーの通信プロトコルを使用する他プラットフォームのクライアントプロジェクト：

- [huangjunsen0406/py-xiaozhi](https://github.com/huangjunsen0406/py-xiaozhi) Pythonクライアント
- [TOM88812/xiaozhi-android-client](https://github.com/TOM88812/xiaozhi-android-client) Androidクライアント
- [100askTeam/xiaozhi-linux](https://github.com/100askTeam/xiaozhi-linux) 百問科技提供のLinuxクライアント
- [78/xiaozhi-sf32](https://github.com/78/xiaozhi-sf32) 思澈科技（SiFli）のBluetoothチップファームウェア
- [QuecPython/solution-xiaozhiAI](https://github.com/QuecPython/solution-xiaozhiAI) 移遠提供のQuecPythonファームウェア
- [M5Stack ATOM Echo](https://github.com/qiaohaoforever/xiaozhi-esp32/tree/atom-echo-client) 初代 M5Stack ATOM Echo（ESP32-PICO-D4）向けの PlatformIO 音声クライアント

公式ドキュメント・カスタムアセットツール：

- [78/xiaozhi-docs](https://github.com/78/xiaozhi-docs) 公式チュートリアル・ドキュメントサイト（[docs.xiaozhi.me](https://docs.xiaozhi.me/en/)）ソースリポジトリ
- [78/xiaozhi-assets-generator](https://github.com/78/xiaozhi-assets-generator) カスタムアセットジェネレーター（ウェイクワード、フォント、絵文字、背景）

## プロジェクトについて

これはエビ兄さんがオープンソースで公開しているESP32プロジェクトで、MITライセンスのもと、誰でも無料で、商用利用も可能です。

このプロジェクトを通じて、AIハードウェア開発を理解し、急速に進化する大規模言語モデルを実際のハードウェアデバイスに応用できるようになることを目指しています。

ご意見やご提案があれば、いつでもIssueを提出するか、[Discord](https://discord.gg/C759fGMBcZ) または QQグループ：1139262059 にご参加ください。

## スター履歴

シャオジーAIがお役に立ちましたら、ぜひページ右上の Star をクリックしてください。

<a href="https://star-history.com/#78/xiaozhi-esp32&Date">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date&theme=dark" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date" />
   <img alt="Star History Chart" src="https://api.star-history.com/svg?repos=78/xiaozhi-esp32&type=Date" />
 </picture>
</a> 
