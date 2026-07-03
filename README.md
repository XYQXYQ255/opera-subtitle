# 传统戏剧字幕棱镜投影控制台 (opera-subtitle)

基于 ESP32-S3 + ST7789 TFT 的戏曲字幕分光棱镜投影系统。后台人员手机 WiFi 遥控字幕切换，支持中英双语、自动滚动。**零外部依赖固件，单文件部署。**

- **WiFi 热点**：`OperaSubtitle` / `12345678`
- **访问地址**：`http://192.168.4.1`
- **硬件**：ESP32-S3 + 金逸晨 2.0" ST7789 TFT (240×320 SPI)

---

## 硬件接线

| ST7789 引脚 | ESP32-S3 GPIO |
|:---:|:---:|
| VCC | 3.3V |
| GND | GND |
| SCL (SCK) | GPIO 12 (HW SPI) |
| SDA (MOSI) | GPIO 11 (HW SPI) |
| RES (RST) | GPIO 5 |
| DC | GPIO 4 |
| CS | GPIO 10 |
| BL (背光) | 3.3V（硬接，无 PWM 调光） |

---

## 系统架构

```
┌──────────────────────────────────────────────┐
│  ESP32-S3                                     │
│  WiFi AP: OperaSubtitle / 12345678            │
│                                               │
│  HW SPI → ST7789 2.0" TFT (320×240 横屏)      │
│  BL 硬接 3.3V                                 │
│  LittleFS → 剧本 JSON 文件                     │
│                                               │
│  API:                                         │
│    GET  /api/state    → 当前状态 JSON          │
│    POST /api/control  → 控制指令               │
│    GET  /api/files    → 剧本文件列表            │
│    POST /api/load     → 加载剧本               │
│    POST /api/upload   → 上传新剧本             │
│    POST /api/delete   → 删除剧本               │
│    POST /api/display  → 中文字幕 bitmap        │
└──────────────────┬───────────────────────────┘
                   │ WiFi
                   ↓
┌──────────────────────────────────┐
│  后台人员手机/平板浏览器           │
│                                  │
│  🎬 演出控制                      │
│  📜 剧本管理 — 选择/上传/删除      │
│  ⚙️ 设置 — 亮度/间隔/英文开关     │
└──────────────────────────────────┘
```

---

## TFT 屏幕布局 (320×240 横屏)

```
┌──────────────────────────────────────┐
│  MANUAL  1/16                        │  ← 状态栏
│──────────────────────────────────────│
│                                      │
│       原来姹紫嫣红开遍                 │  ← 中文字幕 (Canvas→bitmap)
│       似这般都付与                     │     52px 自动换行+动态字号
│                                      │
│──────────────────────────────────────│
│  The flowers are in full bloom       │  ← 英文翻译 (5×7 字体)
│  Yet all abandoned to crumbling...   │
│──────────────────────────────────────│
│  ████████░░░░░░░░░░░░░░  1/16       │  ← 进度条
└──────────────────────────────────────┘
```

---

## 技术方案

### 中文字幕渲染

ESP32-S3 内存有限（320KB RAM），无法内嵌中文字库。采用**浏览器端渲染**方案：

```
手机浏览器 Canvas API
  → 渲染中文为 1-bit 位图（白字黑底）
  → base64 编码
  → HTTP POST /api/display
  → ESP32 解码 → ST7789 drawBitmap
```

- Canvas 300×148 → 自动换行（measureText 精确测量）
- 动态字号：52/44/38/32/28px 逐级尝试，选能完整显示的最大字号
- 每像素 1 bit，300×148 约 5.5KB，40MHz SPI 传输约 15ms

### 英文 + 状态栏渲染

ESP32 侧直接用内置 5×7 ASCII 点阵字体 (480 bytes) 渲染，无需浏览器参与。

### ST7789 驱动

**弃用 TFT_eSPI**，直接用 Arduino SPI 库手写最小驱动（~130 行）。原因见下方踩坑记录。

---

## 踩坑记录

### 1. TFT_eSPI 在 ESP32-S3 上崩溃（StoreProhibited）

**现象**：烧录后 WiFi 热点不出现，串口报 `StoreProhibited` 崩溃。

**根因**：Arduino ESP32-S3 定义 `FSPI=0`（esp32-hal-spi.h），但 IDF 层 `REG_SPI_BASE(0)` 在 S3 上返回 0。TFT_eSPI 用 `FSPI=0` 计算 SPI 寄存器地址得到非法地址，`tft.init()` 直接崩溃在内存访问。

**尝试的修复**：
- `-DSPI_PORT=2` → 被 `TFT_eSPI_ESP32_S3.h:83` 的 `#define SPI_PORT FSPI` 无条件覆盖
- `-DUSE_FSPI_PORT` → 理论正确设 `SPI_PORT=2`，但 `FSPI` 在 Arduino 层仍为 0，库内部仍有路径引用错误值

**最终方案**：彻底弃用 TFT_eSPI，直接用 `SPI.begin(SCK, -1, MOSI)` 初始化硬件 SPI + 手写 ST7789 命令序列。不经过任何第三方库的端口号映射，从根本上避免崩溃。

### 2. 中文字幕不显示

**现象**：英文和状态栏正常，中文区域始终空白。

**根因**：
- `renderLocal()` 每次调用都 `stFillScreen(BLACK)` 全屏清空，浏览器发来的中文 bitmap 立即被擦除
- `handleAPIDisplay()` 中 bitmap 尺寸校验写死 `bmpW > 240`（竖屏值），横屏 Canvas 300px 宽的 bitmap 全部被拒绝返回 400

**修复**：
- `renderLocal()` 改为分区局部清除（只清标题/英文/进度条区域），保护中文 bitmap 区域不被覆盖
- 尺寸校验改为 `bmpW > TFT_W`（320），接受 300px 宽的横屏 bitmap

### 3. 中文超出屏幕边界

**现象**：长句如 "似这般都付与断井颓垣" 只显示中间几个字，首尾被裁切。

**根因**：Canvas 渲染中文时用固定字号（52px），10 个字约 520px 宽远超 Canvas 300px，`ctx.fillText` 居中绘制导致两端被 Canvas 边界裁剪。

**修复**：增加 `wrapText()` 函数，用 `ctx.measureText()` 精确测量每个字的像素宽度，超宽自动换行。同时加动态字号退让（52→44→38→32→28），确保任意长度字幕都能完整显示。

### 4. 顶部显示问号

**现象**：屏幕顶部状态栏显示 `??????` 而非剧名。

**根因**：剧名 "贵妃醉酒·海岛冰轮" 包含中文，但 ESP32 侧用的是 5×7 ASCII 点阵字体（仅覆盖 ASCII 32-127），非 ASCII 字符被替换为 `?`。

**修复**：顶部状态栏改为显示模式 + 进度信息（如 `AUTO 5s  3/16`），纯 ASCII 无中文依赖。

---

## 剧本 JSON 格式

```json
{
  "name": "牡丹亭·游园惊梦",
  "subs": [
    {"cn": "原来姹紫嫣红开遍", "en": "The flowers are in full bloom"},
    {"cn": "似这般都付与断井颓垣", "en": "Yet all abandoned to crumbling wells"}
  ]
}
```

- `cn`：中文字幕（必填）
- `en`：英文翻译（可选，为空则只显示中文）

---

## 部署

```powershell
# 上传 LittleFS 文件
& "C:\Users\asus\.platformio\penv\Scripts\platformio.exe" run --target uploadfs

# 烧录固件
& "C:\Users\asus\.platformio\penv\Scripts\platformio.exe" run --target upload

# 串口监视
& "C:\Users\asus\.platformio\penv\Scripts\platformio.exe" device monitor
```

---

## 使用流程

1. ESP32 上电 → 手机连 WiFi `OperaSubtitle` / `12345678`
2. 浏览器打开 `http://192.168.4.1` → 自动加载内置剧本《贵妃醉酒》
3. 点「▶ 自动」开启自动滚动（默认 5 秒一句），或手动点◀ ▶
4. 快捷键：**← → 方向键**翻句，**空格键**下一句，**A 键**切换自动/手动
5. 剧本管理页可上传/删除 JSON 剧本

---

## API

### GET /api/state

```json
{
  "playName": "贵妃醉酒·海岛冰轮",
  "subIndex": 2,
  "totalSubs": 16,
  "autoMode": true,
  "interval": 5,
  "brightness": 255,
  "showEnglish": true,
  "displayOn": true,
  "cn": "良辰美景奈何天",
  "en": "What a fine day this is"
}
```

### POST /api/control

| 参数 | 值 | 说明 |
|------|-----|------|
| next | 1 | 下一句 |
| prev | 1 | 上一句 |
| goto | N | 跳转到第 N 句 (0-indexed) |
| auto | 0/1 | 关闭/开启自动滚动 |
| interval | N | 自动滚动间隔 (2-30 秒) |
| brightness | 0-255 | 背光亮度 |
| english | 0/1 | 隐藏/显示英文 |
| display | 0/1 | 关闭/开启屏幕 |

---

## 项目文件

```
opera-subtitle/
├── platformio.ini      # PlatformIO 配置（仅依赖 ArduinoJson）
├── README.md
├── .gitignore
├── src/main.cpp        # 固件单文件 (~820 行)
│   ├── ST7789 最小驱动 (~130 行)
│   ├── 5×7 ASCII 字体   (~30 行)
│   ├── WiFi AP + REST API
│   ├── LittleFS 剧本管理
│   └── 内嵌 HTML 前端   (~400 行)
└── data/
    ├── index.html       # 前端源码（可独立调试）
    └── mudan.json       # 示例剧本《牡丹亭·游园惊梦》
```

---

## 待办

- [ ] 与分光棱镜物理结构集成安装
- [ ] 实景演出真机测试
- [ ] BH1750 光照传感器 → 根据舞台灯光自动调亮度
- [ ] 舵机微调棱镜角度 → 手机遥控校准投影位置
- [ ] 蓝牙翻页器支持 → 后台人员手持遥控器切字幕
- [ ] 多语言增强：支持繁体中文、日语、韩语字幕
- [ ] BL 从 3.3V 硬接改为 GPIO PWM → 恢复亮度控制
