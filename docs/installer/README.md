# 固定バイナリ方式のブラウザ書き込み

## 購入者側の動作

1. 購入者はGitHub Pagesのインストールページを開く。
2. XIAO ESP32-C6をUSB接続し、Installボタンを押す。
3. シリアルポートを選択する。
4. ページに紐づいた固定manifestが指定する完成済みmerged binaryを、そのまま書き込む。

購入者によるファームウェアのダウンロード、ビルド、バージョン選択は不要。

## 配布ファイルの配置

- `docs/installer/manifest.json`：書き込み対象とバージョンを定義する固定manifest
- `docs/installer/firmware/merged-binary.bin`：完成済みファームウェア（merged binary）

manifest内のバイナリパスは相対パスである。GitHub Pages上ではmanifestと同じディレクトリ配下から取得される。

## ファームウェア更新時

1. 開発者が最終版をビルドし、実機検証とライセンス確認を完了する。
2. `build/merged-binary.bin` を `docs/installer/firmware/merged-binary.bin` にコピーしてForkへcommit/pushする。
3. `manifest.json` の `version` を更新する。
4. GitHub Pagesの反映後、公開URLからインストールできることを確認する。

購入者向けURLは固定のままでよい。ファームウェア更新時は配布バイナリとmanifestだけを更新する。

## GitHub Pages設定

1. GitHubリポジトリの **Settings → Pages** を開く。
2. Sourceを **Deploy from a branch** にする。
3. Branchを `main)、フォルダを `/docs` に設定する。
4. 公開URL：`https://downtheline0141.github.io/xiaozhi-c6-companion/installer/`

## 現在の未完了事項

- [ ] 最終版merged binaryを `firmware/merged-binary.bin` に配置する。
- [ ] manifestの仮バージョン `0.0.0-unreleased` を正式なバージョンに変更する。
- [ ] GitHub Pagesを有効化する。
- [ ] Windows + Chrome / EdgeとXIAO ESP32-C6実機で、ポート選択から書き込み・再起動まで試験する。
- [ ] 配布バイナリのSHA-256を算出し、配布記録へ残す。

## 注意

- ESP Web ToolsはHTTPSとWeb Serial対応ブラウザを必要とする。スマートフォンやiOSのブラウザではなく、PC版Chrome/Edgeを案内する。
- ESP-IDF v4以降のESP32ファームウェアはmerged binaryを使用する。manifestのoffsetは0。
- 4 MB Flash構成はOTA用アプリスロットを持たないため、更新は引き続きUSB書き込みで行う。
- 権利・再配布条件が未確認のモデルや音声素材が含まれる間は、公開配布しない。
- ESP Web Toolsの公式説明：https://esphome.github.io/esp-web-tools/
