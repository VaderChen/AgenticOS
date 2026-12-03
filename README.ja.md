![AgenticOS のロゴ](assets/agenticos-mark.svg)

# AgenticOS &nbsp; [![Open Web Version](assets/open-web-version.svg)](https://vaderchen.github.io/AgenticOS/ja/)

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

AgenticOS は、ホーム画面から AI アシスタントに話しかけられる Linux OS です。マイクをタップして質問したり、デスクトップに切り替えてキーボードとマウスで会話を続けたり、システムの状態確認やアプリ開発ができます。x64 版と ARM64 版は共通のネイティブデスクトップと Rust サービスを使用します。

**[インストール ISO をダウンロード](https://github.com/VaderChen/AgenticOS/releases/latest)** · [インストール手順](#インストール手順) · [オンライン更新](#オンライン更新) · [デスクトップとアプリ](#デスクトップとアプリ) · [技術マニュアル（繁体字中国語）](TECHNICAL.md)

## インストールメディアを選ぶ

| デバイス | インストールメディア | サイズ |
| --- | --- | ---: |
| Intel または AMD の x64 UEFI 搭載 PC、x64 仮想マシン | [x64 標準 ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/X64/standard/AgenticOS-X64-standard.iso) | 358.3 MiB |
| ARM64 UEFI 仮想マシン | [ARM64 標準 ISO](https://backup.mars-cloud.com/apps/agenticos/releases/0.26.1203-build.1507/installer/ARM64/standard/AgenticOS-ARM64-standard.iso) | 381.4 MiB |
| Lenovo Tab P10（root 権限が必要、参考用） | [タブレットへのインストール、USB 復旧、OTA 更新](ota/README.md) | ボード用パッケージによる |

標準 ISO のバージョンは **0.26.1203 build 1507** です。両 ISO とも対応するアーキテクチャの UEFI 仮想マシンで起動し、開発ツールの選択画面まで確認しています。P10 は専用カーネルと起動イメージを使い、内蔵 eMMC から起動します。[インストールメディアのリリース情報](https://github.com/VaderChen/AgenticOS/releases/tag/v0.26.1203-build.1507)

## オンライン更新

左上のシステムメニューから「ソフトウェア更新」を開くと、**0.26.1204 build 0444** を確認できます。Vulkan コンポジターは複数の小さな領域をまとめて送信でき、Chrome とネイティブアプリのウィンドウはコンテンツで覆われる部分の背景描画を省略します。Chrome のスクロール時のフレーム復号を高速化し、Chrome と WebView はアイドル時に復号用バッファーを解放します。バックグラウンド計画は途中結果を保存し、実行中のモデルリクエストやホストへの照会を中止できます。`agenticos-monitor cpu-cgroup --json` で CPU 割り当てとスロットリングを確認できます。`taskset`、`chrt`、`ionice`、`renice` も利用できます。 [署名付きバージョン一覧](https://backup.mars-cloud.com/apps/agenticos/versions.json)

デスクトップと Rust サービスでは、エージェントのツール実行状況の表示、長い会話の再開、初回起動時のローカル AI の設定ができます。シャットダウンや再起動時には待機画面が表示されます。

x64 と ARM64 の OTA カーネルは Linux **6.18.66 LTS** です。Chrome と WebView は、サンドボックスの要件を満たすシステムでネイティブ実行できます。P10 は現在、ボード専用カーネルと互換モードを使用します。[3 つの環境でのブラウザー検証と性能](TECHNICAL.md#webview-與-chrome-三平台實測)

## インストール手順

ネットワーク接続と **12 GiB 以上の空のディスク**を用意します。仮想マシンでは対応する ISO を光学ドライブに接続し、別途空の仮想ディスクを作成します。

1. UEFI モードで起動し、ローカル管理者のユーザー名とパスワードを設定します。デスクトップのロック解除と SSH ログインに使います。
2. アカウントの保存後、OpenAI、Claude、カスタム Responses API から選び、API キーを入力して既定のモデルを選択します。「後で設定」を選んだ場合は、インストール後に「システム設定 → 接続 → AI プロバイダー」から設定できます。
3. GCC、G++、Rust、Cargo をインストールするか選択します。対象ディスクを確認してから書き込みを開始します。開発ツールは後から「システム設定 → システム → 開発ツール」でも追加できます。
4. メディアを取り外し、システムディスクから再起動します。更新時は左上のシステムメニューからソフトウェア更新を開きます。内容を確認して承認すると、ダウンロードとインストールの進捗が表示されます。

## デスクトップとアプリ

| 操作 | 手順 |
| --- | --- |
| 音声で質問する | 会話モードで右下のマイクをタップします。起動時はマイクがオフです。一時的な会話の保持時間は 30 分で、デスクトップの会話履歴には表示されません。 |
| 作業を再開する | 左上のシステムメニューでデスクトップモードを選びます。会話履歴を開いたり、Markdown や数式を読んだり、別のウィンドウを開いたりできます。 |
| デバイスの状態を調べる | ネットワークアイコンから Wi-Fi や有線接続の詳細を確認できます。システムメニューのアクティビティモニターでは PID ごとの CPU、メモリ、I/O を確認できます。 |
| アプリを作る | デスクトップで「ToDo リストのアプリを作って」と依頼します。「アプリ」から起動やアンインストールができ、既存の `.aosapp` も読み込めます。[電卓](apps/calculator.aosapp) · [3D ビューアー](apps/solid.aosapp) |

## システム構成

Linux がハードウェアとプロセスを管理します。C 製のネイティブデスクトップがウィンドウ、タッチ入力、描画を担当し、Rust サービスが会話、AI プロバイダー、アプリ、システムツールを管理します。アプリはネイティブコントロール、WebView、Vulkan ビューを利用できます。デスクトップとツールの更新には、アーキテクチャとボードに適した署名付き APK を使います。[構成・ビルド・検証](TECHNICAL.md) · [署名付きバージョン一覧](https://backup.mars-cloud.com/apps/agenticos/versions.json) · [サードパーティーライセンス](assets/NOTICE.txt)
