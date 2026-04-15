# PS IIDX ULTIMATE MOBILE BLE Controller

PlayStation beatmania IIDX コントローラーを BLE 経由で **beatmania IIDX ULTIMATE MOBILE** に接続する ESP32 用 Arduino スケッチです。  
XIAO ESP32C3 の利用を想定しています。

## 必要なライブラリ

- [PsxNewLib](https://github.com/SukkoPera/PsxNewLib) — PS2 コントローラー読み取り（ビットバン方式）
- [NimBLE-Arduino v2.x](https://github.com/h2zero/NimBLE-Arduino) — BLE 通信（カスタムプロファイル）

## ピン配置

| 機能           | ピン番号 |
| -------------- | -------- |
| PS2 ATT (CS)   | 5        |
| PS2 CMD (MOSI) | 10       |
| PS2 DAT (MISO) | 9        |
| PS2 CLK        | 8        |
| PS2 VCC        | 3V3      |
| PS2 GND        | GND      |
| 電源ボタン      | 3        |
| ステータス LED  | 4        |
| バッテリー電圧  | A0       |

> バッテリー電圧は分圧回路を介して A0 に入力してください。  
> また、電圧の最大値/最小値は利用するバッテリーにあわせて適宜調整してください。

<img src="./assets/ps2_BLE_gamepad.png">

## ボタンマッピング

| PS2 ボタン    | IIDX 入力            |
| ------------- | -------------------- |
| PSB_SQUARE    | B1（白鍵 1）         |
| PSB_L1        | B2（黒鍵 1）         |
| PSB_CROSS     | B3（白鍵 2）         |
| PSB_R1        | B4（黒鍵 2）         |
| PSB_CIRCLE    | B5（白鍵 3）         |
| PSB_L2        | B6（黒鍵 3）         |
| PSB_PAD_LEFT  | B7（白鍵 4）         |
| PSB_PAD_UP    | スクラッチ 時計回り  |
| PSB_PAD_DOWN  | スクラッチ 反時計回り|
| PSB_START     | START                |
| PSB_SELECT    | SELECT               |

## スクラッチ入力の仕組み

PS IIDX コントローラーはデジタル専用のため、スクラッチはアナログ値ではなく十字キーの UP/DOWN として出力されます。  
スケッチ内では以下の方式で処理しています。

- **PS2 ポーリング（2 ms 間隔）**: BLE 送信より高頻度にポーリングし、エッジの取りこぼしを防ぐ
- **立ち上がりエッジ検出**: UP/DOWN の最初のフレームのみスクラッチ値を送信（1 動作 = 1 入力）
- **ホールド送信（3 フレーム / 約 24 ms）**: BLE コネクションインターバルをまたいでも確実に届くよう、検出後は数フレームにわたってスクラッチ値を保持して送信する

スクラッチ値・ホールドフレーム数はスケッチ冒頭の定数で調整できます。

```cpp
static const uint8_t SCRATCH_STEP        = 30;  // 1入力あたりの回転量
static const uint8_t SCRATCH_HOLD_FRAMES = 3;   // 値を保持するフレーム数
```

## BLE プロトコル

ULTIMATE MOBILE 向けのカスタム 10 バイトパケットを使用します。  
witikoさんの[ブログ記事](https://watiko.net/2020/12/08/playing-beatmania-iidx-um-with-unofficial-controller/)を参考にさせていただきました。  

| バイト | 内容                         |
| ------ | ---------------------------- |
| 0      | スクラッチ値                 |
| 1      | 0x00（固定）                 |
| 2      | `btn_b << 4 \| btn_c`        |
| 3      | `btn_d`（START / SELECT）    |
| 4      | カウンター（奇数列）         |
| 5–9    | バイト 0–4 と同内容（偶数列カウンター）|

パケットは 2 つの同一ハーフで構成され、それぞれ異なるカウンター値が付加されます。

## LED の動作

| 状態                        | LED              |
| --------------------------- | ---------------- |
| 起動中 / 未接続（バッテリー正常） | 500 ms 点滅  |
| BLE 接続済み（バッテリー正常）    | 点灯（常時） |
| バッテリー残量 20% 未満         | 100 ms 高速点滅（接続状態に関わらず） |
| ディープスリープ移行時          | 消灯             |

## スリープ機能

電源ボタン（GPIO 3）を **1 秒間長押し**すると ESP32 がディープスリープに入ります。  
同ボタンを押すと復帰します。

## バッテリー残量通知

標準 BLE Battery Service（UUID: `0x180F`）を実装しています。  
Battery Level Characteristic（UUID: `0x2A19`）で 0–100% の値を通知するため、OS のBluetooth設定などで残量を確認できます。

- A0 の電圧を 16 回サンプリングして平均化（ADC ノイズ低減）
- **10 秒ごと**に値を更新し、接続中はホストへ通知
- バッテリー残量が **20% を下回ると LED が高速点滅**（100 ms 間隔）

以下の定数でバッテリー設定を調整できます。

```cpp
static const float    VBATT_MAX             = 4.10f;   // 満充電電圧 (V)
static const float    VBATT_MIN             = 3.00f;   // カットオフ電圧 (V)
static const float    LOW_BATTERY_THRESHOLD = 0.20f;   // 高速点滅トリガー (0.0–1.0)
static const uint32_t BATTERY_UPDATE_MS     = 10000;   // 更新間隔 (ms)
```

## ライセンス

PsxNewLib を継承して GNU GPL v3 またはそれ以降のバージョンに従います。
