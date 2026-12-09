# 成就（Recomp Achievements）

2026-12-09 起，achievements 分支。RecompLauncher 的成就体系：成就列表由启动器托管（在 recompstore.com/hub 认领 `srw64-recomp` 后编写），游戏里只跑列表里的内存规则，把解锁通过本地管道告诉启动器。游戏本身不联网。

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
| 不跑规则 | MOD 战役进行中 | 战役借用原版关卡号和内存，规则会误判 |

## 3. 列表与提交

- 列表由 `tools/achievements/build_list.py` 生成，写到 `tools/achievements/srw64-recomp.json`。改规则只改生成器，再重跑；`tests/test_achievements.py` 检查仓库里的列表与生成器输出一致，并用库自带的 rcheevos 解析全部规则、在假内存上跑几段流程（`tests/native_achievements.c`）。
- 格式见 RecompAchievements 的 `docs/SPEC.md`：`format`/`game`/`source: memory`/`console: n64`；分数只有 5/10/25/50；`type` 为 progression/win/missable 或不写；`trigger` 是 rcheevos 条件串，地址是 RDRAM 偏移，`0xH` 8 位、`0xI` 16 位大端、`0xM`–`0xT` 单个位；规则至少要假一帧才会触发，所以读档时已满足的条件不会立刻解锁。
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
