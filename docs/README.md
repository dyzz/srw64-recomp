# 技术文档索引

更新：2026-09-23。游戏图形宿主仍只支持 macOS；新增的可移植启动与 ROM 导入层不等于 Win/Linux 游戏移植完成。仓库维护统一日版 ROM 的原生 recomp、内容工具与运行验证。旧 ROM 汉化流水线已移除。文档按主题分目录；带日期的文档记录当时的结论，`build/` 下的证据链接只在本地存在。

| 目录 | 内容 |
| --- | --- |
| [`guide/`](#使用与开发guide) | 试玩、构建与开发、调试接口、存档、来源记录 |
| [`gameplay/`](#玩法规则与原版缺陷gameplay) | 原版 Bug 登记、基础修复、可选规则、改造上限与继承、隐藏要素 |
| [`native/`](#原生界面与呈现native) | 对白、阅读控制、姓名页、开场、设置窗口、画面与模型替换、退出生命周期 |
| [`script/`](#关卡脚本script) | 事件脚本解析、指令语义、运行观察、脚本注入、迷你关卡、剧情审阅站 |
| [`data/`](#原始数据data) | 原始数据目录、图片与武器标记、3D 资源与模型查看器 |
| [`design/`](#规划与历史实验design) | 路线图、recomp 方案与实施记录、架构研究、字体与美术实验 |

## 从这里开始

| 目的 | 文档 |
| --- | --- |
| 启动试玩、按键、阅读操作、选角页与「选项」菜单 | [原生试玩](guide/native-playtest.md) |
| 构建、源码责任、验证开关、证据与清理 | [原生开发指南](guide/native-development.md) |
| 不靠人工按键驱动实机：启动隔离会话、按键、截图、读状态、操作原生界面（命令行与 MCP） | [调试接口与 MCP](guide/debug-interface.md) |
| 不启动游戏检查界面文字有没有超出框（各语言、各窗口尺寸） | [界面排版离线审计](guide/ui-layout-audit.md) |
| 原版有哪些 Bug、我们修了哪些、怎么开关 | [原版 Bug 登记](gameplay/original-bug-register.md) → [基础修复](gameplay/base-fixes.md)、[可选规则修正](gameplay/rule-fixes.md) |
| 伤害／命中／暴击怎么算，防御判定与精神指令有哪些效果 | [战斗计算](gameplay/battle-formulas.md) |
| 原版怎么读手柄、每个键在每个画面里做什么（重映射前先看） | [原版按键绑定](gameplay/original-controls.md) |
| 翻译名称、界面标签与系统提示（词条表） | [数据文本汉化](native/localization-terms.md) |
| 成就列表（英／简／繁／韩，暂定）与当前状态 | [成就列表](guide/achievements.md) |
| 修改或翻译剧情与战斗台词（纯文本，玩家可改） | [台词文本文件](guide/dialogue-text.md) |
| [多语言台词叠加](design/dialogue-layering.md) | 桌面／准备数据的来源保留、旧格式兼容、离线回归与 Switch 验收 |
| 做音乐替换或战斗语音 MOD：包格式与歌号、人物、台词记录号对应表 | [音乐与战斗语音 MOD](guide/audio-mods/README.md) |
| 给原版关卡加剧情事件（人物加入、改分支）：写法与场景号对照表 | [剧情 MOD](guide/story-mods/README.md) |
| 加一种阅读语言或改现有语言的文字：翻译流程、规则清单与韩文专名表 | [语言包 MOD](guide/language-mods/README.md) |
| 全部文本的分类导出，剧情与战斗台词的中英机翻（DeepSeek）、审校、台词文件与后续阶段 | [全文本地化规划](design/translation-plan.md) |
| 对白框怎样多显示字、少翻页：字体、字号、整条连排与翻页位置 | [对白排版](design/dialogue-typesetting.md) |
| 接下来要做的功能 | [后续路线图](design/roadmap.md) |
| 首发与后续功能范围 | [内置 MOD 路线图](design/mod-roadmap.md) |
| 原生启动、首次 ROM 导入与跨平台发布改造 | [P0 发布计划](design/cross-platform-release-plan.md) → [P1 原生导入](design/native-rom-importer.md) → [三平台移植计划](design/three-platform-port.md) → [安卓移植方案](design/android-port.md) |

## 使用与开发（guide/）

| 文档 | 内容 |
| --- | --- |
| [原生试玩](guide/native-playtest.md) | 启动参数、完整按键表、阅读操作、选角页与「选项」菜单、存档历史 |
| [原生开发指南](guide/native-development.md) | 当前能力与限制、源码与工具目录、构建与组件测试、验证用环境变量与控制文件、证据与清理 |
| [调试接口与 MCP](guide/debug-interface.md) | 宿主 JSON-RPC 方法、输入覆盖范围、命令行 `srw64ctl.py`、MCP 工具、实测与限制 |
| [界面排版离线审计](guide/ui-layout-audit.md) | 用录下的页面状态在无游戏的小窗口里排版共用界面、截图、报告溢出；首次审计修掉的问题 |
| [Windows/Linux 便携数据](guide/desktop-portable.md) | 游戏目录优先、系统用户目录导入与退出同步、覆盖确认及备份、测试边界 |
| [发布构建](guide/release.md) | 从一个提交构建应用与单独的 HD 包、HD 包的安装与声明、手动发布 |
| [HD 包各版更新内容](guide/hd-releases.md) | 每版 HD 包相对上一版改了什么（逐包比对的数字）、要配的程序版本、发布说明要补的图片来源 |
| [Linux 与 Steam Deck 构建](guide/linux-build.md) | 在 Mac 上用 Docker 构建 Linux x64 包、随包依赖与链接检查、Deck 安装、与 macOS 的差别和验证记录 |
| [台词文本文件](guide/dialogue-text.md) | 剧情、选择肢与战斗台词的纯文本格式、附带文件与用户目录覆盖、F5 重新载入与错误报告 |
| [音乐与战斗语音 MOD](guide/audio-mods/README.md) | 给 MOD 作者（及其 AI）的格式说明，附 49 首歌、人物、机体、11548 句战斗台词的 CSV 对应表 |
| [剧情 MOD](guide/story-mods/README.md) | 给 MOD 作者（及其 AI）的剧情脚本写法：触发时机、条件、动作、跨关标记，附全部关卡的场景号对照表 |
| [语言包 MOD](guide/language-mods/README.md) | 给语言包作者（及其 AI）的翻译流程、文件对照、规则清单、检查与边改边看，附韩文演示包的专名表 |
| [原生存档恢复](guide/native-save-recovery.md) | 历史存档列表与显式恢复、完整性回退、通关档冷启动证据 |
| [本地输入与来源记录](guide/provenance.md) | 原 ROM 身份、日文字形表、固定工具链与参考资料 |

## 玩法：规则与原版缺陷（gameplay/）

| 文档 | 内容 |
| --- | --- |
| [战斗计算](gameplay/battle-formulas.md) | 伤害与命中公式、暴击、分身／切り払い／假身／护罩／S防御、反撃／回避／防御 三个指令、精神指令位图与持续时间 |
| [原版 Bug 登记](gameplay/original-bug-register.md) | 网上 Bug 报告、来源分歧、已确认原因（BUG01–05）与建议复现步骤 |
| [基础修复](gameplay/base-fixes.md) | 默认生效、没有开关的缺陷修复（BUG05 五飞假身） |
| [BUG06 OZ 路线缺万丈与戴坦三号](gameplay/daitarn-oz-investigation.md) | 真实系主角走 OZ 路线时加入事件漏登记万丈：原因、修法与旧存档修补 |
| [可选规则修正](gameplay/rule-fixes.md) | 超能力、圣战士、限界、底力、武器改造继承、奥拉斩威力等修正，以及假身、改造上限突破、离队退款等难度调整：原因、依据、开关与实机核对 |
| [改造段数与上限](gameplay/upgrade-limits.md) | “丑小鸭”上限、每段增量与价格、上限突破、升级规则文件 |
| [金手指](gameplay/cheats.md) | 设置「作弊」页的六项：资金、部件、EN、SP、气力 150、改机师等级；地址与上限依据、为什么不用 libretro 的码 |
| [框体与滤镜](native/bezels-and-filters.md) | RetroArch 的 overlay 框体（仅 4:3）与 slang 滤镜（librashader，目前只接了 Metal）：用法、接在哪一步、透明窗口对位、验证 |
| [改造继承分析](gameplay/upgrade-inheritance.md) | 换机时改造段数如何搬运、前任表与武器映射、疑似漏项（静态分析） |
| [合体技](gameplay/combination-attacks.md) | 25 件合体技的参加者表、相邻与驾驶员组合判定、威力平均×倍率；各画面显示条件与能力页「一直显示＋提示缺的搭档」的做法 |
| [隐藏要素](gameplay/hidden-elements.md) | 隐藏机体／驾驶员、说服与分歧条件在脚本中的实现，与攻略对照（静态分析） |
| [Link Battler 联动](gameplay/link-battler.md) | F91、ゴーショーグン、ザンボット3 的开放判定、插入关、等级对齐与 GB 数据块格式；原生版用联动页勾选代替卡带 |
| [原版按键绑定](gameplay/original-controls.md) | 采样层与三张输入表、连发时序、摇杆折算、Z＋START 与开机 START、各画面每个键的用途、调试菜单与调试 overlay（静态分析） |

## 原生界面与呈现（native/）

| 文档 | 内容 |
| --- | --- |
| [对白 UI](native/native-dialogue-ui.md) | 双框对白、整条连排与后台确认、分页、回看、自动阅读、快进与跳过 |
| [阅读指示器](native/native-reading-indicators.md) | 自动档位、下一句进度、当前说话框 |
| [对白闪烁](native/native-dialogue-flicker.md) | 间歇性画面／底栏消失的原因与修复证据 |
| [对话框 HD 边框](native/native-dialogue-runtime-hd.md) | 资源 1296 的 13 张边框切片按原版设计重画，RT64 哈希替换 |
| [主角选择与确认页](native/native-name-entry.md) | 窗口内选角页与双人确认页、原版姓名区、默认名写入、关闭后的按键释放 |
| [默认姓名三语显示](native/default-names.md) | 不许改名；姓名区存原版字形，默认名按阅读语言显示；接入点、存档兼容与译名表 |
| [部队名固定](native/fixed-unit-name.md) | 部队名不许改：命名选择自动答「それでかまわない」、3D5E 不开页面、默认名按语言显示；3D5E／部队名页（模式 6、状态 4、保留名校验）的静态分析 |
| [共享姓名页原型](native/shared-name-page-probe.md) | 固定 RecompFrontend/RmlUi、独立的选角与确认页及脚本化验证 |
| [场间主菜单接管](native/native-intermission-menu.md) | 原版调度表、布局表、面板几何与 8 张背景的静态分析；保持原构图的 RmlUi 接管、实机验证（12 项）与未验证清单 |
| [改造画面接管](native/native-upgrade-screens.md) | ユニット改造／武器改造 五个画面：原版列表、详情与状态机的静态分析，保持原构图的 RmlUi 接管，与 15 段规则钩子的配合，实机验证与未验证清单 |
| [強化パーツ 画面接管](native/native-parts-screens.md) | 机体列表、槽位与库存、持有者三个画面：原版列表、加成表与状态机的静态分析，保持原构图的 RmlUi 接管，装卸走原版函数，实机验证与未验证清单 |
| [能力查看画面接管](native/native-ability-screens.md) | ユニット能力／パイロット能力 五个只读画面：列表、机体能力页、武器一览、驾驶员能力页的静态分析与 RmlUi 接管，实机验证与未验证清单 |
| [のりかえ 画面接管](native/native-swap-screens.md) | 驾驶员／妖精列表、目标列表、确认页五个画面的静态分析与 RmlUi 接管，换乘走原版函数；测试关卡与未验证清单 |
| [データセーブ 画面接管](native/native-save-screens.md) | 存储介质选择与两栏存档页（含覆盖确认、コントローラパック 提示）的静态分析与 RmlUi 接管，写入走原版 SRAM／Pak 例程；存档头记录格式 |
| [数据文本汉化与译名规范](native/localization-terms.md) | 名称、标签与系统提示的词条表：分区、展开工具与检查，中英文统一译名（作品、构词、主要人物） |
| [战前确认 UI](native/native-battle-ui.md) | 双方信息、武器补正与最终概率、反击／回避／防御、原游戏流程接线与迷你关卡验证 |
| [战前 UI 设计说明](native/battle-ui-design-brief.md) | 攻击与反击两种布局的设计目标、信息分区与验收要求，附实机基线截图 |
| [SDL/RmlUi 游戏界面](native/shared-game-ui.md) | 默认共享页面、线程边界、输入与真实游戏验证 |
| [macOS 兼容构建](native/macos-release.md) | 固定源码依赖、macOS 14 部署目标与本地应用打包 |
| [通用 Plume 像素合成](native/plume-pixel-compositor.md) | 后端无关上传／混合、GPU 完成资源引用、三平台离屏回读与可选游戏接线 |
| [跨平台文字组件](native/portable-text.md) | ICU／HarfBuzz／FreeType 排版与 CPU 栅格化、字体快照、Reader 适配和独立验证 |
| [开场文字](native/native-intro.md) | 开场缩放文字跳过与资源提取 |
| [设置窗口](native/settings-window.md) | 菜单栏「选项」与设置窗口的结构、元数据与验收；游戏内叠加的五页面板（通用／界面／规则／操作／关于）与键位 |
| [更新检查](native/update-check.md) | 读官网 `/latest.json` 比版本：「关于」页与 macOS 应用菜单手动检查、首次在标题询问后每天最多一次自动检查、标题角落新版提示；各平台系统 HTTP；程序与 HD 包不下载不安装，只顺带下载最新的文本更新 |
| [问题报告](native/bug-report.md) | 设置「反馈」页：复制平台信息、一键导出 zip：系统与显卡、游戏设置、最近 3 次运行的日志；新的 `console.log` 记下 stdout／stderr；不带 ROM、存档和令牌，家目录写成 `~` |
| [Original 回退](native/native-original-fallback.md) | HD 资源缺失时的启动行为 |
| [世界地图 HD](native/native-worldmap-hd.md) | 对话世界地图高清资源 |
| [人物头像 HD](native/native-portraits-hd.md) | 全部头像的 2×2 拼图生成、逐格配准与抠图，模式 7 绘制的整张 768×768 替换（宿主经 Plume 绘制） |
| [场间背景 HD](native/native-backgrounds-hd.md) | インターミッション 8 张背景的亮／暗 HD、模式 4 分块绘制的整张替换 |
| [剧情世界地图 HD](native/native-worldmap-regions-hd.md) | 剧情世界地图的全部地球区域与宇宙：按第一话欧洲画风分窗口重绘、陆海分布自动检查、星空整张绘制 |
| [标题画面与剧情文字图](native/native-title-and-story-images.md) | 标题 Logo 与火焰的整帧高清替换（去接缝）；标题菜单、章节标题卡、开场序章与结局页按阅读语言原生绘制，保留原版缩放旋转翻面；场景精灵绘制器、句柄表与标题卡状态机 |
| [标题菜单画面](native/native-title-menus.md) | 环形菜单之后的 ロード、オプション、サウンドセレクト、カラオケモード 原生接管，原版/新版切换；コンティニュー 没有画面，两个隐藏列表不可达；标题 overlay 主状态表与解锁条件 |
| [原版界面文字](native/native-ui-text.md) | 战术地图、战斗等原版界面的标签、数字与正文窗口按阅读语言原生重画（文字引擎池与显示列表核对、数字移进译句、先压窄后缩字）；战斗 HUD 徽章、能力横幅与边框高清化 |
| [移动选格：按住 R 跳到最远格](native/move-jump.md) | 现代机战式操作：选移动目的地时按住 R 高亮最远格、方向键在其间跳；状态 0xC 选格 `801CBB04`、范围绘制 `801E4760`、输入字与镜头的静态分析 |
| [Library（图鉴）](native/library.md) | 标题画面 MOD 旁的机体／人物资料页：运行时从 ROM 读数值、武器、成长、精神与技能等级；收录与去重规则、操作、代码位置 |
| [剧情短跳过](native/script-skip.md) | 现代机战式 R + START：宿主在一帧内连续执行事件脚本，对白不显示、等待与演出当帧完成，停在选择肢、出击选择、切往战场或脚本结束；脚本轮询契约、各指令的完成办法、与逐句读完的状态逐字节对照 |
| [战斗演出中途退出](native/battle-animation-skip.md) | 进战斗后按 X 中止演出回地图：演出状态机 `D_80250000` 与收尾状态 21、原版 Z+START 是标题路线不能用；伤害其实由地图状态 0x4B 链的子状态 2（`801FBBD4`）计算，开动画时整条链被跳过；两个 overlay 地址重叠与未完成部分 |
| [L2 / R2 切换敌方机体](native/enemy-cycle.md) | 现代机战式操作：地图空闲时用手柄扳机遍历敌方与第三方机体；空闲状态 `801C8B04` 里原版 L/R 切换我方的静态分析与接管方式 |
| [地图机体图标按阵营朝向与阴影](native/unit-icon-facing.md) | 我方朝左、敌方朝右、第三方看友军位（名册 `+0xB & 0x20`）；`801E2734` 的 texrect 在 `srw64_render_node` 里镜像，原版与 HD 都生效；朝向表 `content/art/unit-icon-facing.json`；地面单位用自身剪影压扁做 45% 阴影（显示列表里插同一张贴图），空中椭圆 70% 上移、HD 下程序画柔边；去掉阵营描边 |
| [游戏速度](native/game-speed.md) | 原速／2／3／4 倍速，设置项与一键依次切换（Tab／R4／安卓左上角速度键）：每个 VI 按场景改写帧间隔 `D_8010F0C8`，战斗演出、剧情、敌方回合加速，我方菜单与场间原速；3、4 倍速靠 120 Hz 调度 |
| [改键](native/controls-remapping.md) | 设置窗口「操作」页：Steam Deck 按键图写着每个键的作用，按功能改键（键盘与手柄各一套，按下即绑定），手柄默认按功能重排，`input.json`；提示与原生页面跟随绑定 |
| [模型替换](native/native-model-replacement.md) | 5600 原生 HD 标记（保留原版棱角的倒角金色八面体）与 Original/HD 切换 |
| [世界地图过场模型 HD](native/native-ship-model.md) | 世界地图模型表、`3D72` 载具与场景地标、15 个舰船／地标按设定重建、平滑航迹与实机对照 |
| [退出生命周期](native/native-window-close.md) | 关窗崩潰修复、线程回收与退出验收边界 |
| [内容架构第一批实现](native/native-content-foundation.md) | 语言、图片、5600 模型配置及扩展方式 |
| [三项底座验证](native/native-foundations-verification.md) | 语言设置与覆盖报告、保存集合原型、冷启动及随机状态差异 |

## 关卡脚本（script/）

| 文档 | 内容 |
| --- | --- |
| [关卡脚本完整解析](script/stage-script-exploration.md) | 事件脚本的完整指令、条件块、主角段落、说话人、触发类型、路线流向和出击记录 |
| [剩余指令语义确认](script/script-semantics-confirmation.md) | 尚待确认的指令效果、静音跟踪与单参数实验安排 |
| [静音脚本运行观察](script/script-runtime-observation.md) | 第一话实际执行的 123 条指令、地图转换和部署 |
| [3D3C 静音运行观察](script/script-3d3c-runtime.md)、[3D3C 单参数实验](script/script-3d3c-experiment.md) | 男性超级系开场的单位移动证据与目标位置对照 |
| [脚本注入调试](script/script-debug-injection.md) | 在运行中的游戏里执行自定义脚本验证指令效果 |
| [迷你关卡](script/mini-stage.md) | 用自制关卡替换一话来验证指令与关卡流程 |
| [剧情审阅站](script/story-reader.md) | 连续阅读剧情、全文搜索、逐句定位、主角路线 |
| [原创人物档案](script/original-characters.md) | 13 个原创人物的故事线、性格、关系、说话方式与声音设计建议；阿尔＝伊＝奎斯的名字与机体；读剧情文件时的段落标记与通用说话人 |

## 原始数据（data/）

| 文档 | 内容 |
| --- | --- |
| [原始数据目录](data/original-data-catalog.md) | 文本／资源／机体／驾驶员／场景地图提取、整合档案、特殊能力与技能持有者、引用链 |
| [原版图片与武器标记](data/original-images.md) | 人物头像、机体地图图标、战场底图及武器属性标记 |
| [战斗图像](data/battle-graphics.md) | 机体战斗图、动画零件、特效、cut-in 的资源分布、绑定表、场景格式与整理导出 |
| [战斗 cut-in 总表](data/battle-cutins.md) | 55 个特写场景按招式列出：画的是什么、尺寸帧数、哪件武器怎样引用、没有引用的 9 项、做 HD 时的图集分组 |
| [战斗台词选择表](data/battle-quotes.md) | 哪句台词在什么时候说：声部号、通用台词段九个情境、条件台词表与原版读不到的台词；导出里的 `# 触发：` 注释由此而来 |
| [战斗动画与自定义机体](data/battle-animation.md) | 战斗动画脚本的处理逻辑，加入自定义机体与武器的可行性 |
| [战斗动画的收招与受击语音](data/battle-finishing-impacts.md) | 守方受击台词等命中或收招那一拍才开框：ROM 清点的收招行为、触发依据与 `battle_impact.hpp` |
| [战斗美术整理与 HD 重绘优先级](data/battle-art-review.md) | 2026-11-05 从 ROM 与当前 HD 包重新核对的战斗美术清单、审阅入口与重绘优先级 |
| [3D 资源分析](data/3d-model-replacement-analysis.md) | 原始 3D 资源与模型替换可行性 |
| [战术地图清单](data/tactical-maps.md) | 158 张战术地图逐张的尺寸、图集、初始场景与动态效果（水面等调色板循环、殖民地、3D34 换图） |
| [HD 资产盘点](data/hd-asset-inventory.md) | 全 ROM 逐资源分类与各类现状、战术地图水面等动态效果、每类的阿里云模型选择与费用粗估 |
| [模型查看器](data/native-model-viewer.md) | 本地模型资源浏览与 5600 验证 |
| [F3DEX2 指令与组合器](data/gbi-usage.md) | 本作显示列表用到的 F3DEX2/RDP 指令、组合器、RDP 模式与贴图格式，GL 解释器（Vita、Switch）要支持的范围 |
| [关卡数据（YAML）](data/stages/README.md) | 139 关的胜败条件、初期配置、增援与触发条件、掉落，每关一个文件；与官网关卡地图页同源，由 `web/scripts/export_stage_yaml.mjs` 生成 |

## 规划与历史实验（design/）

这些文档记录当时的配置和验收，不能替代当前 profile 的结果。

| 文档 | 内容 |
| --- | --- |
| [后续路线图](design/roadmap.md) | 已决定要做的功能与状态：改造现代操作（已完成）、60 帧（远期） |
| [内置 MOD 路线图](design/mod-roadmap.md) | 首发／后续范围、多语种、Original/HD、存档兼容与验收门槛 |
| [全文本地化规划](design/translation-plan.md) | 51,174 条文本、开场转写与原生 UI 的分类导出；词条表与机翻分工；中英全量初稿与 AI 审校结果、台词文件生成、阶段与待定事项 |
| [对白排版](design/dialogue-typesetting.md) | HarmonyOS 字体与许可、英文 0.85 倍字号、整条连排与原版翻页同步、名牌、行距自适应、翻页位置动态规划；翻页次数模拟数据 |
| [跨平台发布计划 / P0](design/cross-platform-release-plan.md) | 原生启动、独立存档、平台迁移顺序与发布验收；P0 历史记录 |
| [原生 ROM 首次导入 / P1](design/native-rom-importer.md) | 内嵌元数据、C++ 文本与头像导入、版本化缓存及 Python 对照测试 |
| [三平台移植计划](design/three-platform-port.md) | Windows／Linux（含 Steam Deck）／macOS 的后端与编译器选择、移植阻塞项审计、X0–X4 阶段与验收、构建步骤分工 |
| [安卓移植方案](design/android-port.md) | 调研：社区 N64Recomp 安卓移植先例、固定版本 RT64／plume／运行库的安卓缺口与 GPU 门槛、ROM 派生代码与侧载分发、宿主改动清单（构建、入口、生命周期与存档、触屏与手机界面）、A0–A4 阶段与待定事项 |
| [PS Vita 移植方案](design/psv-port.md) | 调研：Vita 只有 GLES2 级 GPU、RT64/plume 不可用，整条渲染路径要换成 vitaGL 上的 GL2 实现（Fast3D 解释器、宿主自绘层、对白合成器、RmlUi GL2）；运行库 32 位阻塞项与补丁、依赖与内存预算、社区 libultraship 系移植的实机经验、Mac 上的 Vita3K 与 VitaSDK 开发环境、V0–V4 阶段、风险与待定 |
| [Nintendo Switch 移植方案](design/switch-port.md) | 调研：自制系统没有 Vulkan（devkitPro 只有 Mesa 20.1 GL 4.3/GLES 3.2 与 deko3d），RT64/plume 不可用，`vita` 分支的 GL 路径与 `srw64-gl-host` 几乎原样复用；libnx 上的运行库缺口、应用/小程序模式内存与 HD 包的 GL 4.3 做法、N64Recomp 与 libultraship 系的 Switch 先例、模拟器冒烟与 Erista＋RCM＋离线 emuMMC 的实机环境、NRO 侧载、S0–S5 阶段、风险与待定 |
| [Windows 老机器：GL（ANGLE）回退渲染器](design/windows-gl-fallback.md) | RT64 用不了的 Windows 电脑改用 Switch 那套 GL 渲染器（ANGLE 走 D3D11）：同一个 exe 两种都编进去、启动时按显卡与显卡名单自动回退、回退时降画质与画质选项、CI 与发布包、云主机与无显卡实例的测试、Win7/8 要什么 |
| [手机触屏操作](design/touch-controls.md) | 按场景显示功能名按钮：MOBA 式左侧任意位置方向区、右下固定的确定／返回、各场景的按钮与识别依据、三语词条、实施顺序 |
| [触屏界面复盘（2026-10-10）](design/touch-ui-review-20261010.md) | 安卓对白回看入口消失的原因、各版按键布局的离线对照与复用返回键的方案 |
| [周目继承](design/new-game-plus.md) | 上周目完成的隐藏要素在原入队关之后补登记（33 项、不改变量）与历代记录；规则 `inherit-hidden`；为何不继承击坠数（已实现，Windows 实机过） |
| [周目继承：下一步](design/new-game-plus-next.md) | 设计目标与现实困境：变量跨路线共用、决定路线的三个变量、按人物号的身份冲突与 `3D59` 冲突关、现阶段能落地的组合与待定项（未实现） |
| [周目继承：33 项要素的事实总表](design/new-game-plus-elements.md) | 下一步方案需要的事实：每项要素在哪些路线能招、原入队关的话数与条件 |
| [本关情报页](design/stage-info.md) | 游戏内查看当前关的隐藏要素与完成进度、敌人掉落零件与撤退；数据来源、按键、每关 metadata 与完成状态规则 |
| [快速读档与统一武器改造](design/quick-load-and-unified-weapons.md) | 地图上读手动中断存档（触屏键、本关情报页按钮、F9）、返回标题画面（系统菜单、场间菜单、地图空格菜单、F10、情报页按钮）与一台机体的武器统一改造：原版事实、方案与实机核对 |
| [宽屏画面](design/deck-16x10.md) | 以 Steam Deck 1280×800 为基准、随屏幕 4:3–16:9：RT64 按画面宽度渲染加扩展指令、宿主绘制层映射、两侧清黑、各场景做法、战术地图放宽的改动点、阶段、实机验收与未知项 |
| [战斗演出渲染机制](design/battle-animation-rendering.md) | 战斗演出怎样画出来：背景、3D 地面与模型、机体精灵、特效、cut-in 与遮框；HD 路线（机体姿势、烘焙光照城市、实时水面）与实机验收 |
| [光束特效](design/beam-effects.md) | 武器光束、锥形火焰、雷、蓄力、光剑的种类与例程，程序重画的四种画法，宿主字段 `margin`／`solid`／`steps`／`ahead` |
| [战斗 3D 背景彻底 HD 化](design/battle-background-hd.md) | 背景怎样选、现状差在哪、分场景的做法、引擎（查表识别、按需载入、场景着色器）与打包；港口城市样板 |
| [宽屏战斗演出的「展开」](design/battle-spread-unit-actors.md) | 宽屏下战斗演员向两侧展开的由来、提交、现在的问题与困难（技术正文在战斗演出渲染机制 §17） |
| [漩涡天空宽图](design/battle-vortex-wide.md) | 6107/6106 外扩试验（未采用）；最终改为宽屏下静止天空整张放大、上下裁切 |
| [剧情视频录制支持](design/video-capture.md) | 为剧情解析视频截图录像加的调试接口：直接进关写路线／剧情变量／上次选项、地图上就地换关与回标题、随时调出选项框、指定战斗台词、只录演出的鉴赏录像、按 VI 计时的 ffmpeg 录像；Win 实机结果与踩过的坑 |
| [战斗鉴赏](design/battle-viewer.md) | 标题上的 Battle Viewer：原版演示战斗（模式 0x1C、8009C2DC）直接播一场演出，选攻守双方机体与驾驶员、武器、反击、防御反应、伤害、击坠、背景与 BGM |
| [多存档栏与自动存档](design/save-slots-autosave.md) | 原版 SRAM 布局与校验、卡带文件与模拟器互通、扩展栏和自动存档改道原版 SRAM 传输、导入导出与格式识别、阶段与待核实项 |
| [60 帧研究](design/60fps.md) | 远期待办，只有静态研究。原版逻辑固定 30 帧的依据、RT64 显示插帧的机制与前提、各场景能否插值（矩阵类能、矩形类不能）、战术地图的两条做法、试验计划与未核实项 |
| [120 Hz 调度与 4 倍速](design/120hz-scheduler.md) | 默认开启（`SRW64_VI_RATE=60` 退回 60 Hz）。60 Hz 下 2 倍速是结构上限的依据、音频隔拍、宿主钩子审计、2x 换画面节拍与呈现降频、Mac／Windows／Seeker 实测 |
| [Steam Deck 键位与按键图标](design/steam-deck-controls.md) | 默认手柄模板下的全部键位、标题与场间的设置入口、设置界面分页改版、待定键位、自绘图标字体方案与验证计划 |
| [文本单独更新](design/text-updates.md) | 台词、数据文本与界面文字脱离程序更新：所有版本共用一份全量清单（短 hash、只下载变了的文件）、官网 `latest.json` 的 `text` 段、游戏下载校验后叠在随包文本与玩家覆盖之间、「关于」页与随包文本开关、各平台 |
| [振动设计方案](design/rumble.md) | 原版没有振动（振动包驱动没链接）；宿主直接用 SDL 振动，只在画面已有的冲击处短而轻地震，菜单与对白不震；触发点与各平台方案，仅方案、代码未动 |
| [PC 鼠标操作](design/mouse-controls.md) | Windows／Mac／Linux 上只用鼠标玩完整个游戏：按场景决定左右键、滚轮与指针的含义，地图跟随与边缘卷动、MAP 武器瞄准、对白与战斗演出，检查脚本与进度 |
| [成就](design/achievements.md)、[成就设计](design/achievements-design.md) | RecompLauncher 的成就体系：列表格式与内存规则、游戏内的判定与休闲模式条件、通知与启动器的通信；现行 42 条列表的取舍与此前的评审 |
| [分阶段计划](design/recomp-plan.md)、[实施记录](design/recomp-progress.md) | recomp 基础方案、早期进度与可重跑探针 |
| [同类项目比较](design/recomp-peer-comparison.md)、[原生增强规划](design/native-enhancements-plan.md) | 架构研究与增强方案 |
| [扩展架构方案](design/native-extensibility-architecture.md) | 内容分层与语义接口，暂缓的外部 MOD 扩展 |
| [自定义战役](design/custom-campaign.md) | 多关串联（借场景号、开局结局、存档附加文件）、新台词的虚拟记录、整张绘制的新地图（地形表、资源替换、原版降级版原型）与分阶段 |
| [MOD 包](design/mod-packages.md) | 包格式与依赖、包文件不解压直接读（§10.1）、外观／数值／规则／剧情分类、按键叠加、挑战奖励带回主线、存档记录、分发与投稿（§13：只读索引、GitHub Release 正本、网盘镜像、PR 投稿与校验） |
| [随机化](design/randomizer.md) | 开新游戏时选要打乱的项目（能力值、精神、技能）、种子怎么随存档走、数字怎么算、敌方随机的下一步 |
| [MOD 上架](design/mod-platforms.md) | Thunderstore、GameBanana 与 RecompLauncher 各自要求什么、我们的包能不能用、怎么上 |
| [语言包 MOD](design/mod-language-packs.md) | MOD 增加阅读语言或改现有语言：包格式、退回链与排版跟退回语言、宿主登记与重启生效、字体与按语言换图、韩文断行、测试记录 |
| [新机体、新武器用真正的新编号](design/new-unit-ids.md) | 按机体号、武器号读的表挪进宿主的虚拟窗口：读取点审计、名字记录、号码分配、存档校验；终极断空我已迁移 |
| [关卡编辑器](design/level-editor.md) | 改主线与追加剧本并成一套按关写的源格式（§3.1，编译器 `tools/mods/stage.py`）、自绘新地图（§4，`tools/mods/map_tool.py` 与 `map_mod.hpp`，顶替一张原版地图）、官网网页编辑器与试玩回路、场景号 143–255 的静态结论（先不做）、分步顺序 |
| [完整机体 MOD 规划](design/unit-mod-kit.md) | 一个包加入完整的新机体与驾驶员：机体数据、形态与合体、新人物、技能、台词与语音、动画编辑器、合体技、入队与周目、敌方使用、工具与分发的分期与待拍板事项 |
| [机体 MOD 网页工具](design/unit-mod-web-tool.md) | 官网一页添加人物、机体、武器并编辑武器动画：已定的形态与顺序、复用的现有工具、W1–W5 分期、本机游戏连接做预览 |
| [武器动画：现有格式与能做到的事](design/weapon-animation-survey.md) | W4 开工前的梳理：动画记录与相位、原版用法统计、常用行为积木、cut-in 与合体技等特殊演出、包能做与不能做、编辑器先做套路 |
| [终极断空我 MOD](design/final-dancouga-mod.md) | 新增机体的数据 MOD 示例：断空我与黑翼合体的条件、亚兰作第五名驾驶员、武器与演出、所需 HD 图 |
| [内置韩文](design/korean.md) | 第五种阅读语言：站在英文上的内置语言、字体、写死四种语言的地方、译文接入 |
| [繁体中文香港版](design/zh-hant-hk.md) | zh-Hant-HK：站在台版上的地区、设置页「地區」一行、照机战 Z 从简中派生港名/用语/字形 |
| [两个 MOD 的规划：原创人物名字、人物与机体数据](design/mod-names-art-data.md) | MOD 一改 64 原创八人与部队名（只显示时替换）、MOD 二改任何人物姓名头像与机体武器数值；两者已实现 |
| [音乐替换与战斗语音 MOD](design/audio-mods.md) | 替换任一首 BGM、按人物／机体改战斗曲、按战斗台词记录号放语音：原版放歌与选曲事实、包格式、有替换就停原版改放 OGG、风险与待定（未实现） |
| [HD 化规划](design/hd-pipeline-plan.md) | HD 各类的现状、四条接入路径（宿主整张绘制／RT64 哈希替换／原生模型／原生文字）、战术地图整张接管的实现与待做、制作工具 |
| [战术地图 HD 生成包](design/tactical-map-hd-kit.md) | 131 张战术地图的清单与动态元素、image_gen 生成包与变体包、殖民地 8 帧、地形面板伪 tile 与总览缩放、接入美术清单与自用包 |
| [台词润色规划](design/dialogue-polish-plan.md) | 按人物口吻做风格审校：人物设定卡、风格审校与跨页整条重读、试点与全量结果、精读与抽检进度 |
| [机体立绘 HD](design/unit-pose-hd.md) | 原生页面机体大图的规模、千问试做与本地 ESRGAN 定案、接入与按尺寸等级缩放；大铁人的立绘场景与展示规则（#20） |
| [机体标识 HD](design/unit-icon-hd.md) | 地图单位图标保留像素感的重画：MMPX→PixelPerfectV4→硬量化→MMPX 的 64² 色号图、RT64 哈希接入 |
| [AI 探索](design/hd-ai-exploration.md)、[基准比较](design/hd-ai-benchmark.md) | 美术高清化实验 |

## 验证层次

静态检查、组件测试、固定帧回放、原生游戏运行、模拟器运行和人工检查各有独立范围；“有截图”或“退出码为 0”不自动代表整条流程已验收。`tests/test_docs.py` 检查所有 Markdown 链接與文档中引用的仓库路径。
