<table>
  <tr>
    <td width="128" align="center" valign="middle">
      <a href="https://cardputer.cc/#/apps/HDMC">
        <img src="assets/cpz_hdmi_cast_256.png" alt="HDMI Cast icon" width="108" height="108">
      </a>
    </td>
    <td valign="middle">
      <sub>システム / メディア（System Tools / Media）</sub><br>
      <a href="https://cardputer.cc/#/apps/HDMC"><strong>HDMI Cast</strong></a>（<code>cpz-hdmi-cast</code>）<br>
      内蔵 320×170 LCD を外部 HDMI ディスプレイへ全画面ミラーリング<br>
      <a href="https://cardputer.cc/#/apps/HDMC">CardputerZero AppStore（共有コード: HDMC）↗</a>
    </td>
  </tr>
</table>

# CpZ_HDMI_Cast (`cpz-hdmi-cast`)

M5Stack CardputerZero の内蔵 LCD（320×170）の表示内容を、外部 HDMI ディスプレイまたはプロジェクターへ全画面ミラーリング出力するアプリケーションである。

HDMI 接続時に通常の Wayland デスクトップ環境が表示される標準挙動を維持したまま、CardputerZero 本体の APPLaunch から `HDMI Cast` を選択するだけでミラーリングの ON / OFF を切り替えられる。

---

## 主な特徴

- **通常デスクトップ環境との共存**：Wayland コンポジタ（`labwc`）上の全画面ウィンドウとして描画するため、ミラーリング停止時は即座に通常のデスクトップへ戻る。
- **低負荷動作**：C 言語および SDL2（OpenGL ES 2.0 / Broadcom VC4 V3D ハードウェア描画）で実装しており、フレーム変化がない場合は再描画をスキップする（静止時 CPU 約 1%、上限 30 fps）。
- **ニアレストネイバー拡大**：320×170 の内蔵 LCD 出力をアスペクト比維持・黒帯付きでドット鮮明に拡大描画する。
- **本体のみで完結する操作**：APPLaunch の `HDMI Cast` から最小構成の TUI（`HDMI out : < ON > < OFF >`）を開き、`Z` / `C`（または矢印キー）と `Enter`、`Esc` だけで操作できる。SSH や外部キーボードは不要である。
- **安全なプロセス分離**：ミラーリング本体を `systemd-run --user` による transient ユーザーサービス（`cpz-hdmi-cast.service`）として実行し、APPLaunch のプロセスグループ管理から分離している。

---

## 動作環境

- **ハードウェア**：M5Stack CardputerZero（Raspberry Pi CM0 / `arm64`）
- **OS**：Debian GNU/Linux 13 (trixie) ベースの Raspberry Pi OS（Wayland / `labwc` および `M5CardputerZero-APPLaunch` 稼働環境）
- **実行時依存パッケージ**：`libc6`, `libsdl2-2.0-0`, `iproute2`, `systemd`（標準環境に導入済み）
- **権限**：実行ユーザーが `video` および `input` グループに所属していること（`sudo` 実行は不要）

---

## インストール

### CardputerZero AppStore（推奨）

CardputerZero 本体の AppStore アプリから **`HDMI Cast`**（または共有コード **`HDMC`**）を検索してインストールする。

- ストアページ：[CardputerZero AppStore — HDMI Cast (`HDMC`)](https://cardputer.cc/#/apps/HDMC)

### `.deb` パッケージの手動インストール

GitHub Releases から `cpz-hdmi-cast_<version>_arm64.deb` を取得し、CardputerZero 上で以下を実行する。

```sh
sudo apt-get install ./cpz-hdmi-cast_0.1.1_arm64.deb
```

導入後、APPLaunch のカルーセル上に `HDMI Cast` アイコンが表示される。

---

## 使い方

### APPLaunch からの操作（基本）
1. HDMI ケーブルで外部ディスプレイまたはプロジェクターを接続する。
2. CardputerZero 本体の APPLaunch で **`HDMI Cast`** を選択し、`Enter` で TUI を開く。
   - 起動時、現在の状態（`ON` または `OFF`）が赤く反転表示される。
3. 操作キー：
   - **`Z` / `C`**（または **`←` / `→`**）：`< ON >` / `< OFF >` の選択を移動
   - **`Enter`**：選択した状態を適用（ミラーリング開始または停止）
   - **`Esc`**（または **`Q`**）：TUI を終了して APPLaunch へ戻る
4. ミラーリング稼働中は、APPLaunch 上で他アプリを起動・操作してもそのまま投影が継続する。

### CLI からの操作（任意）
SSH や端末から直接制御する場合は、以下のコマンドが利用できる。なお、ミラーリング本体は `systemd-run --user` による transient サービスとして起動されるため、起動時は `cpz-hdmi-cast-toggle` を使用する（`systemctl --user start cpz-hdmi-cast.service` は利用できない）。

```sh
# 状態の ON / OFF トグル（起動・停止）
cpz-hdmi-cast-toggle

# 状態確認・停止・ログ確認
systemctl --user is-active cpz-hdmi-cast.service
systemctl --user stop cpz-hdmi-cast.service
journalctl --user -u cpz-hdmi-cast.service -n 30 --no-pager
```

---

## 運用上の留意点

- **アスペクト比**：内蔵 LCD（320×170）を正方形ピクセル基準でアスペクト比維持描画する。16:9 以外の物理アスペクト比を持つモニターへ 16:9 信号が出力されて縦横に伸縮して見える場合は、モニター側のアスペクト比設定で調整すること。
- **内蔵 LCD のスリープ**：本体が無操作でスリープ（画面消灯）すると、ミラーリング側も黒画面となる。本体キー操作で LCD が復帰すれば投影も自動で再開する。
- **HDMI ケーブルの抜去**：ミラーリング稼働中に HDMI ケーブルを抜去すると、ミラーリングサービスは安全に自動終了する。再接続後、TUI から再度 `ON` にすることで投影を再開できる。

---

## アンインストール

```sh
sudo apt-get remove cpz-hdmi-cast
```

アンインストール時にミラーリングサービスが稼働している場合は自動で停止される。

---

## ソースからのビルドおよび `.deb` 生成

CardputerZero 実機上でビルドする場合、`libsdl2-dev` が必要となる。

```sh
sudo apt-get update
sudo apt-get install -y build-essential pkg-config libsdl2-dev

# ビルドのみ
make

# arm64 向け .deb パッケージ生成（dist/ 配下に出力）
make deb
```

---

## 関連資料

- 本プロジェクトの実機検証で判明した技術知見：[docs/technical-notes.md](docs/technical-notes.md)

---

## ライセンス

[MIT License](LICENSE)

---

本リポジトリは Gemini 4 Neon + Antigravity 2.41.1 にて開発された。
