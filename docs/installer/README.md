# ブラウザ書き込みページ

このページはESP Web Toolsを使い、XIAO ESP32-C6へUSB経由でファームウェアを書き込むための購入者向けUIである。

## 公開方法

1. GitHubリポジトリの **Settings → Pages** を開く。
2. Build and deployment の Source を **Deploy from a branch** にする。
3. Branch を `main`、フォルダを `/docs` にして保存する。
4. 公開後、次のURLでページを開く。

   `https://downtheline0141.github.io/xiaozhi-c6-companion/installer/`

## ファームウェア公開

1. 先にライセンス監査を完了し、対象バイナリの再配布可否を確認する。
2. Wake Word表示変更を含むファームウェアを実機で再ビルド・検証する。
3. Actions → **Publish kit firmware** を実行する。
4. Version にファームウェアのバージョンを入力し、配布許可が確認できた場合だけ Confirm release を `YES` にする。
5. ワークフローはファームウェアをビルドし、GitHub Releaseへ添付する。同時にブラウザ取得用の `firmware` ブランチへバイナリ、SHA-256、ESP Web Tools manifestを配置する。

ESP Web Toolsはブラウザからマニフェストとファームウェアを取得するため、GitHub Releasesの添付ファイルURLではなく、CORS対応を確認しやすい `raw.githubusercontent.com` の `firmware` ブランチを参照する構成にしている。

## 注意事項

- 本ページの公開だけでは書き込みは完了しない。最初のファームウェア公開後にmanifestとバイナリが配布されて初めて動作する。
- GitHub Pagesの初回有効化はリポジトリ設定画面で行う必要がある。
- ESP Web ToolsはWeb Serialを利用する。HTTPSと対応ブラウザが必要であり、iOSでは利用できない。
- 4 MB構成にはOTA用アプリ領域がない。更新もUSB書き込みを基本とする。
- ライセンス監査と実機検証が完了する前に、配布用ワークフローを実行して公開しない。

販売開始前の確認項目は [SELLER_QA_CHECKLIST.md](SELLER_QA_CHECKLIST.md) を参照する。
