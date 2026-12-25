# 本地输入与来源记录

本文件记录可复现实验所需、但不能提交进 Git 的输入。哈希是身份门禁，不代表
这些文件可以重新分发。

## 日版 ROM

- 文件位置：本地 `rom.z64`，不提交；
- 大小：33,554,432 字节；
- SHA-256：`ee5f4a21d8e5f7827d21199e27800edf250df9a8e4d10befb1a6992df597b13e`；
- 字节序 magic：`80371240`；
- 游戏代码/修订：`NS4J`, Rev 0；
- 头部 CRC：`1649d810 f73ad6d2`。

## 原始日文字形映射

- 仓库位置：`reference/original-glyph-map.csv`；
- 独立身份锁：`config/data/original-glyph-map.json`，记录当前 SHA-256（已偏离上游，见下节）；
- 来源：[Localize](https://github.com/snowyegret23/Localize)，提交 `91e0c15b76b44c302f29ddebc1c45e61f1828cd0`；
- 上游文件：`SRW N64/reference/srw64_glyph_map_seed.csv`，SHA-256
  `f9e98bfca8ba13e5b37287bad5c795d57dd3f48b9e0d7865b330a5d5c1bd3567`；
- 用途：从原始日文 ROM 解码文字，供原生语言目录、数据浏览和字体实验使用。

该映射最初从旧参考克隆原样迁入；构建不再依赖整个参考仓库。
ROM 身份、文本表和资源解析由 `src/srw64_rom/` 独立完成。

### 与上游种子的偏差（2026-09-17/18，按字库位图核对）

上游种子 1,936 行全部标为 `confirmed`，但其中 109 个字符由多个字形 ID 映射。
字库里每个图块是独立字形，两个图块位图不同却解出同一个字，多半有一个是误读：
109 组里只有 1 组（复合块尾块）位图完全相同，其余 108 组逐个比对后几乎每组都有一个
是完全不同的字。误读并不限于重复行，因此对全表重新核对。

核对方法：

1. 从 ROM 资源 0/1 解出字库位图（I4，504×504 与 504×252；半角 8×14 对应 ID 0–314，
   全角 14×14 从 `0x13B` 起，资源 1 从 `0x597` 起，与
   `src/srw64_native/battle_assets.py` 的 `font_tile` 同一套排布），按 ID 切出每个图块；
2. 用系统日文字体渲染全部 7,335 个 CP932 字符，对每个图块做形状排序：映射字排第一且
   领先明显的 1,149 行判为位图一致（随机抽 72 行人工复核，全部正确）；
3. 其余 602 个全角图块和全部 315 个半角图块逐个放大人工比对，并用修正后的文本上下文复核
   （如 1758+1774 连读「黄昏」、1504+1845 连读「焦燥」、442+488+441 连读「牛餓鬼」）；
   生僻字按部件与字库里已有的字逐笔比对（如 1318 的 歹 对 残 356、戈 对 戦 428，
   1919 的 黒 对 434、賣 对 士＋買 1175）；
4. 字库大部分区段按日文读音（五十音）排序，可作独立旁证：878 佐、879 左 落在
   「今困婚恨混 → 佐左差査 → 才済砕」，1401 印、1402 右 开启「印右鋭液円往荷」一段，
   1109 直 在「張徴町眺 → 直 → 沈鎮」，1200 父 在「付夫婦怖普 → 父 → 腐負赴」，
   1094 断 在「団 → 断 → 男談」，722 閣 在「確較 → 閣 → 学楽」，912 視 在「私 → 視 → 試歯」，
   1516 潰 按训读 つい(える) 落在「賃 → 潰 → 停」，新增的 1004 靭(ジン)、1562 悛(シュン)
   也正好落在「尽 → ? → 図」与「粛 → ? → 純」之间；种子原值（右、追、姉、対、殿、属、抱）
   放在这些位置都读不通。字名、精神指令、地形等区段以及几段后补字不按读音排。

结果（现为 2,020 行，全部 `confirmed`）：

- 修正 **147 行**：112 行是认错成别的汉字（457 闘→艦、1635 暗→抹、912 属→視、1109 追→直 等），
  24 行是复合块（1815+1816 合体→パーツ、1923–1953 重新切分、2047–2049 前→（前）、
  1478 蜂の巣→灰），6 行是符号与图标（212 $→±、217 p→%、218 _→～、226 Ⅱ→Ⅲ、
  258 f→🔧 修理扳手、259 c→小号 E），2 对整体互换（471/878 佐↔尉、879/1402 左↔右），
  1 行异体字（1920 遥→遙，与 1872 的新字形区分）。
- 新增 **84 行**：种子未映射但位图可辨的图块，含半角 `,゛゜#*@©▷◀▶$☆●vxqw`、
  全角 絵伯齢囮顧汰頻鷹龍綺妾撹看掘硬藻沢鞭贅泳戟桁痴皆還姑銭喋討寧斐惧洒厘逸曳汗隙絞蛇需庶迅籍聡伴眉捧鋒瞭摯榜郊袋諾憧廊 等，
  生僻字 靭(1004) 悛(1562) 殲(1318) 黷(1919)，描边的 Ｗ(1460)，
  以及复合块 1462–1464 `真・天馬翔覇`（1462 为 真＋・，构造同 1888「陣・」；1463 为 天＋馬；
  1464 左半是压缩的 翔、右半是压缩的 覇，与 1453、1166 逐部件对应）。
- 每行 `note` 以 `bitmap-corrected`、`bitmap-identified` 或 `bitmap-checked` 开头，记录原值和证据。
- 影响：相对上游种子，51,174 条 ROM 文本中 3,908 条的解码结果不同，共 5,851 处字形读法不同
  （含新增图块和复合块重新切分）；最高频的是 457「艦」1,081 处（先遣艦隊／出撃戦艦選択／対艦ミサイル）。

`FUN_8008d1d8` 记的是**游戏输入的 ASCII 字符**而非图块内容：代码把 `'p'`→217、`'$'`→212、
`'_'`→218，和 `'('`→224 一样是替身写法；这三个图块实际画的是 `%`、`±`、`～`。

#### 字形比例（`form` 列）

原作字库有四种比例，码表新增 `form` 列加以区分（载入器只读 `glyph_id` 与 `char`，
多出的列不影响解码）：

| form | 图块 | 数量 | 内容 |
| --- | --- | --- | --- |
| `half` | 8×14 | 270 | 数字、拉丁字母、平假名、片假名、标点 |
| `full` | 14×14 | 1,692 | 汉字与全角符号 |
| `compound` | 14×14 | 49 | 为控制间距把两三个字压进一格的复合块 |
| `icon` | 8×14 或 14×14 | 9 | 非文字图标，以文字或符号代替 |

同一个字出现在不同比例里是正常的：片假名 バ 有半角 187 和复合块 1936 里的压缩版，
B、P 有半角字母 12、26 和圆圈图标 242、241，射、格 有全角汉字 612、622 和攻击类型图标 243、244，
E 有半角字母 15 和仪表旁的小号 E 259，▶ 有半角 246、全角 576 和评级条格 291。
同一比例内的重复只剩 6 组，都是真实重复：全角 皆(710/1823)、討(1144/1853)、還(1597/1826)
是字库里画了两份的同一个字（主笔画分别只差 3、1、26 个像素）；复合块 ダブ(1944/1949)、
イン）(1937/1940/1943) 像素完全相同，ニン(1946/1951) 两块都画着 ニン，只是边缘带着不同邻字的残笔。
没有单独的"窄体汉字"一类：全角单字的主笔画宽度几乎都在 12–14 像素，
最窄的 目日自口白二当界冒 只是字形本身窄。

图标（`icon`）：241/242 是武器名尾部的圆圈 Ⓟ（移动后可用）与 Ⓑ（光束），243/244 是武器名前的
射撃与格闘图标，按文字替身 P/B/射/格 保留，因为 `src/srw64_native/weapon_traits.py` 依赖这几个
token 拆武器标记；575 是 MAP 武器图标；258（🔧）与 259（小号 E）是仪表格两侧的标记；
219/291 是评级条的空格与满格（▷／▶）。

#### 复合块

1923–1953 是原作为控制间距而特别切分的复合块：必杀技名整串压缩后按 14 像素切成若干块，
一块里常有两三个假名，也常有假名跨过块边界。切分规则：跨界的假名归主笔画像素（调色板索引 1）
较多的一侧，完全相等时归后一块；每组拼接结果都对照了实际使用它的文本。

| 组 | 各块内容 | 用于 |
| --- | --- | --- |
| 1815–1816 | パ／ーツ | t00_00517 |
| 1923–1925 | （量／グレ／ート） | t00_02609、02610 |
| 1926–1928 | （グ／レー／ト） | t00_02592、02613 |
| 1929–1931 | （マ／ジン／ガー） | t00_02607 |
| 1932–1934 | （ミ／ネル／バ） | t00_02608 |
| 1935–1937 | （ビル／バ／イン） | t00_02600 |
| 1938–1940 | （ダ／ンバ／イン） | t00_02611 |
| 1941–1943 | （サ／ーバ／イン） | t00_02612 |
| 1944–1948 | ダブ／ルバー／ニン／グファ／イヤー | t00_02592、02607–02609 |
| 1949–1953 | ダブ／ルライト／ニン／グバ／スター | t00_02593、02610、02613 |

（另有对应的「格…P」菜单文本。）上游种子在 1945–1953 的切分整体错位一个假名
（如 ーニ／ング／ファイヤー、ルラ／イト／ニング／バスター），拼接结果碰巧正确；
1934 种子写作 `バＸ）`，但图块只画了 バ、゛ 与 ），游戏实际显示「（ミネルバ）」，
没有机体名 ミネルバX 的 X。其余复合块是汉字两两压缩：1454–1456 酔舞／再現／江湖、
1457–1459 流派／東方／不敗、1462–1464 真・／天馬／翔覇、1886–1888 曼陀／羅円／陣・，
另有 632 能力、2047–2049（前）（中）（後）。

#### 未映射的图形

只剩 257（形似 Д，文本未用）和仪表格 260–272，解码为 `<G:…>`。260–270 是同一个竖条外形的
11 档填充（调色板索引自下而上逐行换色，260 为空、270 为满），271/272 是无描边的两种颜色版本。
它们只出现在 t00_05104–05149 这 46 条单格文本里：条前可选 258（🔧 修理扳手），
条后可选 259（小号 E），11 档 × 4 种组合，另加 271、272 各一条。扳手与 E 暗示和修理、
EN 有关，但具体界面未经运行确认。

原生字体是 HarmonyOS Sans 2.040（华为官方包里的原样文件与协议放在 `content/fonts/`，许可允许随软件原样再分发、不许单独分发或修改；`tools/content/prepare_fonts.py` 按哈希核对后放进应用包）和仓库里的符号字体 `content/fonts/SRW64Symbols.ttf`、按键图标字体 `content/fonts/SRW64Prompts.ttf`（Yukari “Shinmera” Hafner 的 PromptFont 改编，SIL OFL 1.1，许可与说明在 `content/fonts/LICENSE-SRW64Prompts.txt`，由 `tools/content/build_prompt_font.py` 从 Zelda64Recomp 带的 PromptFont 生成）。官方包来自[华为开发者设计资源页](https://developer.huawei.com/consumer/cn/design/resource/)，本地副本放 `assets/fonts/HarmonyOS-Sans-2.040.zip`，SHA-256 记在 `content/fonts/harmonyos-sans.json`。

日文字体 `content/fonts/SRW64SansJP.ttf` 改自 Google Fonts `ofl/notosansjp/NotoSansJP[wght].ttf`（Noto Sans JP 2.004，提交 66a36c8c，SHA-256 c2f3b4d4…c68f，SIL OFL 1.1），由 `tools/content/build_japanese_font.py` 截取、调整行高并改名，许可证在同目录的 `LICENSE-SRW64SansJP.txt`。

韩文（`ko` 分支，docs/design/korean.md）：台词、界面词条、名称记录和韩文标题 logo（`content/dialogue/ko/`、`content/locales/ko.json`、`content/art/ko/`）由 테오（jung5441，github.com/jung5441）提供，CC BY 4.0，2026-11-04 附在 jung5441/MARCHWIND64_Korean_patch issue #1。韩文字体：`content/fonts/DroidSansFallback.ttf`（AOSP，Apache-2.0，原样）；`SRW64BrushKO.ttf` 是 Google Fonts `ofl/nanumbrushscript/NanumBrushScript-Regular.ttf`（SHA-256 27ceaf57…1a31）的子集，`SRW64BannerKO.ttf` 是 corp.gmarket.com/fonts 的 `GmarketSansTTF.zip`（SHA-256 a2cc0ab9…ae02）里 `GmarketSansTTFBold.ttf` 的子集，都由 `tools/content/build_korean_fonts.py` 截取并改名（SIL OFL 1.1 的保留字体名），许可证在同目录的 `LICENSE-SRW64BrushKO.txt`、`LICENSE-SRW64BannerKO.txt`。

## Libretro 核心

原生 SRAM 对照工具使用核心报告的提交 `98c1b0d` 对应源码审查聚合保存区布局：
[libretro_memory.h](https://github.com/libretro/mupen64plus-libretro-nx/blob/98c1b0d/libretro/libretro_memory.h)
和 [sram.c](https://github.com/libretro/mupen64plus-libretro-nx/blob/98c1b0d/mupen64plus-core/src/device/cart/sram.c)。
本地副本位于 `build/recomp/reference-sram-source/`，两份文件 SHA-256 分别为
`4d89673af5424d31b391e6afcdaeaaca9fcf73d062637d32c9090906a428582e`
和 `609e1b94dd03384128c579abf0a90faeefea8c1f8a095f65a80a7cd68bdbe0fb`。
工具同时锁定下述已验收核心的完整 SHA-256 和运行时聚合保存区大小，导入前后
核查非 SRAM 字节未变。源码审查与参考模拟器实际读档结果分别保留。

- 核心：Mupen64Plus-Next arm64；
- 获取日期：2026-08-02；
- 来源：`https://buildbot.libretro.com/nightly/apple/osx/arm64/latest/mupen64plus_next_libretro.dylib.zip`；
- dylib SHA-256：
  `8cd7541261b06b89c18189d7621b825e4e6f906b64f4449056a40d0647a6f58d`；
- 本地位置：`build/libretro/cores/mupen64plus_next_libretro.dylib`。

`latest` 地址会漂移；任何不同哈希都应当作为新的运行时环境重新验证，不能沿用
当前截图或存档结论。

## Recomp 工具与参考运行时

固定输入见 `config/recomp/toolchain.json` 和 `config/recomp/requirements.lock`，
来源克隆、生成代码和二进制均位于忽略的 `build/recomp/`。

| 输入 | 固定提交/版本 | 当前用途 |
| --- | --- | --- |
| [N64Recomp / RSPRecomp](https://github.com/N64Recomp/N64Recomp) | `ffb39cdad1da5de07eaaa48bd1db4a89a7986771` | MIPS CPU 与 RSP 代码生成；递归依赖按父提交固定 |
| [n64sym](https://github.com/shygoo/n64sym) | `ccf4600f3389f1a84bde23339225cf372fdf7712` | libultra 签名候选；不能直接视为已确认的系统绑定。对本 ROM 的输出（`n64sym rom.z64 -s -f splat`）入库为 `config/recomp/n64sym-symbols.txt`，构建不再现场生成 |
| [N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime) | `cdf5abbd5026fef5c364c676e4667c45e42b6863` | 已构建完整静态运行库，接入 CPU 诊断宿主及 RSP 音频任务 |
| [spimdisasm](https://github.com/Decompollaborate/spimdisasm) | `1.42.4` | 分段反汇编与函数候选 |
| [splat](https://github.com/ethteck/splat) | `splat64==0.50.0` | 已准备的分段工具，当前扫描未依赖其导出 |
| [RT64](https://github.com/rt64/rt64) | `43373749dac9bbc1b653e6a02aed40a9e1783bed` | 实际 Metal 渲染及 GPU 帧缓冲读回；递归依赖按父提交固定 |
| [Zelda64Recomp](https://github.com/Zelda64Recomp/Zelda64Recomp) | `1a9c26613c6e0906140dc8bcca7362cbe00bf1eb` | 阅读宿主窗口与 RT64 接口用法的参考源码 |

N64ModernRuntime 自身的 N64Recomp 子模块为
`81213c1831fab2521a6a5459c67b63437d67e253`，递归依赖已初始化并编译。
宿主构建前逐字节检查该版本与独立生成器的 `recomp.h` 相同，以核对上下文及
helpers 的接口；这不表示两个提交的所有内部接口都相同。
bootstrap 的 `compiled` 状态指分析工具已编译，不指游戏宿主已编译。

图形依赖由 `tools/recomp/toolchain/prepare_rt64.py` 单独准备。Plume 子模块固定在
`d890ac899e505fb30040e037a4037cdeca68f033`。当前机器只有 Command Line Tools，
没有离线 Metal 编译器；实验采用可选的 MSL 源码嵌入方式，通过 Metal 运行时
源码编译接口加载同一份 SPIRV-Cross 输出。该后端原有的内部着色器也使用该接口。
两个源码适配位于忽略的克隆中，每次准备都会核对原始内容、固定提交和变更范围，
记录 `build/recomp/graphics-source-patches.json`；仓库保存适配脚本。Plume 的
`CocoaWindow` 从呈现线程往主队列投递读取窗口尺寸的 block，原版 block 直接捕获
`this`；RT64 结束时在图形线程释放交换链，退出时 SDL 的 `Cocoa_VideoQuit` 再跑
主循环，残留 block 读到已释放对象而崩溃（调过窗口大小后退出时出现过）。补丁让
block 共享一份存活标记，窗口析构后直接返回。另在本项目
CMake 中为固定 hlsl++ 版本补入 `labs` 的声明头文件。

GPU 图片由宿主使用 RT64 的 draw hook、Metal texture-to-buffer blit 和完成回调
读回并写出，不依赖系统桌面截图权限。输出代表实际 GPU 结果，是否正确仍须检查
对应场景及参考端，不能由图片存在推定整套游戏通过。

参考 ares v148 可执行文件位于 `/Applications/ares.app/Contents/MacOS/ares`，
本次 SHA-256 为
`7a49f00f96a691458461d7c9cf453d95c0f5c054389bbd87c253987b8b6fa345`。
运行时捕获同时记录 ROM、ares、会话和内存身份。结果及其边界见
[recomp-progress.md](../design/recomp-progress.md)。

## 共享 UI 依赖（2026-09-20）

默认游戏 UI 与可选姓名页原型使用 [RecompFrontend](https://github.com/N64Recomp/RecompFrontend)
提交 `b1a1477c6556aeb7ed45defbfb5924f721efebc1`，其中 RmlUi 子模块固定为
`7a06f27db04fe5d13a5dacc19b2b4544673a4eca`。独立锁见
`config/recomp/frontend.json`，实现范围与验证见[共享游戏界面](../native/shared-game-ui.md)与[姓名页原型](../native/shared-name-page-probe.md)。
只复用其 UI renderer 与 RmlUi，准备时记录原 renderer 和适配头文件的 SHA-256；
不更新现有 RT64/N64ModernRuntime，不提交依赖源码、字体或生成 shader。
运行时 FreeType 来自开发环境；这不是带完整依赖／字体授权清单的发行构建。
