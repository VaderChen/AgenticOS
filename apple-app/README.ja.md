# AgenticOS Apple アプリのプロトタイプ

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

macOS 版と iPadOS 版は起動メニュー、環境管理、ARM64 Linux ユーザー空間互換レイヤーを共有し、配布パッケージの ELF 実行ファイル `agenticos-desktop` を直接起動します。macOS では環境のインストール時に APK を検証して展開します。iPadOS ではビルド時に署名済み APK からデータを取り出し、環境のインストール時にデータと ELF の SHA-256 を照合します。

## 主な機能

- 「AgenticOS ARM64 をインストール」から複数の環境を作成し、個別に起動できます。各環境の `linux-root`、AgenticFS データボリューム、会話履歴は Application Support 内の `AgenticOS/Environments/<UUID>` に保存されます。「電源 → 今すぐシャットダウン」で環境選択メニューに戻ります。環境の削除時には確認ダイアログが表示されます。
- ゲストの CPU 命令は Unicorn が実行します。ELF の読み込み、Linux システムコールの変換、ファイルパスの分離、`fbdev` と `evdev` のデバイスはプロジェクト独自の実装です。macOS では AppKit が画面表示とキーボード・マウス入力を担当します。iPadOS には Python と Unicorn の TCI インタープリターを組み込み、描画ワーカーの ABI を介してデスクトップ合成、会話画面の光のリボン、三角形の描画を Metal に渡します。互換レイヤーと Metal はピクセルメモリを共有します。`fbdev` の更新を Metal が表示し、UIKit がタッチ入力を転送します。[Unicorn API](https://github.com/unicorn-engine/unicorn/blob/master/include/unicorn/unicorn.h) · [iOS への Python の組み込み](https://docs.python.org/3.14/using/ios.html)
- テスト対象にはウインドウ、会話画面のリボン、コンソールへのキー・マウス入力、データボリュームが含まれます。Linux は rtnetlink と sysfs で有線インターフェース `eth0` を列挙します。IPv4・IPv6 の TCP・UDP ソケット、DNS、取得可能な経路情報は Apple のネットワークスタックが扱います。実際の Wi-Fi や有線接続は iPadOS が管理します。
- デスクトップのマイクとツールバーの「音声会話」は端末のマイクを使用します。iPadOS 26 以降、macOS 26 以降では初回に選択した言語の音声リソースをダウンロードし、以後はオフラインで認識できます。「回答を読み上げる」はシステムの音声出力を使用します。汎用 Linux オーディオデバイス、サービス管理、子プロセス、`agenticos --linux-desktop` のサービス全体への対応は開発中です。
- 「モデル設定 → ローカル AI」では端末のメモリに収まる GGUF モデルを選べます。アプリはファイルサイズと SHA-256 を照合し、同梱の llama.cpp で推論します。Metal 対応端末では GPU を使用します。同じ端末の環境間でモデルの重みを共有し、会話履歴は環境ごとに保存します。
- モデル設定は OpenAI 互換の `/v1/responses` API に対応します。リモート接続には HTTPS を使用します。Mac 上のローカルサーバーには `http://127.0.0.1` で接続できます。API キーは実行中のプロセスメモリにのみ保持します。
- モデルが `linux_uname` を呼び出すと、Swift ランタイムがインストール済みの静的 ARM64 ELF を読み込みます。ツールに必要な A64 命令と Linux ABI の `uname`、`write`、`exit` を実行し、結果をモデルに返します。[Arm ELF ABI](https://github.com/ARM-software/abi-aa/blob/main/aaelf64/aaelf64.rst) · [Linux システムコールの規約](https://man7.org/linux/man-pages/man2/syscall.2.html)

## macOS でのビルドと起動

Xcode、Zig、ARM64 リリースの APK と署名検証用の公開鍵を用意します。初回ビルド時に Xcode が指定バージョンの llama.cpp XCFramework を取得し、ハッシュを検証します。チェックアウト後にデスクトップ用リソースが不足している場合は、リポジトリのルートで `scripts/prepare-source-assets.sh`、続いて `cargo run --locked --release --bin image-build -- --resources` を実行します。以下のコマンドは `apple-app/` で実行してください。

```sh
sh Scripts/prepare-arm64-userland.sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-arm64 \
  ARCHS=arm64 CODE_SIGN_IDENTITY=- build
open .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

準備スクリプトは `VERSION` が示す OTA ARM64 リリースディレクトリと `build/host/installer/trust/package.rsa.pub` を使用します。場所の変更には `AGENTICOS_ARM64_REPOSITORY` と `AGENTICOS_APK_TRUST` を指定します。スクリプトは Unicorn を準備し、Meson、Ninja、OpenSSL、zstd を使って `apk-tools` をビルドします。アプリは `/usr/bin/python3` から同梱のランタイムを読み込みます。Zig が独自のパスにある場合は Xcode で `AGENTICOS_ZIG` を設定してください。

環境をインストールし、一覧から「起動」を選びます。Linux デスクトップで `F9` を押すと AgenticOS コンソールが開きます。最小対応バージョンは iPadOS 17 と macOS 14 です。

## iPad 実機での起動

`apple-app/` で `sh Scripts/prepare-ipad-userland.sh` を実行します。指定バージョンの組み込み Python、AArch64 専用の Unicorn インタープリター、検証済みの ARM64 Linux データが準備されます。登録済みの iPad でデベロッパモードを有効にし、次の DEVICE_ID と TEAM_ID を実際のデバイス ID と開発チーム ID に置き換えてください。

```sh
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=iOS,id=DEVICE_ID' -derivedDataPath .build/ipad-arm64 \
  DEVELOPMENT_TEAM=TEAM_ID -allowProvisioningUpdates build
```

Xcode で iPad を選び、Run でアプリをインストールして開くこともできます。ARM64 環境をインストールして起動すると、デスクトップがフルスクリーンで開きます。5 本の指でピンチインするとツールバーが現れ、「フルスクリーン」をタップすると再び隠れます。ジェスチャーでホーム画面に戻ってしまう場合は、「設定 → マルチタスクとジェスチャ」で 4 本指と 5 本指のアプリ切り替えを無効にしてください。ウインドウサイズは iPadOS のマルチタスク設定に従います。[iPad のジェスチャ設定](https://support.apple.com/guide/ipad/change-multitasking-gestures-settings-ipad-ipad2q9j404h2/ipados)

ローカルモデルのダウンロードが完了すると、現在のデスクトップの会話で使えます。切り替えるには「モデル設定」で別のインストール済みモデルを選ぶか、Responses API の設定を保存します。モデルのインストールはアプリのツールバーから行います。ディストリビューションの Alpine 用インストーラーは APK と OpenRC に依存するため、モデルのダウンロードと推論はアプリが担当します。

初回はマイクの使用を許可し、音声リソースのダウンロードを待ちます。録音中は認識結果が随時表示されます。発話後に 3 秒間沈黙すると録音が自動で終了します。マイクをもう一度タップすればすぐに終了できます。「音声会話」は認識したテキストを選択中のモデルに送信します。フルスクリーンの会話画面には質問に続いて回答が表示され、読み上げられます。テキスト欄で音声入力を使った場合は、認識結果が編集可能な状態で入力されます。[Apple のオンデバイス音声リソース](https://developer.apple.com/documentation/speech/assetinventory)

「コンソール」は Linux に `F9` を送り、「キーボード」は iPad のキーボードでデスクトップへの入力を可能にします。Xcode 実機テスト `AgenticOSUITests/iPadDesktopUITests/testInstallTouchAndRestoreDesktop` では `/ipad-resume.txt` を作成し、ゲストの電源メニューからシャットダウンします。OS 選択メニューへの復帰を確認し、アプリを起動し直してファイルを読み戻します。

## 画面表示とパフォーマンスの診断

macOS と iPadOS は起動時の表示領域を物理ピクセルに換算し、同じ寸法をフレームバッファと入力座標の変換に使います。ARM64・x64 PC は Linux フレームバッファが報告する表示モードを使用します。いずれも共通の論理スケールで操作部の大きさを保ちます。起動中にウインドウサイズを変えると現在の画面が拡縮され、次回起動時に Linux が新しいフレームバッファモードを読み込みます。

iPad アプリは `CADisplayLink` が報告する画面のリフレッシュレートを `fbdev` に渡します。会話リボンの更新が 30 Hz 固定のリリースでは、互換レイヤーが ELF とスケジューリング命令を照合し、次のフレームを画面の更新周期に合わせます。ピクセル書き込み関数も一致すれば Apple CPU が直接描画します。両方の最適化は署名済みアプリに含まれ、インストール済み ELF は元の内容を保ちます。

iPad の Metal と PC の Vulkan はパネルのピクセル単位でリボンの輝線をサンプリングし、サブピクセル合成で斜線や曲線を滑らかにします。Linux 側のバッファ容量が十分なら Apple CPU がマスクを再構築し、ウインドウに隠れた部分を維持します。`native_orb_mask` は再構築時間を、`ipad_native_orb_blit` の `ribbon_frames` はピクセル描画したフレーム数を記録します。

デスクトップ全体の再描画では、命令とメモリ範囲が検査を通ったリボンマスクを Apple CPU が行単位で塗りつぶします。`native_bulk_memory operation=glow_fill` に処理回数とバイト数が記録されます。`TEST_RUNNER_AGENTICOS_INTERPRETED_GLOW_FILL=1` を設定すると、この最適化を無効にして同じ解像度・再生時間でフレーム間隔を比較できます。

配布版の `memcpy` と `memset` の命令列が一致し、メモリの権限と範囲が適合すると、Apple CPU が一括処理します。`desktop.log` の `native_bulk_memory` に呼び出し回数とバイト数が記録されます。入力待機中のデスクトップはタッチやキー入力で復帰し、Linux の待機期限に従います。Metal が最新のフレームバッファを読み終えると、互換レイヤーは内容が変わった 512 バイトのブロックだけをその場で更新します。GPU が読み取り中の場合は空きバッファを使用します。`ipad_frame_transfer` で実際の転送量と全画面転送時の基準値を確認できます。

Linux がクリッピングとアンチエイリアス用データの更新を済ませ、命令とメモリ範囲が適合すると、Apple CPU が矩形を行単位で一括塗りつぶしします。`native_bulk_memory operation=rectangle_fill` に処理範囲が記録されます。`TEST_RUNNER_AGENTICOS_INTERPRETED_RECTANGLE=1` を設定して同じドラッグテストを再実行すれば、この処理の効果を比較できます。

命令の照合後、単一ピクセルと 4 象限のアンチエイリアス合成、およびステータスバーの塗りつぶしを Apple CPU が処理します。クリッピング、レイヤーの色の取得、エッジ索引の割り当ては Linux が担当します。`native_bulk_memory` は `coverage_pixel`、`coverage_quadrants`、`status_fill` の回数を記録します。`TEST_RUNNER_AGENTICOS_INTERPRETED_DESKTOP_BLEND=1` を設定すると、この 3 つの経路を無効にしてドラッグテストを実行できます。

文字描画は Linux のクリッピングと色順を保ちます。命令とメモリの検査を通った行は NEON で 8 ピクセルずつ合成します。下層レイヤーの色が必要な行はデスクトップ本来の経路で処理します。`TEST_RUNNER_AGENTICOS_INTERPRETED_GLYPH_ROW=1` でドラッグテストを再実行して比較できます。`desktop.log` の `operation=glyph_row` に処理した行数とバイト数が記録されます。

確保済みのアンチエイリアス用エッジデータを消去するとき、Apple CPU は権限と範囲の検査を通ったブロックを一括処理できます。`desktop.log` の `operation=edge_clear` を確認し、`TEST_RUNNER_AGENTICOS_INTERPRETED_EDGE_CLEAR=1` でインタープリター経由の動作と比較できます。

命令とメモリ配置が一致し、外部レイヤーが使われていなければ、Apple CPU が画面の差分を検出できます。寸法、形式、レイヤーが変わる場合は Linux がフレームメモリを管理します。`native_damage` は比較回数と処理時間を記録します。`testDesktopWindowDragging` は実機でウインドウをドラッグして画面を保存します。`TEST_RUNNER_AGENTICOS_INTERPRETED_DAMAGE=1` でインタープリター経由に切り替えられます。ドラッグ時の間隔には Linux の再描画、差分検出、タッチ処理が含まれます。`present_ms` と `ipad_drawable_presented` で処理時間と実際の表示時刻を区別できます。 `TEST_RUNNER_AGENTICOS_DRAG_REPETITIONS=10` を設定すると、1 回の実機テストでウインドウを 10 往復ドラッグします。

`testConversationFramePacing` は会話モードに切り替えてリボンを撮影します。シャットダウン後、環境の `desktop.log` で `ipad_drawable_presented` の実際の表示時刻と Metal の合成統計を確認できます。`TEST_RUNNER_AGENTICOS_PACING_SECONDS=65` は計測を 65 秒に延長し、`TEST_RUNNER_AGENTICOS_SOFTWARE_GRAPHICS=1` は比較用にソフトウェア合成を使用します。Linux 診断ではワーカー名に `renderer=vulkan` を使用します。実際のバックエンドはデバイス名 `Apple Metal` と `ipad_metal_composition` で確認できます。

iPad の 64 ビット TCI インタープリターは、連続したレジスターでネイティブ関数に引数を渡し、呼び出し後も必要な値を保持します。定数の連続読み込みの直後にヘルパー呼び出しやメモリ書き込みがある場合は、これらをまとめて処理します。Linux のシステムコール番号と 6 個の引数は一括で読み取ります。描画コールバックもそれぞれのレジスターバッファを再利用します。macOS での検証には Unicorn バインディングを導入した Python を使い、同じソースからビルドした macOS ARM64 TCI ライブラリのディレクトリを `LIBUNICORN_PATH` に指定します。テストでは SIMD のテーブル参照、減算コールバック、タイムスライスをまたぐ演算結果、メモリ例外後の再開位置を確認します。[ネイティブ関数呼び出しテスト](Scripts/tci-call-smoke.py)

## Linux のグラフィックス API と Metal

ARM64 glibc ゲストは Linux Vulkan ローダーから Mesa Venus を読み込みます。アプリは同じプロセス内で命令を復号し、MoltenVK 経由で Metal に送ります。EGL はオフスクリーンの pbuffer を作成し、Mesa Zink はデスクトップ OpenGL を Vulkan に変換します。ゲストから読み書きできるバッファには共有メモリを使用します。デスクトップの合成には従来の Metal パイプラインを使用します。

準備には CMake、Ninja、Zig、`pkg-config`、および `venv` が使える Python 3 が必要です。既存の環境では `apple-app` で `sh Scripts/prepare-mesa-metal.sh macosx` または `sh Scripts/prepare-mesa-metal.sh iphoneos` を実行します。各 Linux 環境では初回使用時に検証済みライブラリを展開します。

ARM64 Linux glibc 用の開発環境で `Guest/mesa-smoke.c` を `-lEGL -lGL -lvulkan` とリンクします。Mac では `python3 Scripts/mesa-smoke.py /path/to/AgenticOS.app /path/to/mesa-smoke` を実行します。iPad では ELF をアプリコンテナの `tmp/agenticos-mesa-smoke.elf` にコピーし、`TEST_RUNNER_AGENTICOS_MESA_SMOKE=1` で `testDesktopWindowDragging` を実行します。`desktop.log` で GPU 名、読み戻し結果、`mesa_smoke status=0` を確認できます。

EGL pbuffer、デスクトップ OpenGL と Vulkan のオフスクリーン描画、および `VK_KHR_display` と `VK_KHR_swapchain` による全画面表示を検証しました。ARM64 Linux glibc ツールチェーンと `-lvulkan` を使って [表示テスト](Guest/vulkan-display-smoke.c) をビルドできます。iPad の FIFO は画面のリフレッシュ周期で動作し、Metal が表示を確認してから各フレームを解放します。`--burst` は同じ内容が連続するフレームを含む 120 フレームを送ります。`AGENTICOS_PROFILE_DESKTOP=1` にすると、実表示時刻が `desktop.log` の `ipad_drawable_presented` に記録されます。X11、Wayland、musl 版 Mesa の画面表示は未検証です。Zink はこの構成で論理演算、カスタム境界色、深度クリップ制御の不足を報告します。

## macOS のスモークテスト

隔離したテストディレクトリで 2 つの ARM64 AgenticOS 環境の APK を検証してインストールし、元のデスクトップ ELF の SHA-256 を照合します。AppKit でキー入力と Linux コンソールの実行ボタンのクリックを行い、両環境の同一パスに異なる内容を書き込みます。アプリを閉じて各環境を再起動し、保存内容と起動メニューへの復帰を確認します。結果の JSON と画面は `.build/native-smoke/` に保存されます。

```sh
python3 Scripts/native-desktop-smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app
```

会話のスモークテストでは、モデルが Linux ツールを呼び出し、その出力を使って回答します。アプリを再起動してメッセージの内容、順序、ID を照合します。

```sh
python3 Scripts/smoke.py \
  --app .build/mac-arm64/Build/Products/Debug/AgenticOS.app \
  --base-url http://127.0.0.1:8080/v1 --model qwen3-local
```

Responses API とツール呼び出しに対応したサービスを使用してください。認証が必要な場合は環境変数 `AGENTICOS_SMOKE_KEY` にキーを設定します。ローカル検証では、アプリとは別に起動した llama.cpp で Qwen3 0.6B を提供しました。[llama.cpp サーバーのドキュメント](https://github.com/ggml-org/llama.cpp/tree/master/tools/server) · [Qwen3 0.6B](https://huggingface.co/Qwen/Qwen3-0.6B-GGUF)

## macOS の UI テスト

ウインドウからモデル設定を入力してメッセージを送信し、開き直した後のツール出力と回答を確認します。テスト専用のバンドル ID とデータディレクトリを使用します。API キーなしで接続できるローカルの Responses API サービスを用意してください。

```sh
TEST_RUNNER_AGENTICOS_UI_TEST_BASE_URL=http://127.0.0.1:8080/v1 \
TEST_RUNNER_AGENTICOS_UI_TEST_MODEL=qwen3-local \
xcodebuild -project AgenticOS.xcodeproj -scheme AgenticOS -configuration Debug \
  -destination 'platform=macOS,arch=arm64' -derivedDataPath .build/mac-ui \
  -parallel-testing-enabled NO ARCHS=arm64 CODE_SIGN_IDENTITY=- \
  AGENTICOS_APP_BUNDLE_IDENTIFIER=dev.agenticos.apple.uitesthost test
```
