Marchwind64 的可选 HD 图片包，版本 HD {hd_version}，macOS、Windows、Linux、安卓通用（Switch 用下表里单独的一份），配 Marchwind64 {version} 或更新的应用使用。HD 包有自己的版本号，内容变了才发新版；有新版时游戏的更新检查会提示。

| 文件 | 大小 |
| --- | --- |
| `{hd_zip}` | {hd_size} |
{switch_rows}
## 本版更新（HD {hd_version}）

### 战斗

- **九招武器演出的后半段换成 HD**（52 帧）。这些画面以前一直显示原图：维新龙·晓「战斗员通用直升机」飞到敌人上方的直升机和导弹，龙爪伸出的爪，双重铁拳十个方向的飞拳，斩裂爪，飞翼零式特装型、眼镜蛇高达、诺耶·吉尔和 GP03 飞出的光束剑，以及赞波特3 宇宙组合攻击击坠时的出拳。
- **其余可能出场的战斗画面全部补上**（273 帧）：螺旋粉碎飞拳、回旋镖、三叉戟、有线钩爪臂、盖塔光束等招式的后半段和几种换色。补完后战斗里没有还缺 HD 的画面。
- **沙漠特装型的光束机枪射击姿势**（新图）：打开难度规则「EW 保留武器」后，特装型开火时换成手臂伸直握枪的姿势。这个姿势只有 HD 画面有，原版画面照 TV 版播。

没变的：人物头像、机体立绘、地图机体图标、场间背景与战斗天空、剧情世界地图和战术地图的底图。

**HD {hd_version} 要配 Marchwind64 {version} 或更新的版本**：新的射击姿势和「EW 保留武器」规则是 {version} 才有的。

## 安装 HD 包

1. 解压 `{hd_zip}`，得到 `hd` 文件夹。
2. 放进用户目录：
   - macOS：`~/Library/Application Support/SRW64Recomp/hd`
   - Linux／Steam Deck：`~/.local/share/srw64-recomp/hd`
   - Windows：`%LOCALAPPDATA%\SRW64Recomp\hd`

   也可以放在游戏所在的文件夹里，和 `Marchwind64.app`、`marchwind64.sh` 或 `Marchwind64.exe` 放在一起；两处都有时用用户目录里的。macOS 上放在应用旁边时，应用要先在访达里移动过一次（比如拖进「应用程序」），否则系统从别处运行一份副本，看不到旁边的 `hd`。
3. 打开应用即为 HD。F6 或设置窗口里的“图片”可以随时切回原版。

Android 不用手动解压：长按应用图标选「导入 HD 包」，或用 Marchwind64 打开下载的 zip。

更新时整个替换旧的 `hd` 文件夹。

Nintendo Switch 用 `{switch_hd_zip}`（贴图已转成主机显卡直接读取的格式，桌面版的包在 Switch 上不能用）：解压到 SD 卡根目录，得到 `/switch/Marchwind64/hd/`，下次启动即为 HD。

## 图片来源

HD 包里的头像、场间背景、宇宙物件和标题图，由阿里云百炼的通义千问图像模型（qwen-image-3.0 / qwen-image-3.0-pro）以原版画面为参考生成，场间背景扩展到 16:9 时两侧由通义万相（wanx2.1-imageedit）补画；剧情世界地图和战术地图的底图、地图上的机体图标，部分战斗 cut-in 与战斗中的机体额外图，部分机体立绘的整张重画，以及机体立绘和头像的局部修补，由 OpenAI 的图像模型（通过 Codex 的 image_gen）以原版画面为参考绘制；都属于 AI 生成内容。机体立绘、战斗 cut-in 与道具、战斗特效（武器、命中、防御、击坠爆炸、地图上的合体与变形动画、必杀技毛笔字）与必杀技背后的滚动背景、战斗地面贴图与战斗天空用本地放大模型（4x-UltraSharpV2、4x-PixelPerfectV4）从原版像素图放大重绘，其余机体额外图由 HD 立绘推导，战术地图的色号图由原版地图像素放大而来，这几类图由原版画面衍生。光束的内部和着地阴影由程序按原版形状绘制，边框由代码绘制；舰船、地标与地点标记是自制模型。BANPRESTO 标志、GAME OVER 和窗口边框由游戏运行时从原版画面算出，不在包里。

这是非官方的粉丝作品，原作角色、美术与商标的权利归各自的权利人所有。

## English

### What's new in HD {hd_version}

- **The later scenes of nine attacks are in HD** (52 frames); they always showed the original pictures before: Ishinryu Akatsuki's Trooper Utility Heli over the target with its missiles, the Dragon Claw's reaching claw, the Dual Fist's punches in ten directions, the Slash Nail, the thrown beam sabers of Wing Zero Custom, Cobra Gundam, the Neue Ziel and the GP03, and Zambot 3's punch when the Space Combination Attack shoots down.
- **Every other battle picture that can appear is covered** (273 frames): the later scenes and recolourings of more attacks. No battle picture is left without HD.
- **Sandrock Custom's Beam Machine Gun firing pose** (a new picture): with the difficulty rule that lets the Endless Waltz machines keep their TV weapons, the Custom fires with its arm straight, holding the gun. The pose is in HD image mode only; in the original image mode the TV animation plays.
- Unchanged: portraits, unit poses, map icons, intermission backgrounds and battle skies, and the world and tactical map bases.
- **HD {hd_version} needs Marchwind64 {version} or later**: the new firing pose and its rule are new in {version}.

The optional HD image pack for Marchwind64, version HD {hd_version}, for macOS, Windows, Linux and Android and Marchwind64 {version} or later; the Switch takes `{switch_hd_zip}`, extracted to the SD card's root (`/switch/Marchwind64/hd/`), in the formats its GPU reads. The pack has versions of its own and only gets a new one when its contents change; the game's update check says when there is. Unzip `{hd_zip}` and put the `hd` folder in the user directory (`~/Library/Application Support/SRW64Recomp/` on macOS, `~/.local/share/srw64-recomp/` on Linux, `%LOCALAPPDATA%\SRW64Recomp\` on Windows), or in the game's own folder next to `Marchwind64.app`, `marchwind64.sh` or `Marchwind64.exe` (on macOS once the app has been moved in Finder), replacing an older `hd` folder. On Android, import the zip in the app. F6 switches between HD and the original images. The HD images are AI-generated (Alibaba Cloud Qwen and Wanx image models; the world map, tactical maps, map unit icons, some battle cut-ins and extra unit images, some redrawn unit poses and touch-ups to unit poses and portraits with OpenAI's image model) from the original graphics, and the unit poses, battle cut-ins, props, battle effects and the special moves' scrolling backdrops, ground textures and skies and the tactical maps' palette-index maps are upscaled from the original pixel art; the insides of the beams and the landing shadow are drawn by a program in the original shapes. This is an unofficial fan work, and the original characters, art and trademarks belong to their owners.

## 校验 / Checksum

```
{checksum}
```

构建自提交 / Built from `{commit}`.
