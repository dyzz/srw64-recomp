An unofficial native port of **Super Robot Wars 64** with full English, Chinese and Korean translations. No ROM included: you need your own original Japanese ROM. 中文说明见下方。

> **HD pack {hd_version}** (optional; the Switch has a pack of its own, in the same release): **[Download {hd_name} ({hd_size})]({hd_download})**. {hd_status_en} How to install it and where its images come from: [the HD {hd_version} release]({hd_url}).

## Downloads

| File | Size | What it is |
| --- | --- | --- |
{package_rows_en}
| [`{hd_name}`]({hd_download}) | {hd_size} | Optional HD images (HD {hd_version}) for macOS, Windows, Linux and Android. |
{switch_hd_row_en}

## What's new in 0.5.5.1

A fix release for every platform. **From 0.5.5, install over it**; the HD pack stays 1.5, with nothing to replace.

- **Android: the music no longer stutters on some devices.** Where Android gives the game no low-latency audio (seen on the AYN Thor), 0.5.5 broke up all sound from the title screen on. The game now uses larger audio buffers and enlarges them again on a device that still cannot keep up. Elsewhere, sound effects come about 10 ms later than in 0.5.5, still sooner than in 0.5.4.1.
- **Switch: more of the HD pack is used**: the window frames, BANPRESTO, GAME OVER and Sandrock Custom's firing pose are now HD, and the MOD manager's art page no longer says that the pack is missing.
- **Achievements in RecompLauncher**: No One Left Behind, Endless Waltz, Ugly Duckling and Operation Meteor are now checked by the game itself, as their rules were too long for the launcher.

## What's new in 0.5.5

**Install over 0.5.4 or 0.5.4.1** and **replace the whole `hd` folder with HD 1.5**. Saves, settings and installed MODs stay.

### Play with the mouse

On Windows, macOS and Linux the whole game can now be played with the mouse.

- **On the map** the cursor follows the pointer, and pushing the pointer to the picture's edge scrolls the map. A left click confirms; a right click goes back. A right click on a unit shows its information.
- **In menus and lists** the row under the pointer is highlighted and a click chooses it. The wheel moves through the options.
- **On the map the wheel** jumps to the next unit that has not acted.
- **MAP weapons** aim at the square you point at, and the squares the weapon will hit are shown while you aim. The keys show them too.
- **In dialogue** a click turns the page and the wheel opens the history.
- **In a battle animation** a right click ends it.
- Moving, attacking, repair and resupply, sortie selection, story choices and saving all work with the mouse.
- Settings → Input → Mouse on Game Screens turns it off.

### Esc cancels

- **Esc now goes back**, like B: it closes a menu, takes back a move, leaves the weapon list. Before, it closed the game at once.
- With nothing to go back from, Esc asks whether to quit, with Cancel selected.

### Pause

- **P pauses the game**: the picture and the music stop. The key can be changed, and Tools → Pause does the same.
- **START pauses a battle animation**, in a stage and in the Battle Viewer.

### Achievements

- **42 achievements (540 points), a leaderboard and rich presence** when the game is started from RecompLauncher: story stages and routes, hidden recruits, upgrades, and feats in battle such as a combination attack, five kills with one MAP weapon and a single blow of 65,535.
- Started any other way, nothing changes.
- **A run counts as Casual** with a cheat or a difficulty rule turned on, with hidden recruits carried over from an earlier playthrough, or with a MOD that changes numbers, units or the story. MODs with only pictures, music, voices or text do not count.
- The achievement list is in English for now.

### Traditional Chinese for Hong Kong

- With Traditional Chinese chosen, **Settings → General → Region** switches between Taiwan and Hong Kong.
- The Hong Kong text uses Hong Kong's characters and words, and the names its broadcasts and releases used: 渣古Ⅱ, 自護號, 鐵甲萬能俠.
- A system set to Hong Kong or Macau starts in it.

### A new rule: EW machines keep their TV weapons

- In the original, a Gundam that becomes its Endless Waltz version loses some of its TV weapons, such as Altron's long beam and Sandrock Custom's ranged weapons.
- With the new difficulty rule **"EW keeps weapons"** turned on (it is off by default), they stay, with their upgrade levels.
- With the "upgrade limit break" rule, a machine already upgraded past its original limit now changes to its Endless Waltz version as it should.

### Picture

- **Older PCs and the Switch: HD units are no longer covered by the scenery.** On GPUs that use the compatible renderer (Intel before the 6th generation, older NVIDIA and AMD cards) and on the Switch, with HD images:
  - the night shore's embankment no longer cuts a unit in half;
  - water no longer covers the legs of a unit standing in the sea, harbour and snow backdrops;
  - God Gundam's red halo is behind the unit again, and a dodged attack no longer passes in front of it;
  - the colonies are back on the HD space maps;
  - on Windows the world map shows its HD ships, marker and translated name plates.
- **Wide screens**: a muzzle flash stays on the gun, and a beam reaches the picture's edge.
- The original confirmation screen no longer flashes as the pre-battle page opens.
- A combination attack's partners line no longer stays on screen after the weapon list closes.
- **Start in Full Screen** in Settings → General, on Windows, macOS and Linux.
- **Speeding the game up is smoother**: on some devices 2x ran no faster than normal speed with the frame rate set to 60 or to follow the display.

### HD 1.5

- **The later scenes of nine attacks are in HD**; they showed the original pictures before: Ishinryu Akatsuki's helicopters over the target, the Dragon Claw's reaching claw, the Dual Fist's punches, the Slash Nail, the thrown beam sabers of Wing Zero Custom, Cobra Gundam, the Neue Ziel and the GP03, and Zambot 3's punch when the Space Combination Attack shoots down.
- Every other battle picture that can appear has its HD version too.
- **Sandrock Custom's Beam Machine Gun firing pose** is a new picture, for the "EW keeps weapons" rule.
- With HD 1.4 left in place the game shows no error, but none of these pictures.
- **An HD pack with files missing no longer closes the game** before the title. The missing pictures show the original instead, and the title screen and Settings → About say how many are missing: unzip the pack again and replace the whole `hd` folder.

### Text

- **Simplified Chinese reads more naturally in places**: musings no longer come out as questions, drawn-out shouts are written as Chinese shouts, and the interface uses one word for each thing. Traditional Chinese for Taiwan follows. 0.5.3 and later already received these as a text update.
- **English chapter cards** use a new brush face that is easier to read.
- Domon's 明鏡止水 skill and the terrain window's Plains are translated; in English the skill is Meikyou-Shisui.
- Translated text no longer touches the line of its frame.
- The stage information page names the Black Tri-Stars' Gaia correctly in Japanese and Traditional Chinese.

### MOD packages

- **A voiced battle quote no longer freezes the picture**: each page of the quote waits for its own part of the voice, and the background keeps moving meanwhile.
- **MODs can change the SP cost of spirit commands**, and **a new unit's crew can be the MOD's own new characters**. A package that does either needs 0.5.5.
- A MOD unit's long name is centred in its frame, a pose too large for the map's unit page is drawn smaller there, and a new pose no longer shows a cut-off thruster flame.
- A MOD's own beams and backdrops spread across a wide screen as the original's do.
- On the website, the makers edit names in all six languages, and the number maker can change spirit costs and original units' move types.

### Android

- **Sound effects follow a press about 60 ms sooner.**
- Opened from RecompLauncher, the game leaves updates to the launcher.
- A graphics compatibility setting that an older version turned on no longer stays on after an update.

Earlier changes are on the [website blog](https://srw64.dreamquest.club/en/blog/).

## Feature preview

0.5 is still a feature preview: the whole game is playable, but it is still rough.

- **The translations are not final.** English and Chinese are mostly machine-translated with one polishing pass and consistent names, and have not been hand-edited line by line yet.
- **Expect plenty of bugs.** The new screens, the translated layout, HD and widescreen can all go wrong; keep a spare save slot.
- **Testing beyond macOS is limited** to a few devices.

Please report problems on [GitHub Issues](https://github.com/dyzz/srw64-recomp/issues), with the platform info and problem report from Options → Report, and suggest text corrections on the [website](https://srw64.dreamquest.club/en/story/)'s Story and Library pages. Full feature list: [the 0.4.0 release notes](https://srw64.dreamquest.club/en/blog/v0-4-0/).

## Notes

- This is an unofficial fan work, unrelated to Bandai Namco, BANPRESTO or the rights holders of the series. The original characters, art and trademarks belong to their owners.
- The macOS app is signed locally and not notarized: if it is blocked the first time, allow it under System Settings → Privacy & Security.
- Z+START in battle is the original game's soft reset: it returns to the title, and unsaved progress is lost.
- The font is HarmonyOS Sans; its license comes with the app.

---

## 中文

非官方的《超级机器人大战64》原生移植，附全游戏中文、英文与韩文翻译。不含 ROM：需要自备日版原版 ROM。

> **HD 包 {hd_version}**（可选；Switch 用单独的一份，在同一个发布页）：**[下载 {hd_name}（{hd_size}）]({hd_download})**。{hd_status}安装方法和图片来源见 [HD {hd_version} 发布页]({hd_url})。以后 HD 包出新版本时，游戏的更新检查会提示。

### 下载

| 文件 | 大小 | 内容 |
| --- | --- | --- |
{package_rows}
| [`{hd_name}`]({hd_download}) | {hd_size} | 可选的 HD 图片包（HD {hd_version}），macOS、Windows、Linux、安卓通用。 |
{switch_hd_row}

### 0.5.5.1 更新

全平台的修正版。**从 0.5.5 升级直接覆盖安装**；HD 包仍是 1.5，不用换。

- **安卓：修正部分设备上音乐严重卡顿。** 系统不给低延迟音频的设备上（已知有 AYN Thor），0.5.5 从标题画面起所有声音都断断续续。现在音频缓冲改大了，设备仍跟不上时会自动再加大。其他设备上按键音比 0.5.5 晚约 10 毫秒，仍比 0.5.4.1 快。
- **Switch：更多画面用上 HD 包**：窗口边框、BANPRESTO、GAME OVER 和 沙漠特装型的射击姿势现在是高清图，MOD 管理的美术页也不再误报没装 HD 包。
- **RecompLauncher 的成就**：No One Left Behind、Endless Waltz、Ugly Duckling、Operation Meteor 这四个改由游戏自己判断，它们的规则太长，启动器放不下。

### 本版更新（0.5.5）

**从 0.5.4 或 0.5.4.1 直接覆盖安装**，**HD 包要整个换成 1.5**（替换整个 `hd` 文件夹）。存档、设置和已装的 MOD 都会保留。

#### 可以用鼠标玩了

Windows、macOS、Linux 上，现在只用鼠标就能玩完整个游戏。

- **地图上**光标跟随指针，指针推到画面边缘时卷动地图。左键确定，右键返回；右键点在单位上是看它的情报。
- **菜单和列表里**指到哪行高亮哪行，点哪行选哪行，滚轮切换选项。
- **在地图上滚动滚轮**，跳到下一个还没行动的单位。
- **MAP 武器**瞄准你指的那一格，瞄准时会显示这一下能打到哪些格子；用按键瞄准时也一样显示。
- **对白里**点一下翻页，滚轮打开对白记录。
- **战斗演出中**点右键直接结束演出。
- 移动、攻击、修理补给、出击选择、剧情中的选项和存档都能用鼠标完成。
- 「设置 → 操作 → 鼠标操作」可以关掉。

#### Esc 变成取消键

- **按 Esc 就是返回**，和 B 一样：关菜单、取消移动、退出武器列表。以前按 Esc 会直接关掉游戏。
- 没有东西可返回时，Esc 会先问是否退出，默认选在「取消」上。

#### 暂停

- **按 P 暂停游戏**：画面和音乐一起停住。这个键可以改，「工具 → 暂停」也一样。
- **战斗动画中按 START 暂停**，关卡里和战斗查看器里都可以。

#### 成就

- 从 RecompLauncher 启动游戏时，有 **42 个成就（共 540 分）、排行榜和状态显示**：剧情关卡与路线、隐藏同伴、改造，以及战斗里的表现，比如打出合体技、一发 MAP 武器击坠五机、单发打出 65,535 伤害。
- 用别的方式启动时没有任何变化。
- **以下情况这一局记为休闲模式**：开了金手指或难度规则，继承了上一周目的隐藏同伴，或启用了改数值、机体、剧情的 MOD。只带图片、音乐、语音、文字的 MOD 不算。
- 成就列表目前只有英文。

#### 香港繁体中文

- 选了繁体中文之后，**「设置 → 通用 → 地区」**可以在台湾和香港之间切换。
- 香港版用香港的用字和用语，译名取香港播映和发行时的叫法：渣古Ⅱ、自護號、鐵甲萬能俠。
- 系统设为香港或澳门时，首次启动自动选它。

#### 新规则：EW 机体保留 TV 版武器

- 原版里，高达换成 EW 版之后会丢掉一部分 TV 版的武器，比如双头龙的长光束、沙漠特装型的远程武器。
- 打开新的难度规则**「EW 保留武器」**（默认关）后，这些武器会留下来，改造段数也带过去。
- 开了「改造上限突破」时，已经改过原版上限的机体现在能正常换成 EW 版。

#### 画面

- **较老的电脑和 Switch：HD 机体不再被景物盖住。** 用兼容渲染的显卡（第 6 代之前的 Intel 核显、较老的 NVIDIA 和 AMD 显卡）和 Switch 上，开着 HD 时：
  - 夜间岸边的岸堤不再把机体拦腰挡住；
  - 海面、港口、雪地等背景的水面不再盖住站在水里的腿；
  - 神高达的红色光环回到机体后面，被闪避的攻击不再从机体前面穿过；
  - HD 宇宙地图上的殖民地回来了；
  - Windows 上，世界地图显示 HD 的舰船、标记和翻译后的地名牌。
- **宽屏**：枪口的闪光留在枪上，光束能打到画面边缘。
- 打开战前确认页时，原版的确认画面不再闪一下。
- 关掉武器列表后，合体技的搭档提示不再留在画面上。
- **「启动时全屏」**：在「设置 → 通用」里，Windows、macOS、Linux 可用。
- **加速更顺**：帧率设成 60 或跟随显示器时，部分设备上 2 倍速和原速一样快，现在正常了。

#### HD 1.5

- **九招武器演出的后半段换成 HD**，这些画面以前显示的是原图：维新龙·晓飞到敌人上方的直升机，龙爪伸出的爪，双重铁拳的飞拳，斩裂爪，飞翼零式特装型、眼镜蛇高达、诺耶·吉尔和 GP03 飞出的光束剑，以及赞波特3 宇宙组合攻击击坠时的出拳。
- 其余可能出场的战斗画面也都有了 HD 版。
- **沙漠特装型的光束机枪射击姿势**是新画的图，给「EW 保留武器」规则用。
- HD 1.4 留在原处时游戏不会报错，但这些图都不会显示。
- **HD 包缺文件时游戏不再在标题前闪退**。缺的图显示原版画面，标题画面和「设置 › 关于」会告诉你缺了几张：重新解压 zip，并替换整个 `hd` 文件夹。

#### 文字

- **简体中文有些地方读起来更自然**：自言自语不再译成问句，拖长的喊声改成中文的喊法，界面里同一样东西只用一个词。台湾繁体中文随之更新。这些已经以文本更新的方式发给了 0.5.3 及之后的版本。
- **英文章节标题**换了更好认的毛笔字体。
- 多蒙的技能「明镜止水」和地形窗口里的「平原」有了译文。
- 译文不再压到窗口的框线上。
- 本关情报页里，黑色三连星的盖亚在日文和繁体中文下名字写对了。

#### MOD 包

- **配了语音的战斗台词不再让画面停住**：每一页文字等它对应的那段语音，等的时候背景照常在动。
- **MOD 可以改精神指令的 SP 消耗**，**新机体的乘员可以是 MOD 自己的新人物**。用到这两项的包要 0.5.5。
- MOD 机体较长的名字在框里居中；太大的立绘在地图的机体页里缩小显示；新立绘不再露出被切平的推进器火焰。
- MOD 自己的光束和背景在宽屏上和原版一样铺开。
- 官网的制作器可以编辑全部六种语言的名字，数值制作器可以改精神消耗和原版机体的移动类型。

#### 安卓

- **按键音比以前早约 60 毫秒。**
- 从 RecompLauncher 打开时，更新交给启动器。
- 旧版本打开的图形兼容设置，升级后不再一直开着。

更早版本的更新见[官网博客](https://srw64.dreamquest.club/zh/blog/)。

### 功能预览

0.5 仍是功能预览：从头玩到尾的主要功能都已具备，但还很粗糙。

- **翻译尚未精翻。** 中英文以机器翻译为主，经过一轮去直译腔的润色、专名统一，还没有逐句人工校对，语气、用词和误译都会有不少问题。
- **bug 应该会很多。** 新加的界面、翻译排版、HD 画面和宽屏都可能出错，请多留一个存档栏。
- **各平台测试还不充分。** macOS 测得最多；Steam Deck、Windows、Linux 和 Android 只在少数设备上试过。

程序问题欢迎到 [GitHub Issues](https://github.com/dyzz/srw64-recomp/issues) 反馈：游戏里「选项 → 反馈」可以复制平台信息、导出问题报告，按表单填写并附上；文本意见请在[官网](https://srw64.dreamquest.club/zh/story/)的剧情和图鉴页面上直接提交。功能一览见[官网的版本说明](https://srw64.dreamquest.club/zh/blog/v0-4-0/)。

### 说明

- 这是非官方的粉丝作品，与万代南梦宫、万普（BANPRESTO）及各作品的版权方无关。原作角色、美术与商标的权利归各自的权利人所有。
- macOS 应用只有本地签名，没有经过 Apple 公证。第一次打开被拦下时，到“系统设置 → 隐私与安全性”里点“仍要打开”。
- 战斗中按 Z+START 是原版的软复位，会回到标题画面，未存档的进度会丢失。
- 字体使用 HarmonyOS Sans，许可全文随应用附带。

## Checksums / 校验

```
{checksums}
```

Built from / 构建自提交 `{commit}`.
