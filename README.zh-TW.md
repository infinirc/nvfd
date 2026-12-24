# NVFD — NVIDIA 風扇控制守護程式

[English](README.md)

NVFD 是一款開源的 Linux NVIDIA GPU 風扇控制守護程式。透過 NVML API 直接控制風扇，支援 **X11、Wayland 及無頭伺服器**，不需要 `nvidia-settings`。

<img width="550" height="464" alt="截圖 2026-02-09 晚上8 32 24" src="https://github.com/user-attachments/assets/28427607-cf07-4e4f-89e4-eaa8d4f34189" />
<img width="657" height="444" alt="截圖 2026-02-09 晚上8 32 36" src="https://github.com/user-attachments/assets/90aaebd8-91a1-4465-a30a-facaa98aeeba" />

## 功能特色

- **互動式 TUI 儀表板** — 執行 `nvfd` 即可啟動即時 GPU 監控與控制介面
- **互動式曲線編輯器** — ncurses 視覺化風扇曲線編輯器，支援滑鼠操作
- 自訂風扇曲線（線性插值），即時追蹤溫度調整轉速
- 固定轉速模式
- 自動模式（將控制權交還 NVIDIA 驅動程式）
- 多 GPU 支援，單卡或全卡控制，自適應全顯/分頁顯示
- 透過 CLI 實現每張 GPU 的模式切換 (`nvfd 0 auto`, `nvfd 1 curve` 等)
- 即時溫度、使用率、記憶體、功耗監控
- Systemd 服務，關機時自動重設風扇
- 設定與風扇曲線變更會在下一個輪詢週期（5 秒）內自動生效，無需重新載入
- 自動提權為 root（無需手動輸入 sudo）
- 支援 [DGX Spark](#dgx-spark測試中)（測試中）

## TUI 儀表板

```
 NVFD v1.1 ─ GPU Fan Control                                    [q] Quit
─────────────────────────────────────────────────────────────────────────
 GPU 0: NVIDIA GeForce RTX 4090
   Temp      45°C   [##############·················]
   GPU Use   78%    [########################·······]
   Memory    12.3 / 24.0 GB
   Power     285 / 450 W

   Fan 0     52%    [################···············]
   Fan 1     53%    [################···············]

   Mode:   Auto   Manual   Curve
─────────────────────────────────────────────────────────────────────────
 [Tab] GPU  [m] Mode  [M] All  [↑↓] Speed ±5  [e] Edit Curve  [q] Quit
```

> 多 GPU：當終端機視窗夠大時，所有 GPU 會同時顯示。視窗較小時，以分頁方式切換 GPU。

## 免責聲明

使用 NVFD 的風險由使用者自行承擔。不當的風扇轉速設定可能會損壞 GPU 或其他硬體。Infinirc 不對因使用本軟體造成的任何損害負責。

建議：
1. 避免將風扇轉速設定過低或過高。
2. 定期監控 GPU 溫度。
3. 如有異常，執行 `nvfd auto` 將風扇控制權交還驅動程式。

## 系統需求

- NVIDIA GPU 搭配官方 NVIDIA 驅動程式（非開源 nouveau）
- Linux 作業系統
- `libjansson-dev` — JSON 函式庫
- `libncursesw5-dev` — ncurses 寬字元支援
- NVIDIA 驅動程式 R520 或更新版本 — NVFD 直接連結驅動程式附帶的 `libnvidia-ml.so.1`，不需要 CUDA toolkit 或 NVML 標頭檔

## 安裝

### 從原始碼安裝（建議）

```bash
git clone https://github.com/Infinirc/nvfd.git
cd nvfd
sudo scripts/install.sh
```

安裝腳本會自動：
- 偵測作業系統並安裝編譯所需依賴
- 編譯程式
- 安裝至 `/usr/local/bin/nvfd`
- 設定 systemd 服務
- 自動遷移 v1.x 舊設定

**可選：** 安裝實用工具腳本：
```bash
sudo scripts/install.sh --with-utils
```

詳見 [進階用法](#進階用法) 了解實用工具腳本的詳細資訊。

### 手動編譯

```bash
make
sudo make install
sudo systemctl enable --now nvfd.service
```

**可選：安裝實用工具**
```bash
sudo make install-utils
sudo systemctl daemon-reload
sudo systemctl enable --now nvfd-fan-control.service
```

## DGX Spark（測試中）

DGX Spark 的風扇控制需要一個核心模組，`scripts/install.sh` 會自動安裝，指令用法不變。

測試環境：EC 韌體 3.13.7、核心 7.0.0-1027-nvidia。EC 版本不同時模組不會載入。有問題請[開 Issue](https://github.com/Infinirc/nvfd/issues)。

風扇只有五段轉速，nvfd 會用最接近設定值的那一段：

| 轉速 | RPM（約） |
|------|-----------|
| 30%（原廠待機轉速） | 2000 |
| 40% | 2500 |
| 54% | 3100 |
| 75% | 3800 |
| 100% | 4450 |

- 風扇可以比原廠曲線快，不能更慢
- 減速每秒大約降 1%，曲線模式要等溫度降了約 5 °C 才會開始降
- `Temp` 是 GPU 溫度，`SoC` 是晶片最熱處的溫度，曲線看的是 `SoC`
- nvfd 控制風扇時，內建的 `acpi_fan` 感測器偶爾會讀到 0 RPM
- `nvfd status` 和儀表板也會顯示風扇 RPM

模組沒有載入時，可以看 `sudo dmesg | grep spark_ec_fan`，或重新執行 `sudo scripts/spark-module.sh install`。

## 解除安裝

### 使用解除安裝腳本

**不包含實用工具（預設）：**
```bash
sudo scripts/uninstall.sh
```

**包含實用工具：**
```bash
sudo scripts/uninstall.sh --with-utils
```

### 手動解除安裝

**不包含實用工具：**
```bash
sudo systemctl stop nvfd.service
sudo systemctl disable nvfd.service
sudo make uninstall
```

**包含實用工具：**
```bash
sudo systemctl stop nvfd.service
sudo systemctl disable nvfd.service
sudo systemctl stop nvfd-fan-control.service
sudo systemctl disable nvfd-fan-control.service
sudo make uninstall
sudo make uninstall-utils
```

**僅實用工具（保留 nvfd）：**
```bash
sudo systemctl stop nvfd-fan-control.service
sudo systemctl disable nvfd-fan-control.service
sudo make uninstall-utils
```

設定檔 `/etc/nvfd/` 會被保留，如需移除請手動刪除。

## 使用方式

```
nvfd                           互動式 TUI 儀表板（需在終端機執行）
nvfd auto                      將風扇控制權交還 NVIDIA 驅動程式
nvfd curve                     啟用自訂風扇曲線
nvfd curve <溫度> <轉速>        編輯風扇曲線控制點（例：nvfd curve 60 70）
nvfd curve show                顯示目前風扇曲線
nvfd curve edit                互動式曲線編輯器（ncurses）
nvfd curve reset               重設風扇曲線為預設值
nvfd <轉速>                    設定所有 GPU 固定轉速（30-100）
nvfd <GPU 編號> <轉速>          設定指定 GPU 固定轉速
nvfd <GPU 編號> auto            設定指定 GPU 為自動模式
nvfd <GPU 編號> curve           設定指定 GPU 為曲線模式
nvfd <GPU 編號> manual <轉速>    設定指定 GPU 為固定轉速
nvfd reset-fans                將風扇交還驅動程式，保留已儲存的模式
nvfd list                      列出所有 GPU
nvfd status                    顯示目前狀態
nvfd -h                        顯示說明
```

在終端機中不帶參數執行 `nvfd` 會啟動互動式 TUI 儀表板。
透過 systemd 啟動時（非 TTY）會自動進入守護程式模式。

### TUI 儀表板快捷鍵

| 按鍵 | 功能 |
|------|------|
| `Tab` / `Shift-Tab` | 切換 GPU（多 GPU 時）|
| `a` | 切換同步控制：單卡 ↔ 全卡 |
| `m` | 循環切換模式：Auto → Manual → Curve → Auto（依同步設定）|
| `M` | 一次切換所有 GPU 模式（不受同步設定影響）|
| `↑` / `↓` | 調整轉速 ±5%（手動模式）|
| `PgUp` / `PgDn` | 調整轉速 ±10%（手動模式）|
| `e` | 開啟曲線編輯器（曲線模式）|
| `q` | 退出（有修改時會詢問是否儲存）|

### 曲線編輯器快捷鍵

| 按鍵 | 功能 |
|------|------|
| `←` / `→` | 調整溫度 ±5°C |
| `↑` / `↓` | 調整轉速 ±5% |
| `t` | 直接輸入溫度數值 |
| `f` | 直接輸入轉速數值 |
| `a` | 新增控制點 |
| `d` | 刪除選取的控制點 |
| `Tab` | 選取下一個控制點 |
| `s` | 儲存並退出 |
| `r` | 重設為預設曲線 |
| `q` | 退出（有修改時會詢問是否儲存）|

### 模式說明

| 模式 | 說明 |
|------|------|
| `auto` | 將風扇控制權交還 NVIDIA 驅動程式，完全由驅動管理。|
| `curve` | 使用自訂溫度對轉速曲線控制風扇。|
| `manual` | 將風扇鎖定在固定百分比（透過 `nvfd <轉速>` 設定）。|

### 使用範例

```bash
# 啟動互動式 TUI 儀表板
nvfd

# 設定所有風扇為 80%
nvfd 80

# 設定 GPU 0 為 60%
nvfd 0 60

# 所有風扇交還驅動程式控制
nvfd auto

# 每張 GPU 的模式控制
nvfd 0 auto          # 設定 GPU 0 為自動模式
nvfd 1 curve         # 設定 GPU 1 為曲線模式
nvfd 0 manual 70     # 設定 GPU 0 為手動模式 70%

# 使用自訂風扇曲線
nvfd curve
nvfd curve show
nvfd curve 50 60    # 50°C 時風扇轉速 60%
nvfd curve edit     # 互動式曲線編輯器
nvfd curve reset    # 還原預設曲線

# 查看狀態
nvfd status
nvfd list
```

## 設定檔

設定檔儲存在 `/etc/nvfd/`：

| 檔案 | 用途 |
|------|------|
| `config.json` | 每張 GPU 的模式設定（auto / manual / curve）|
| `curve.json` | 風扇曲線控制點（溫度 → 轉速 %）|

### 風扇曲線格式

```json
{
    "30": 30,
    "40": 40,
    "50": 55,
    "60": 65,
    "70": 85,
    "80": 100
}
```

## Systemd 服務

```bash
sudo systemctl start nvfd      # 啟動風扇控制守護程式
sudo systemctl stop nvfd       # 停止（風扇重設為自動）
sudo systemctl restart nvfd    # 重新啟動
sudo systemctl status nvfd     # 查看狀態
```

守護程式關閉時會自動將所有風扇重設為驅動程式控制的自動模式。

### 錯誤處理

守護程式將所有錯誤視為致命錯誤：無法讀取設定檔或曲線檔、未知的模式、GPU 拒絕風扇指令。
它會將原因記錄到 journal、將風扇重設為自動模式，並以非零狀態結束，讓 systemd 重新啟動它
（`Restart=on-failure`，5 秒）。一分鐘內失敗五次後，服務會停留在 failed 狀態，而不是無限重啟。
服務單元為 `Type=notify` 並設有 30 秒 watchdog，因此若守護程式在輪詢中卡住，會被終止並重新啟動，
而不會讓風扇停留在最後設定的速度。啟動時，守護程式會將所有未設定為手動或曲線模式的 GPU 交還給驅動程式，
因此前一個未正常結束的執行個體也不會讓這些風扇停留在固定速度。若 `WatchdogSec` 低於輪詢週期（5 秒）的兩倍，守護程式會拒絕啟動。

可用 `journalctl -u nvfd -f` 觀察。

### 溫度失效保護

固定轉速和曲線都不知道晶片實際有多燙：曲線在最後一個點以上的所有溫度都維持該點的轉速，
手動模式則完全不看溫度。因此在每次寫入之前，守護程式會在 GPU 達到「開始自我降頻的溫度再低幾度」時，
把算出來的轉速往上拉到 100%——只會拉高、不會調低。該門檻透過
`nvmlDeviceGetTemperatureThreshold` 從驅動程式讀取。低於門檻 5°C 才會解除，避免在邊界反覆切換，
兩個方向都會記錄到 journal。若某張卡的驅動程式回報不出可用門檻，就會在啟動時記錄一次並在沒有失效保護的情況下運作。

風扇曲線不得隨著溫度上升而降低轉速：散熱變差會使溫度更高，而更高的溫度又要求更低的轉速。
`nvfd curve <temp> <speed>` 和曲線編輯器都會拒絕儲存這種曲線。已經存在的曲線仍可載入
——無法啟動的守護程式比形狀不佳的曲線更糟，而且有失效保護兜底——但每次啟動會記錄一次警告。

### 非正常結束後的風扇

`nvmlDeviceSetFanSpeed_v2` 會把卡切換成手動風扇策略，而該策略在設定它的行程結束後依然存在。
守護程式在所有它看得到的結束路徑上都會交還風扇，但攔截不到的終止方式（`SIGKILL`、OOM killer、
記憶體區段錯誤）以及重啟次數用盡之後就不會。因此服務單元加上了

```ini
ExecStopPost=-/usr/local/bin/nvfd reset-fans
```

無論守護程式怎麼結束都會執行。`nvfd reset-fans` 會把所有 GPU 交還驅動程式控制，
且刻意不動 `/etc/nvfd`，因此已儲存的模式會保留；`nvfd auto` 則會改寫它們。
`WatchdogSignal=SIGTERM` 同樣讓 watchdog 的終止落在守護程式自己的關閉流程上。

## 進階用法

### 溫度感知風扇控制

`nvfd-fan-control.sh` 實用工具可根據溫度閾值（帶遲滯）自動切換每張 GPU 的風扇模式：

```bash
# 使用預設閾值（up: 45°C, down: 35°C）運行
sudo nvfd-fan-control.sh

# 自訂閾值（帶遲滯）
sudo nvfd-fan-control.sh --threshold-up 50 --threshold-down 40

# 啟用詳細日誌
sudo nvfd-fan-control.sh -v
```

**遲滯說明：**
- `--threshold-up 45`：溫度**上升至 45°C 以上**時切換到**曲線模式**
- `--threshold-down 35`：溫度**下降至 35°C 以下**時切換到**自動模式**
- 在 35-45°C 之間：**保持當前模式**（防止頻繁切換）

該腳本會監控 GPU 溫度，並自動在以下模式之間切換每張 GPU：
- **自動模式**（安靜）：溫度低於 threshold-down 時
- **曲線模式**（散熱）：溫度高於 threshold-up 時

### 監控模式切換

您可以使用 **nvfd 儀表板** 即時監控模式切換：

```bash
nvfd
```

儀表板會顯示每張 GPU 的當前模式（Auto/Manual/Curve）。當 `nvfd-fan-control.sh` 切換 GPU 模式時，儀表板會在 5 秒內更新。

**重要說明：**
- **輪詢間隔：** 腳本每 **10 秒** 檢查一次 GPU 溫度
- **模式切換延遲：** 溫度超過閾值後，模式切換可能需要最多 10 秒
- **儀表板更新：** nvfd 守護程式每 5 秒讀取配置
- **總延遲：** 從溫度超過閾值到儀表板顯示新模式，總共需要 5-15 秒

#### Systemd 服務

使用 `--with-utils` 安裝後，服務單元已安裝但**預設未啟用**。啟用方法：

```bash
sudo systemctl enable --now nvfd-fan-control.service
```

該服務依賴於 `nvfd.service`，並會在 5 秒內自動偵測到配置變更。

**自訂閾值：** 編輯 `/etc/systemd/system/nvfd-fan-control.service` 並修改 `ExecStart` 行：
```ini
ExecStart=/usr/local/bin/nvfd-fan-control.sh --threshold-up 50 --threshold-down 40
```
然後重新載入並重啟：`sudo systemctl daemon-reload && sudo systemctl restart nvfd-fan-control.service`

### 依賴項

實用工具腳本需要：
- `nvidia-smi`（包含在 NVIDIA 驅動中）
- `nvfd` 二進位檔案（通過此套件安裝）

建置與運行皆不需要 CUDA toolkit。

## 從 v1.x 遷移

NVFD 會自動遷移舊版設定：

| 舊版 | 新版 |
|------|------|
| `/usr/local/bin/infinirc_gpu_fan_control` | `/usr/local/bin/nvfd` |
| `/etc/infinirc_gpu_fan_control.conf` | `/etc/nvfd/config.json` |
| `/etc/infinirc_gpu_fan_curve.json` | `/etc/nvfd/curve.json` |
| `infinirc-gpu-fan-control.service` | `nvfd.service` |

## 支援

如遇到任何問題，請[建立 Issue](https://github.com/Infinirc/nvfd/issues)。

## 授權條款

MIT License — 詳見 [LICENSE](LICENSE)。

`kmod/` 的核心模組為 GPL-2.0 — 詳見 [kmod/COPYING](kmod/COPYING)。EC 協定參考自 [spark_chill](https://github.com/darshwizard/spark_chill)。
