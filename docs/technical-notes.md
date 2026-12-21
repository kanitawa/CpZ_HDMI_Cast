# CardputerZero LCD-to-HDMI ミラーリング技術メモ

本ドキュメントは、`CpZ_HDMI_Cast` の設計・実機検証（Debian GNU/Linux 13.7 trixie / `aarch64` / Kernel `6.18.39+rpt-rpi-v8` / RAM 352 MiB）において一次情報として確認された固有の技術知見をまとめたものである。

---

## 1. 内蔵 LCD フレームバッファの特性

- **デバイスと形式**：`/dev/fb_lcd`（`/dev/fb0` へのシンボリックリンク、ドライバ `panel-mipi-dbid`）は解像度 `320×170`、色深度 `16bpp RGB565`（`R=5/11, G=6/5, B=5/0`）、`LineLength=640`、`smem_len=110592` である。
- **アクセス権限**：所有は `root:video`（`0660`）であり、`video` グループに所属する一般ユーザー権限のまま `sudo` なしで `open(..., O_RDONLY)` および `mmap(..., PROT_READ, MAP_SHARED, ...)` により直接読み出しが可能である。
- **更新頻度と省負荷化**：APPLaunch の静止画面では 3 秒間（30 回サンプリング）でフレームバッファ変化は 0 回であった。直前フレームとのメモリ比較により変化がないフレームのテクスチャ更新・描画をスキップすることで、静止時の CPU 負荷を 1% 未満に抑えられる。
- **スリープ挙動**：内蔵 LCD のバックライト消灯時はフレームバッファが黒クリアされるため、ミラーリング側も黒画面・静止状態となる。復帰時は自動的に描画が再開される。

---

## 2. HDMI 側 Wayland（`labwc`）と SDL2 レンダラの実測知見

### 2.1 Wayland ソケットの動的検出
- 実機上では `/run/user/1000/wayland-0` と `/run/user/1000/wayland-1` の双方が存在する場合があるが、`labwc` が実際に待受（`LISTEN`）しているのは `wayland-1` であった（`wayland-0` は未待受）。
- ソケット名固定（`wayland-0` 等）では接続に失敗するため、`WAYLAND_DISPLAY` 環境変数および `systemctl --user show-environment` を優先しつつ、`ss -xlH` により実際の待受ソケットを検証・動的探索する構成とした。

### 2.2 SDL2 レンダラおよび VSync の比較実測
Wayland（`1920×1080` 全画面、RGB565 テクスチャ、上限 30 fps、静止 4 秒＋連続強制描画 3 秒）における実測結果は以下の通りである。`opengl` および `opengles2` のいずれでもハードウェア GPU（`Broadcom VC4 V3D 2.1`）が使用された。

| レンダラ設定 | 初期化実時間 | 静止時 CPU | 連続 30fps CPU | 実測 FPS | 1フレーム描画 CPU | ピーク RSS (HWM) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `opengl` (`vsync=1`) | 3,836 ms | 0.9% | 11.3% | 17.0 fps | 6.65 ms | 77.4 MiB |
| `opengl` (`vsync=0`) | 712 ms | 0.9% | 17.5% | 29.9 fps | 5.85 ms | 78.9 MiB |
| `opengles2` (`vsync=1`) | 3,471 ms | 1.1% | 7.1% | 16.7 fps | 4.25 ms | 72.6 MiB |
| **`opengles2` (`vsync=0`)** | **1,219 ms** | **0.8%** | **11.7%** | **29.9 fps** | **3.93 ms** | **74.8 MiB** |
| `software` (`vsync=0/1`) | — | — | — | — | — | 異常終了 (`SIGSEGV`) |

- Wayland コンポジタ（`labwc`）側で合成同期が行われるため、SDL2 側の `SDL_RENDERER_PRESENTVSYNC` を無効化すると初期化時間が大幅に短縮され、連続操作時の追従も 30 fps に達する。
- `opengles2` は `opengl` に比べ 1 フレーム描画の CPU 時間が約 33% 軽く、ピークメモリも小さいことから、本実装では `opengles2`（`vsync=0`）を優先採用している。

### 2.3 HDMI 抜去（ホットアンブラグ）時の EGL 破棄 `SIGSEGV` 回避
- ミラーリング稼働中に HDMI ケーブルを抜去すると、DRM 出力は `disconnected`、`wlr-randr` 上は `NOOP-1 (Enabled: no)` へ遷移し、SDL2 へ `SDL_DISPLAYEVENT_DISCONNECTED` が通知される。
- この時点で `SDL_GetNumVideoDisplays() <= 0` を検知して終了する際、通常の後片付け（`SDL_DestroyRenderer` / `SDL_DestroyWindow` / `SDL_Quit`）を実行すると、消滅済みの `wl_output` に紐づく Mesa EGL / Wayland サーフェス破棄経路で `SIGSEGV`（`status=11`）が発生することを確認した。
- 対策として、`display_disconnected` による終了経路では `free`・`munmap`・`close`・`fflush(stderr)` 後に `_exit(0)` で終了する実装とした。これにより抜去時も `Result=success`・`ExecMainStatus=0` で終了することを確認済みである。
- なお、HDMI 未接続状態で起動した場合は `SDL_Init` が `The video driver did not add any displays` で即座に失敗終了する。

### 2.4 出力解像度の動的変更とアスペクト比
- ミラーリング稼働中に `wlr-randr` 等で出力解像度を変更（`1920×1080` ⇔ `1280×720`）した場合、`SDL_WINDOWEVENT_SIZE_CHANGED` により描画先矩形（`dst`）が自動再計算され、異常終了せずに追従する。
- 本実装は正方形ピクセル基準（`320×170` → `1920×1020`、上下 30 px 黒帯）で描画する。物理アスペクト比が信号比率と一致しないモニター（例：物理 `220×150 mm` に対して `1920×1080` 出力）ではモニター側の引き伸ばしにより縦長に見えるが、プロジェクター等の EDID 物理寸法は不正確な場合があるため、アプリ側での自動比率補正は行わず正方形ピクセル基準を維持している。

---

## 3. APPLaunch 統合に関する固有知見

### 3.1 プロセスグループ終了管理からの分離と transient ユーザーサービス化
- `M5CardputerZero-APPLaunch` は外部アプリに対してプロセスグループ単位の終了管理（`killpg` / `waitpid`）を行う。
- ミラーリング本体を単純なバックグラウンド起動にするとランチャー復帰時の掃除対象となるため、`systemd` ユーザーサービス（`cpz-hdmi-cast.service`）として完全に別プロセスグループへ分離している。
- 初期版（`0.1.0`）では `/usr/lib/systemd/user/cpz-hdmi-cast.service` を `.deb` パッケージに同梱していたが、CardputerZero 公式ストアのインストールパス検証（`CardputerZero/packages` の `install_path_policy.py`）では `lib/systemd/system/` および `usr/lib/systemd/system/` のみがシステムサービス用として許可されており、`usr/lib/systemd/user/` は非許可パスとして拒否される仕様である。
- これに対応するため、`0.1.1` 以降はユニットファイルの同梱（および `postinst` / `postrm` での `daemon-reload`）を廃止し、`src/tui.c` および `scripts/cpz-hdmi-cast-toggle` から `systemd-run --user --unit=cpz-hdmi-cast --quiet --no-block --collect` により transient ユニットとして起動する方式へ移行した。また、前回異常終了時のユニット残留による衝突を防ぐため、起動直前に `systemctl --user reset-failed cpz-hdmi-cast.service` を実行している。停止・状態確認・ログ参照（`systemctl --user stop` / `is-active`、`journalctl --user -u cpz-hdmi-cast.service`）およびアンインストール時の `prerm` 停止処理は従来と同一のユニット名で継続動作する。

### 3.2 アイコンの動的書き換えに伴うカルーセル位置リセット
- APPLaunch は `/usr/share/APPLaunch/applications` ディレクトリを `inotify`（`IN_MODIFY | IN_MOVED_FROM | IN_MOVED_TO | IN_CREATE | IN_DELETE`）で監視しており、配下のファイル変更後にホーム画面へ復帰すると `rebuild()` によるアイコン再プリロードを実行する。
- 実機検証の結果、ON / OFF 状態でアイコンを動的に切り替えること自体は可能であったが、`rebuild()` 実行時にランチャー側の仕様としてカルーセルのフォーカス位置が先頭へリセットされることを確認した。操作性を優先し、アイコンは固定 1 種類として状態確認・切替は TUI 側で行う構成とした。

### 3.3 内蔵ターミナル終了待ち画面の `evdev` 直接注入によるスキップ
- APPLaunch の内蔵ターミナル（`UISTPage`）は表示領域が **45 桁 × 10 行** に固定されており、最終 10 行目の末尾に改行を出力しないことでスクロールを防止できる。
- `UISTPage` は子プロセス終了後に `-- Press any key to exit --` のキー入力待ち状態へ遷移する。
- 本実装では TUI 終了直前に `systemd-run --user --no-block --collect` で APPLaunch のプロセスグループから分離した `--dismiss` 処理を起動し、0.25 秒後・0.45 秒後に APPLaunch 対象キーボード `evdev`（環境変数 `APPLAUNCH_LINUX_KEYBOARD_DEVICE` / `LV_LINUX_KEYBOARD_DEVICE` を優先、未設定時は `/sys/class/input/event*/device/name` から内蔵キーボード `tca8418c` を自動検出）へ `input` グループ権限（`sudo` 不要）で無害な `KEY_LEFTSHIFT` タップ（`EV_KEY` + `EV_SYN`）を直接 `write()` 注入している。
- 実機検証により、`cpz-merged-kbd`（`CpZ_ExtKB` 導入環境）および `tca8418c`（素環境）のいずれでも外部パッケージ非依存・`sudo` 不要でキー待ち画面を自動通過し、カルーセル位置を維持したまま APPLaunch へ復帰できることを確認した。
