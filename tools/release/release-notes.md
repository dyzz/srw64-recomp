An unofficial native port of **Super Robot Wars 64** with full English, Chinese and Korean translations. No ROM included: you need your own original Japanese ROM. 中文说明见下方。

> **HD pack {hd_version}** (optional; the Switch has a pack of its own, in the same release): **[Download {hd_name} ({hd_size})]({hd_download})**. {hd_status_en} How to install it and where its images come from: [the HD {hd_version} release]({hd_url}).

## Downloads

| File | Size | What it is |
| --- | --- | --- |
{package_rows_en}
| [`{hd_name}`]({hd_download}) | {hd_size} | Optional HD images (HD {hd_version}) for macOS, Windows, Linux and Android. |
{switch_hd_row_en}

## What's new in 0.5.6

- **Game:** Install over any 0.5 version. Saves, settings and installed MODs stay.
- **HD 1.6 (manual desktop update):** Quit the game, rename the old `hd` folder to `hd-old`, then extract the new pack. **Do not merge folders.** Even “Replace all files” can leave old files that cause crashes when a battle starts.

### Battles in HD 1.6

- **All of the battles' 3D backgrounds are new**: cities, harbours, bases, forests, deserts, snow, the sea, the Moon, space and the interiors, composed as in the original. The same place has its own colours by day, at dusk and at night.
- **Every battle sky was redrawn** to go with them.
- **Every weapon beam was redrawn**, with a brighter core, fine strands of energy and a soft glow. So were the breast fire and other cones of light, lightning, charging light and beam sabers.
- **The big explosion of a unit shot down was remade**, about as large as the original's, and it lights the ground.
- On a wide screen, beams and lightning that crossed the original's screen reach the picture's edges.
- The pre-battle page starts reading both sides' backgrounds, so they are there when the battle begins.
- With HD 1.5 left in place the game runs, but shows the earlier backgrounds, beams and explosions.

### The story's world map

- **The ships and landmarks were remodelled** after the designs of their series. The light on them is softer, and over the Earth a ship throws a shadow.
- On phones whose GPU cannot smooth the 3D picture, the ships' edges are smooth too.

### A randomizer for new games

- With the **Randomizer** MOD on, a new game has one more page after the review: choose which of the pilots' **stats**, **spirits** and **skills** to shuffle, each on its own, and roll the die.
- Stats keep their total. Skills are dealt out again among the pilots; Newtype, Enhanced and Holy Warrior, which some weapons need, can be kept.
- It changes the characters who have spirits, mostly those who can join. Other enemies stay as they are.
- The result is kept in the saves. Games already started do not change, and a randomized game counts as Casual for achievements.

### Text

- **Chinese and English were polished throughout**: a repeated line now has one translation, wrong pronouns are corrected, and lines whose sense had shifted were checked against the Japanese again. 0.5.3 and later already received these as a text update.
- **Japanese uses a Japanese font**: kanji no longer appear in their Chinese forms.
- **Japanese story lines fill the text box**; the original's line breaks no longer leave a character or two alone on a line.

### Fixes

- With a language MOD based on Japanese chosen, names from other MODs show, such as 「ファイナルダンクーガ」.
- Text in Cyrillic, Greek and accented Latin letters is no longer drawn too small in the intermission menu and the unit and pilot pages.
- Long names in the intermission menu shrink one by one instead of making the whole menu small. English gains the most.
- Long labels of a language MOD stay inside their cells in the settings, the pilot page and the weapon and status windows.
- HD pictures that have not been shown for a while are freed, so long sessions use less memory.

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
- The fonts are HarmonyOS Sans and, for Japanese, a subset of Noto Sans JP; their licenses come with the app.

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

### 本版更新（0.5.6）

- **主程序**可直接覆盖安装到任意 0.5 版本。存档、设置和已装的 MOD 都会保留。
- **HD 1.6（电脑手动更新）**：退出游戏，把旧的 `hd` 文件夹改名为 `hd-old`，再解压新版。**请勿合并文件夹。** 即使选择「替换所有文件」，旧文件也可能残留，导致进入战斗时闪退。

#### 战斗画面（HD 1.6）

- **战斗的 3D 背景全部重做**：城市、港口、基地、森林、沙漠、雪地、海面、月面、宇宙和各种室内，构图照原版。同一个地方在白天、黄昏和夜里各有自己的配色。
- **战斗天空全部重画**，和新的背景配套。
- **武器光束全部重画**：光芯更亮，带细密的能量丝和一圈柔光。胸部火焰一类的锥形光束、雷、蓄力的光和光剑也一起重画了。
- **机体被击坠时的大爆炸重做**，范围和原版接近，爆炸的光会照亮地面。
- 宽屏下，原版里横贯屏幕的光束和雷能到达画面两边。
- 战前确认页会提前读取双方的背景，进入战斗时背景已经就绪。
- HD 1.5 留在原处时游戏照常运行，但显示的是以前的背景、光束和爆炸。

#### 剧情世界地图

- **舰船和地标的模型重做**，外形按各作品的设定。光照更柔和，在地球上航行的舰船有影子。
- 部分手机的显卡不支持 3D 画面的抗锯齿，舰船的边缘现在也是平滑的。

#### 新游戏随机化

- 启用**「随机化」MOD** 后，新游戏在确认主角之后多一页：选择打乱机师的**能力值**、**精神**和**技能**，各自可选，然后掷骰子。
- 能力值的总和不变。技能在机师之间重新分配；新人类、强化人、圣战士是部分武器的使用条件，可以选择保留。
- 会变的是有精神的人物，主要是能加入的人，其他敌人不变。
- 结果随存档保存。对已经开始的进度不起作用；随机化的一局在成就里记为休闲模式。

#### 文字

- **中文和英文全面润色**：重复出现的台词统一了译法，改正了用错的人称，意思有偏差的句子对照日文重新核对过。这些已经以文本更新的方式发给了 0.5.3 及之后的版本。
- **日文换用日文字体**，汉字不再显示成中文字形。
- **日文剧情对白排满文本框**，不再因为原版的换行让一行只剩一两个字。

#### 修正

- 选了以日文为基础的语言 MOD 时，其他 MOD 改的名字能正常显示，比如「ファイナルダンクーガ」。
- 西里尔字母、希腊字母和带重音的拉丁字母，在场间菜单、机体页和机师页里不再显示得过小。
- 场间菜单里名字太长的那一项单独缩小，不再让整个菜单的字都变小，英文最明显。
- 语言 MOD 的长文字不再挤出格子，包括设置页签、机师页、武器窗和机体状态窗。
- 一段时间没有显示的 HD 图会释放，长时间游玩占用的内存更少。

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
- 字体使用 HarmonyOS Sans，日文使用 Noto Sans JP 的子集，许可全文随应用附带。

## Checksums / 校验

```
{checksums}
```

Built from / 构建自提交 `{commit}`.
