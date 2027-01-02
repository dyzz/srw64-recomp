---
title: 常见问题
lead: 首次启动、转移存档、更新 HD 包和排查闪退。
---

<span id="install"></span>

## 安装与启动

<span id="rom"></span>

### 需要什么 ROM？

请自备《超级机器人大战64》**日版 Rev 0**，支持 `.z64`、`.v64`、`.n64`。游戏从 ROM 读取原作内容，下载包不含 ROM。可在安装页[核对 SHA-256](/zh/install/#rom)。

<span id="rom-location"></span>

### ROM 放在哪里？

先解压。需要改名时，保留原扩展名，文件名用 `rom.z64`、`rom.v64` 或 `rom.n64`。

- **Windows**：放在 `Marchwind64.exe` 旁边或 `%LOCALAPPDATA%\SRW64Recomp\`。先显示文件扩展名，避免写成 `rom.z64.z64`。
- **Linux / Steam Deck**：放在 `marchwind64.sh` 旁边或 `~/.local/share/srw64-recomp/`。
- **macOS / Android**：首次启动时选取文件，无需改名。
- **Switch**：放在 SD 卡的 `/switch/Marchwind64/`。

### 要装模拟器吗？和原版有什么区别？

无需模拟器或 BIOS。Marchwind64 原生运行，保留原版剧情，增加宽屏、快进、对白回看和自动存档。可在「设置 → 规则」关闭规则修正。查看[系统要求](/zh/install/#requirements)或[安卓兼容列表](/zh/android/)。

### Windows 怎么开启便携模式？

在 `Marchwind64.exe` 旁新建空文件夹 `user-data`。首次启动会补入已有存档和设置，正常退出后同步回用户目录。换电脑时复制整个游戏文件夹。

### Switch 怎么启动和更新？

按住 **R** 启动任意游戏，在 hbmenu 里选 Marchwind64。相簿模式内存不足。首次导入约需半分钟，运行中偶尔会卡顿。

Switch 不提示更新。安装[新版](/zh/install/#switch)前，**只删除**旧的 `fonts`、`dialogue`、`stages`、`splash`，保留 `game`、存档和设置，再解压新版。

<span id="saves"></span>

## 存档

### 怎么备份或转移存档？

**退出游戏，复制整个 `saves` 文件夹**，再放到目标设备的对应位置。

- **Windows** — `%LOCALAPPDATA%\SRW64Recomp\saves`
- **Windows 便携模式** — `user-data\saves`
- **macOS** — `~/Library/Application Support/SRW64Recomp/saves`
- **Linux / Steam Deck** — `~/.local/share/srw64-recomp/saves`
- **Android** — 文件 → Marchwind64 → `saves`
- **Switch** — `/switch/Marchwind64/saves`

### 能和模拟器互通吗？

可以。在「设置 → 存档」导出第 1、2 栏，支持 ares、Project64、mupen64plus 和 RetroArch。导入时把文件放进 `import`，再选「从模拟器导入」。游戏会新建存档栏，保留原存档。 `cartridge.sram` 可与 ares 的 `.ram` 直接互拷。

### 有即时存档吗？

没有。过关后、出击前和每回合开始时会自动保存。在标题画面读取回合存档，可从该回合起点重玩。默认保留 3 份场间、5 份回合存档，可在「设置 → 存档」调整或关闭。

<span id="hd"></span>

## HD 美术包

### HD 包怎么装？

[HD 包](/zh/install/#hd)可选，只替换画面。图片包括 AI 重绘和放大素材，来源见包内说明。

- **电脑**：把 `hd` 放在用户数据目录或游戏程序旁，两处都有时优先使用用户目录。macOS 请先在访达中把应用移到「应用程序」。
- **Android**：长按应用图标，选「导入 HD 包」，直接选择 ZIP。
- **Switch**：下载 Switch 专用包，解压到 SD 卡根目录。

<span id="hd-update"></span>

### 更新 HD 包能直接覆盖吗？

**不要覆盖或合并文件夹。** HD 包独立更新，版本没变就不用重下。电脑上手动更新或重装时：

1. 退出游戏，把原来的 `hd` 改名为 `hd-old`。
2. 解压新包，把新的 `hd` 放回原位置。
3. 确认能正常进入战斗后，再删除 `hd-old`。存档不受影响。

### 怎么切换原版和 HD？

按 **4**、**F6** 或按下手柄右摇杆，也可在「设置 → 通用 → 画面」切换。装有 HD 包时，每次启动默认用 HD。「地图单位图标」可单独切回原版，选择会保留。

## 语言与操作

### 怎么切换语言或改键？

「设置 → 语言」可切换中文、英文、日文和韩文（[테오](https://github.com/jung5441) 翻译），选择会保留。「设置 → 操作」可查看快捷键和修改键盘、手柄按键。Android 未接手柄时轻触屏幕即可显示按键。

### Steam Deck 怎么退出？

从 Steam 菜单选择「退出游戏」，即可保存并退出。

## 故障排查

### 开启 HD 后进入战斗就闪退？

切回原版画面（键盘 **F6**），重试同一场战斗。如果能进入，可能有旧文件残留，请[重新安装 HD 包](#hd-update)。仍然闪退时请[提交问题报告](#report)。

<span id="gpu"></span>

### 旧显卡能玩吗？画面卡住怎么办？

Windows 在旧显卡上会自动尝试 Direct3D 11 兼容模式。此时插帧、MSAA 和 RetroArch 滤镜不可用。

- **Windows**：从显卡厂商官网下载最新驱动。双显卡笔记本要更新两块显卡的驱动。
- **Linux**：更新发行版提供的 Mesa 或 NVIDIA 驱动。**Steam Deck** 更新 SteamOS。

<span id="report"></span>

### 怎么反馈问题或修改译文？

**程序问题**：在「设置 → 反馈」导出问题报告，附到 [GitHub Issues](https://github.com/dyzz/srw64-recomp/issues)，写明版本、平台和复现步骤。报告含设置和近期日志，不含 ROM 和存档。

**译文建议**：在[剧情](/zh/story/)或[图鉴](/zh/library/)页面对应的句子旁提交。
