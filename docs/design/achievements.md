# 成就（Recomp Achievements）

2026-12-09 起，achievements 分支。RecompLauncher 的成就体系：成就列表由启动器托管（在 recompstore.com/hub 认领 `srw64-recomp` 后编写），游戏里只跑列表里的内存规则，把解锁通过本地管道告诉启动器。游戏本身不联网。

**现行列表（2026-12-17）：42 条、540 分**，按 RetroAchievements 的规范精选，取舍见 [achievements-design.md](achievements-design.md) §9。
§4–§6 是此前 53／69／79 条版本的实机记录，里面的标题、编号和条数以当时为准；留下的条目触发规则与那时逐字相同。

## 1. 库

- `src/thirdparty/rl-achievements/`：github.com/elripalda/RecompAchievements 的 `sdk/`（提交号见 `VERSION.txt`），自带 rcheevos 运行时和 cJSON。许可证允许开源游戏按自己的许可证（这里是 GPL）使用。
- 只有启动器带 `RL_SESSION` 启动游戏时才连接；没有它、也没设 `RL_ACH_TEST` 时，所有调用直接返回。
- 编进桌面三平台和安卓的 `srw64-gfx-host`，以及 `srw64-gl-host`；Switch 上 `achievements.cpp` 是空实现（没有启动器）。CMake 函数 `srw64_add_achievements`。

## 2. 接入点（`src/host/achievements.hpp`）

| 调用 | 位置 | 说明 |
|---|---|---|
| `rl_ach_set_info("srw64-recomp", 版本)`、`rl_ach_init("n64", 读 RDRAM)` | `on_init` 拿到 RDRAM 之后 | 读 `rdram[(A+i)^3]`，地址就是 RDRAM 偏移 |
| `rl_ach_frame()` | 帧边界 80085F30（`frame_start`，游戏线程） | 不放 VI 回调：VI 线程 120Hz，而且会读到写了一半的帧 |
| `rl_ach_save_loaded()` | 每次 SRAM 传输 80090E5C 的读方向 | 整个存档栏（0x10/0x1F10，0x1F00 字节）或中断存档（0x3E10，0x3AE0 字节）读回内存即算读档；多存档栏、自动存档、读中途存档都走这里 |
| `rl_ach_casual("debug")` | 调试接口开着 | 调试接口能读写内存 |
| `rl_ach_casual("cheats")` | 金手指每打开一个新开关 | |
| `rl_ach_casual("inherited")` | 周目继承补登记同伴/机体（`legacy.cpp`） | 这一周目没赚到的入队 |
| `rl_ach_casual("rules")` | `rule_fixes.hpp` 里归为难度选项的规则每打开一条新的（`inherit-hidden` 除外，它在真正补登记时才记） | 纯修正类规则默认开着，不记 |
| `rl_ach_casual("mods")` | 启用中的包带 `data/`、`story/` 或 `challenge/`，改造规则文件改了数值，或这一局开着随机化（只启用随机化的包不记）；包有变动时重新看一次 | 只带图、音乐、语音、文字的包不记 |
| 不跑规则 | MOD 战役进行中 | 战役借用原版关卡号和内存，规则会误判 |

## 3. 列表与提交

- 列表由 `tools/achievements/build_list.py` 生成，写到 `tools/achievements/srw64-recomp.json`。改规则只改生成器，再重跑；`tests/test_achievements.py` 检查仓库里的列表与生成器输出一致，并用库自带的 rcheevos 解析全部规则、在假内存上跑几段流程（`tests/native_achievements.c`）。
- 格式见 RecompAchievements 仓库 docs 目录下的 `SPEC.md`：`format`/`game`/`source: memory`/`console: n64`；分数只能是 5/10/25/50（#1、#2 原定 2、3 分，12-17 都改为 5 分，见 [achievements-design.md](achievements-design.md) §9）；`type` 为 progression/win/missable 或不写；`trigger` 是 rcheevos 条件串，地址是 RDRAM 偏移，`0xH` 8 位、`0xI` 16 位大端、`0xM`–`0xT` 单个位；规则至少要假一帧才会触发，所以读档时已满足的条件不会立刻解锁。
- `versions` 写第一个带库的版本；别的版本启动器不发列表。`copies`（Easy Setup 认得的 sha1）没写：玩家给的 ROM 可能是 .v64/.n64。`voids` 只认启动器启动配置里的设置项，我们的金手指在游戏内，靠 `rl_ach_casual`。
- 提交：在 recompstore.com/hub 登录开发者账号、认领 `srw64-recomp` 后，在 PC recomps → Achievements 里贴列表；每次保存都按格式校验，团队看过才上线。也可以走 recomplauncher.com/achievements/make 的 List Builder，和 Discord 上该游戏的 achievement-sets 帖子。
- 列表上线前，带库的版本要先发布；用 `RL_ACH_TEST` 在实机跑过再贴。

## 4. 测试

```
RL_ACH_TEST=列表.json RL_ACH_TEST_LOG=日志 ./Marchwind64 …
```

库进入测试模式：每次解锁、读档、Casual、排行榜、「正在玩」都写进日志；写错的规则标 PROBLEM。

2026-12-09 Mac 实机（`RL_ACH_TEST`，调试会话，读第一关通关存档）：

- 启动：列表 53 条规则全部运行、排行榜 1 个；调试接口记 Casual（debug），`SRW64_CHEATS=funds` 记 Casual（cheats）；标题画面「正在玩」正确。
- 读档：读档画面会逐个读存档栏，一次读档记了 4 次「Save loaded」，无害。真实名册上没有误解锁。
- 打下一关（第 4 关）＋调试过关：没有对应成就，什么都没解锁（正确）；过关后「正在玩」更新为下一关。
- 过关前把已过章数改为 0，游戏自己的过关代码把它加到 1：解锁「Sortie!」。
- 幕间往驾驶员表写普露（人物 54）：解锁「Elpeo Ple」。
- 观察到 `0x10F5F0` 在关卡里会跟着已过章数重算，过关时照常拷到 `0x10F5F1`，规则不受影响。

2026-12-10 Windows 台式机经 RecompLauncher 0.95.0-beta.1 实测（账号已是测试员；启动器装的 0.5.4.1 换成本分支的程序，列表放
启动器数据目录 `achievements/dev-lists/srw64-recomp.json`，它优先于网站上的列表；`achievements/dev-tools` 空文件打开开发工具；
安装目录建 `user-data/` 让测试用便携数据）：

- 点 Play 后启动器开成就会话（`launcher-trail.log`：`Achievements srw64-recomp: session started`），解锁记进
  `achievements/store.json` 并同步到网站。调试接口开着，解锁都标 Casual（`casual:debug`）。
- 解锁时屏幕右上角弹出启动器的提示窗：「已解锁成就」、成就标题、「Marchwind64 · 休闲」、「+分」，几条之后还有一条等级提示。
  提示窗的字跟启动器的界面语言，成就标题照列表原文（列表格式没有多语言）。游戏窗口模式下正常叠在上面。
- **发现误解锁**：新游戏（布拉德）一进开场就解锁了「Time to Settle It」。四个主角的劲敌在开场章节里本来就是我方驾驶员
  （这一局表里是布拉德 27 和カーツ 31），旧规则只看「表里有这个人」。改为只在剧本真正登记他们的地方算，并加上对应的剧情变量，
  这样开场那条记录离队后是否留在表里都不影响：エルリッヒ S66／S123 关末；リッシュ var14＝2 且 S40／S51／S108 关内或 S70 关末；
  カーツ var21＝2 且 S124 关末（击坠不足是 1）；アイシャ var13＝2 且 S40／S69 关内或 S57 关末（依据 `docs/gameplay/hidden-elements.md`
  与 `guide/data/status-rules.json`）。检查程序加了第三局：布拉德开场表里有カーツ不触发，S124 击坠不足不触发，入队才触发。
- 同类：按原版部署记录查了全部入队成就里「先以我方身份出现」的人。ロザミア S37 以我方记录登场后被 `3D58` 转敌，S41 说服才登记，
  只有那次写 var15＝1，规则改为 var15＝1。キラル S104 第一波全灭后以我方组 6 登场，撑到最后一波才 `3D58` 加入，没有变量记这件事，
  规则改为 S104 过关时仍在表里（中途被击坠后记录是否还在表里没有核实）。エルリッヒ／リッシュ S50、アイシャ S69 的我方登场已被上面的
  入队关条件排除；其余（トッド、ナイーダ、ゲイル、マシュマー／キャラ）以我方登场的关就是入队关。

### 4.1 逐类实机检查（`tools/achievements/check_live.py`）

```
PYTHONPATH=src:tools .venv/bin/python tools/achievements/check_live.py [--only 例子 …]
```

开一局带 `RL_ACH_TEST` 的调试会话，逐个例子用迷你关跑真实流程，每个例子新解锁的成就必须恰好是预期的那几条。迷你关现有的功能够用，
没有改宿主：

- **过关类**（19 条＋四主角开场 4 条＋终章三路线 3 条和排行榜）：迷你关 `slot` 设成规则里的场景号、`route` 设主角、`story_vars`
  设路线变量，第 1 回合我方阶段事件（头 `[0,1,0,0]`；`[0,0,0,0]` 不会触发）执行 `3D4A`，走游戏自己的过关代码和关末事件进幕间。
  「Sortie!」要过关时已过章数为 1，直接进入会把它先写成 1，所以地图出来后写回 0。
- **入队类**（24 条，含 Minerva X）：在关末事件或关内用 `3D5A 人物,0,999,500` 照原剧本登记（Minerva X 是 `3D5A 999,0,264,500`）。
  先在布拉德、S41、变量全清的条件下把普通入队的人和四个劲敌、ロザミア、キラル一起登记：普通的全部触发，有条件的一条都不触发；
  再分别在各自的入队关、带变量登记，各自触发。
- **部件与击坠**（5 条）：没有脚本指令能给部件（原版只在战斗掉落），在幕间直接写部件表和驾驶员击坠数，只检查规则的地址和比较，
  不代表玩家的获得途径。「Beyond 50%」在 S14 地图上写入サイコフレーム后过关。

2026-12-10 Mac 实机：33 个例子全部通过，53 条成就都解锁过一次、没有多余解锁，排行榜在三次终章过关时都提交了（总回合 1）。

每个例子之间用 `title.reset` 回标题再 `mini_stage.load`：加载只接受标题菜单和战术地图（模式 3/B/11/16/22），不接受幕间；
从幕间 `title.reset` 落在原版的调试菜单（模式 1），光标在 TITLE 上，按 A 进标题。

## 5. 第二组（2026-12-10）

设计见 [achievements-design.md](achievements-design.md) §4.1。列表加到 69 条、725 分，新条目接在原有 53 条之后，原编号不变。

- **空闲记录的编号是 0xFFFF**：新游戏把机体表、驾驶员表每条都写成「占用 0、编号 0xFFFF、其余 0」，删除（`3D5A` 2000／3000／4000，
  驾驶员走 `800A7E88`）也清成同样（Windows 实机：按原剧本 `3D5A 95,0,119,4000` 删掉ヒイロ＋ウイングゼロ后两条记录都是这样）。
  所以规则只看编号，不再加占用检查，列表从 21 万字节降到 11 万字节。
- 「某台机体在队」要和别的条件同时成立时（No One Left Behind 三台、Operation Meteor 五台）不能用备选组，改用 OrNext 把 140 条记录
  的「编号＝N」串成一个条件。
- 五项段数在 +0x4C..+0x50 连续：前四项按一个 32 位字比较（四个字节都等于 b ⇔ 字＝b×0x01010101，与字节序无关），第五项单独比。
  Full Tune 用 SubSource 减掉「上限×0x01010101」后等于 0，Ugly Duckling 直接比 0x0F0F0F0F。
- **登记的人和机体要进场间才写进表**：关末事件期间（模式 0x24，`3D5A` 之后又等 10 秒）两张表都还没有新记录，模式变 4 的同时才出现
  （Windows 实机）。所以 No One Left Behind 不要求模式 0x24，只看「刚过的关＝14」，到下一次过关为止都算；入队类规则原本就只看
  「刚过的关」。シュバルツ 的 var46 在关末事件里就读得到。
- シュバルツ 存活只看 S137 关末事件里的 var46＝0：开机到新游戏之间变量区是全 0，单看变量会误触发。
- 离线：`tests/test_achievements.py` 加第四局，69 条全部解析，第二组除 GAME OVER 外每条都有正反例，通过。
- **实机（2026-12-10，Windows 台式机）**：缩减后的列表 `check_live.py` 45 例全部通过，69 条各解锁一次、没有多余解锁，排行榜四次终章都提交。
  GAME OVER 用调试接口的 `game_over`（照 `3D4C` 走原版流程）在一张不会过关的地图上触发。难度规则：开 `upgrade-cap-break` 记
  「Casual (rules)」，只开 `inherit-hidden` 不记。`check_live.py` 新加 `--attach/--ssh/--remote-dir`：接另一台机器上的游戏，
  迷你关在本机编译后 scp 过去，日志用 ssh 读。
- 还没有实机验证的：`casual("mods")`（没装带数值的包）；Meikyo Shisui 当时只验了地址（例子直接登记 2 号机体）；
  12-17 已在地图上看过 `801FEDF4` 就地改的正是机体表那条记录（见下文补测）。
- 列表 10.8 万字节（原 53 条按旧写法是 7.6 万字节规则）。最长的是 Full Tune、Operation Meteor、Endless Waltz，都是逐条扫 140 个机体记录。hub 对大小有没有限制还不知道。

## 6. 战斗类（2026-12-14，79 条版本）

设计见 [achievements-design.md](achievements-design.md) §4.2。列表 79 条、830 分，战斗类是 id 70–79，其中 78、79 由宿主钩子发事件（`achievement_kills.hpp`）。

### 6.1 实机检查（`tools/achievements/check_battles.py`）

```
check_battles.py --attach RUN --ssh HOST --remote-dir 'D:\path\to\live'
```

做法和 `check_live.py` 一样（测试模式、迷你关、每例新解锁必须正好是预期），但每例真的打一场：我方几台站在一起、敌人在领队左边，
光标直写到领队格，走单位菜单 → 攻撃 → 武器列表（一页 7 行，下键只在本页循环，右键翻页；高亮武器实例在 `0x80227210`）→ 目标 → 战前页「開始」。
游戏在战前页之前就已结算，所以用例可以在战前页把结果定下来：命中（守方 `+0x26` 由 MISS 改命中）、击坠（守方 HP 写 1）、
伤害 30000／65535（攻方 `+0x14`）。表、武器、结算流程和时机都是游戏自己的。每例记下开打后每次状态变化时的主状态／子状态和参战表。

2026-12-14 Windows 台式机，10 例全部通过：确认页取消（不解锁）、ダブルバーニングファイヤー 打空（不解锁）与命中（Combination Attack）、
ファイナルダイナミックスペシャル 击坠（开动画）、石破ラブラブ天驚拳、招雷 天竜魔滅陣、30000、65535、东方不败撤退（不解锁）与击坠。

同日加了宿主钩子的两条（`achievement_kills.hpp`），用例扩到 14 个，Mac 与 Windows 都全部通过：ヒイロ（ウイングガンダム，1 级就有自爆）
向左打直线的バスターライフル MAP，4 台敌人（不解锁）与 5 台（Clean Sweep）；自爆贴着两台敌人，HP 不够打死（不解锁）与打死（Mission Complete）。
另放一台我方在远处，免得ヒイロ 自爆后全灭触发 GAME OVER（会解锁 Mission Failed）。击坠类用例把伤害压到 30000 以下，否则暴击会顺带解锁 Five Digits。
Windows 测试树缺生成代码用的扫描中间产物，改 NATIVE_HOOKS 后把 Mac 生成的 `build/recomp/cpu-bound/generated` 整个传过去再编译。

实机改掉的三处：

- **信号从 24/9 改为进入 24/10**：关动画时 0x4B 链自己数到子状态 9，然后经窗口状态 80 直接到 24/10，从不经过 24/9（逐帧记录见设计文档）。
  第一次实机除了开动画的 FDS，其余全部没解锁，就是这个原因。
- **击坠单位的记录在 24/10 前已清空**（机体号 0xFFFF、驾驶员指针 0），东方不败改读角色在场状态表 `D_8015DE90`（1→0 是击坠，撤退写 2）。
- 用例本身：驾驶员气力是 u16（只写高字节会成 38500，按有符号比较不够）；天竜魔滅陣 要两人 LV35；ゴッドガンダムH（2 号）一登场就解锁 Meikyo Shisui。

还要注意：新启动的游戏在开场动画里调 `title.reset` 后第一次 `mini_stage.load` 会一直「正在进入」，脚本开局只按键进标题；
从 Mac 用 `win_attach` 接游戏时，游戏要先启动几秒才有调试端点。

## 7. 42 条版本的检查（2026-12-15）

- 离线：`tests/test_achievements.py` 通过，42 条全部解析。12-17 补齐后，除 Clean Sweep（宿主事件，离线测不到）外 41 条都有正例：
  多路线的过关成就每个等价关各自从干净状态测一次（另测一个不在表里的关不解锁）；リッシュ、アイシャ 的每个入队时机，
  以及变量不对、主角不对、S50 临时在表里的反例；エマ 真实系主角不解锁；石破ラブラブ天驚拳、シャッフル同盟拳 击坠。
  假内存只验证规则读的地址与比较，不验证游戏何时写这些值。
- 实机脚本同步缩减：`check_live.py` 26 例、`check_battles.py` 11 例（12-17 加到 13 例）（去掉了 Counter Stop、自爆的例子）。
- **实机（2026-12-17，Windows 台式机，12-14 的程序＋定稿列表）**：测试模式载入 42 条、41 条内存规则在跑。同一个游戏进程里先跑
  `check_live.py` 26/26 通过，再跑 `check_battles.py` 10/11：sekiha 缺 Meikyo Shisui，因为前面的 units 用例已解锁过（一次运行每条只解锁一次）。
  重开游戏单独跑 sekiha，Sekiha、Meikyo Shisui、Combination Attack 三条都解锁，行为正确。两个脚本因此改为扣掉本进程已解锁的再比较
  （`Log.expected`），期望值按新进程写，用例顺序和 `--only` 都不再影响结果。
  当时 41 条在定稿列表上实机解锁过，缺 Shuffle Alliance；Meikyo Shisui 只是直接登记 2 号机体。
- **补测（2026-12-17，同一台机器、同一程序）**：`check_battles.py` 加了两例，新进程 `--only meikyo shuffle` 2/2 通过。
  meikyo：ドモン 坐普通ゴッドガンダム（1 号）、气力 129，击坠一台后气力 134，行动结束（24/13 后进状态 76）机体号变 2，
  此时才解锁 Meikyo Shisui，战前没有解锁。shuffle：ゴッドガンダムH 与マックスターS／ローズS／ドラゴンS／ボルトS（10/12/14/16）
  连成一片，攻击列表里有シャッフル同盟拳 1217，击坠解锁 Shuffle Alliance 与 Combination Attack。至此 42 条在定稿列表上都实机解锁过。
- **合并后（2026-12-18，Windows 台式机）**：`achievements` 并入 main（ad7dba21）后在同一台机器上重新编译，同一个游戏进程里
  `check_live.py` 26/26、`check_battles.py` 13/13 全部通过；日志 42 条各解锁一次，没有 PROBLEM。meikyo 例里 Meikyo Shisui 已由前面的
  units 例解锁，但气力 129→134、机体 1→2 照样核对过。
- **四条改由宿主发事件（2026-12-18）**：List Builder 保存后只留规则前 4000 字符，No One Left Behind（6381）、Endless Waltz（9840）、
  Ugly Duckling（4660）、Operation Meteor（11230）都要逐条扫 140 个机体记录，压不到 4000 以内；截短后的规则 26、35、36 仍能解析但意思变了
  （26 少查一台、35 末尾成了「机体号＝1」），39 解析失败。改为 `achievement_roster.hpp` 每帧照原规则判断（游戏线程、帧边界，跳过 MOD 战役
  和原规则一样），条件先假过一帧、再变真的那一帧发事件，每个进程只发一次，与 rcheevos 触发规则一致；事件名 `rx_trio_saved`、`ew_custom`、
  `upgrades_all_15`、`ew_custom_all`。原规则留在 `build_list.py` 的 `roster_event` 里当基准（`--reference` 输出），生成器断言其余规则
  都不超过 4000 字符。`tests/native_achievement_roster.cpp` 把宿主判断（按 `a ^ 3` 读交换后的内存）和原规则（rcheevos 读大端内存）逐帧对照，
  68160 帧零差异；故意改错一条规则时能查出差异。Windows 台式机同一进程跑 `check_live.py` 的 s14-two／s14-three／units／meteor／
  ugly-duckling 5/5 通过：日志「memory rules running: 37」，四条都记为 `from event`，只救两台时 26 不解锁，没有 PROBLEM。
- `achievement_kills.hpp` 的两个事件：`map_weapon_five` 由 Clean Sweep 使用；`self_destruct_kill` 代码还在，列表里没有条目使用。
- 每条能否在正常游玩中达成：静态核查过，见 [achievements-design.md](achievements-design.md) §9.2。
