# 问题报告

2026-10-07。设置窗口的「反馈」页（`frontend.cpp feedback_page`，在「操作」和「关于」之间）有三行：

- **平台信息**：「复制平台信息」把几行文字放进剪贴板（`bug_report::summary`：版本、原版／HD、HD 包版本；系统、机型、处理器、架构、内存；图形 API 与显卡；窗口与像素尺寸、界面大小、语言、宽屏、滤镜和框体；手柄、触屏、掌机；开着的修正和作弊数），页面上同时显示复制了什么，玩家贴进 Issue。
- **问题报告**：「导出问题报告」写一个 zip，到 GitHub 提问题时附上（Issue 表单 `.github/ISSUE_TEMPLATE/bug.yml` 请他们附）。
- **去哪里反馈**：「到 GitHub 反馈」打开 Issues 的表单选择页；「官网提文本意见」打开当前语言的官网剧情页。

所有平台都有，包括安卓和 Steam Deck。8 个页签挤一行，页签左右内边距从 10dp 减到 6dp，英文页名用 Report（`test_settings_window` 按宽度核对）。

## 导出什么

`<用户目录>/reports/Marchwind64-report-<日期>-<时间>.zip`（`src/host/bug_report.cpp`）：

| 文件 | 内容 |
| --- | --- |
| `report.json` | `srw64.bug-report.v1`：`system`（平台、系统版本与构建号、机型、处理器、核数、内存、是否 Steam Deck；Linux 另有发行版、内核、桌面与会话类型，Windows 有 RtlGetVersion 的版本号和是否 Wine，安卓有系统版本、SDK、厂商机型、芯片）；`game`（`frontend.cpp report_facts`：版本、语言、界面大小、原版／HD、HD 包是否装了、版本与缺几张图（`missing`）、宽屏、滤镜和框体的文件名、开着的规则修正与作弊、手柄名、触屏、掌机、调试接口、窗口尺寸、图形 API 与显卡名称／厂商／驱动／显存 `srw64_graphics_info`）；`files`（zip 里的其他文件） |
| `settings/*.json` | 用户目录里的 `presentation.json`、`input.json`、`rules.json`、`update.json`、`saves/settings.json`、`hd/hd.json`（有哪个带哪个） |
| `sessions/<编号>/launch.json`、`sessions/<编号>/run/*` | 用户目录保留的最近 3 次运行（本次运行排第一）：`launch.json`，以及运行目录里非空的 `.json`、`.jsonl`、`.log`、`.txt`，包括 `console.log`；Windows 上崩溃留下的 `crash-*.dmp`（见下文） |

不带：ROM 和运行目录里的 ROM 副本（`runtime-data/`）、存档、录下的音频（`audio-output.s16`）、截图、`debug.json`（调试接口的令牌）、`last-rom.txt`。每个文本文件里的家目录都写成 `~`（Windows 上连 JSON 转义的 `C:\\Users\\…` 和正斜杠写法也换）。单个文件超过 4 MiB 只留最后 4 MiB。zip 在内存里用 miniz 写好（librecomp 已经链接），再用 `std::filesystem` 路径写出，所以 Windows 上用户名不是 ASCII 也能写。

导出后这一行显示文件位置；能打开文件夹的平台（桌面和安卓）给「打开所在文件夹」，安卓打开「文件」App 里的 `reports` 文件夹；Steam Deck 游戏模式、触屏和掌机上给「复制文件路径」。

Mac 和 Windows 的菜单栏「工具 → 导出日志」（2026-10-20）导出同一个 zip，顶部提示文件位置，并在 Finder／资源管理器里打开 `reports` 文件夹、选中这个文件（`app_menu::reveal`：Mac 用 `NSWorkspace activateFileViewerSelectingURLs`，Windows 用 `explorer /select,`），失败时退回只打开文件夹。

## console.log

此前玩家这边没有任何日志文件：宿主的 `SRW64_*` 行和 RT64 的输出只到 stderr，macOS 从访达打开时直接丢掉，Windows 只在控制台窗口里。现在 `main` 一开始调用 `console_log::start()`（`src/host/console_log.cpp`）：stdout、stderr 各接一根管道，读出来的内容照旧写回原来的地方（终端；安卓转到 logcat，取代原来的 `forward_output_to_logcat`），同时写进本次运行目录的 `console.log`。运行目录在 `run_host` 里才知道（`console_log::attach`），之前的输出先存在内存里（最多 1 MiB），接上后先写。退出时最多等 0.2 秒让管道排空。Linux 的崩溃处理（`crash_backtrace`）除了 stderr，还把回溯直接写进 `console.log`，因为进程正在崩溃时管道不一定还会被读。

所以崩溃或卡死后，玩家重新打开游戏再导出，上一次运行的 `console.log` 也在报告里（用户目录保留最近 3 次）。

2026-10-28 起每个 `console.log` 开头两行是 `SRW64_VERSION Marchwind64 <版本>` 和 `SRW64_SYSTEM <系统 版本 (build)> · <型号> · <处理器> · <架构> · <内存> · <内核>`（`bug_report::log_start()`，与报告摘要的 System 行同一段代码，家目录同样写成 `~`），在 `console_log::start()` 之后立刻打印，先存内存、接上运行目录后写进文件。起因：玩家没导出报告、只发来整个 sessions 文件夹时，日志里没有版本，只能按缺哪几行反推（那次只能缩到 0.4.2–0.4.7）。显卡在 Windows 上是 `SRW64_GPU` 各行，其他平台是 RT64 的 `Device Name` 行。

## Windows 崩溃转储

2026-10-10。Windows 崩溃原来什么栈都不留（`console_log` 只接 SIGABRT），现在 `main` 在 `console_log::start()` 之后调 `crash_dump::install()`（`src/host/windows/crash_dump_windows.cpp`，只在 Windows 编、链 dbghelp），运行目录确定时 `crash_dump::attach`。崩溃时写 `<运行目录>/crash-<日期>-<时间>.dmp`，再把管道里剩下的输出和一行 `SRW64_CRASH <种类> 0x<代码> [reading/writing 0x<地址>] at 0x<地址> (<模块>+0x<偏移>) thread <号>, crash-….dmp (<字节> bytes)` 写进 stderr 和 `console.log`。

- 覆盖：未处理的 SEH 异常（`SetUnhandledExceptionFilter`：访问违例、栈溢出、非法指令、没接住的 C++ 异常等，之后照旧交给 CRT 的过滤器和 Windows 错误报告，事件查看器的 Application Error 还在）；CRT 无效参数（`_set_invalid_parameter_handler`，0.4.0 的 setvbuf 就是这类，写完照原样 fastfail）；纯虚调用；`abort()`（SIGABRT，先写转储再交给 `console_log` 的处理）；主线程的 `std::terminate`（其他线程的 terminate 走 abort，同样被 SIGABRT 接住）。一个进程只写一份。
- 不覆盖：`__fastfail`（0xC0000409：/GS 栈 cookie、绕过这些处理的 CRT 快速失败）不经过进程内任何代码；挂着调试器时异常先给调试器。
- 写法：路径和写转储的线程都在启动时备好；崩溃的线程只把异常指针交给那个线程并最多等 20 秒（栈溢出时崩溃线程已经没有栈可用）。交接用两个原子变量加 `WaitOnAddress`（链 synchronization），不用事件句柄，写转储的线程只在真拿到异常指针时才动。
- 0.4.5 的回归（2026-10-11 玩家反馈）：当时用事件句柄交接，有玩家双击启动后约 1 秒就崩，事件查看器记 `Marchwind64.exe+0x456c34` 访问违例，对照 0.4.5 发布包的反汇编正是 `write_report` 读空的 `crash`：写转储的线程没有崩溃可报却被唤醒（等待事件提前返回，推测句柄被进程里别处关掉或失效）。改用 `WaitOnAddress` 后不依赖任何句柄。台式机实测查实：双击启动时 `windows_release_console()` 的 `FreeConsole()` 按启动时的控制台句柄编号关句柄，而 `console_log::start()` 重定向时已把这些编号释放、又被 crash_dump 的两个事件复用，于是事件被关（0.4.5 发布包 6 次崩 2 次）。根治：双击启动时 `main` 第一件事就关控制台（在 `console_log::start()` 之前），随后把 C 运行库的 0/1/2 号描述符重开到 `NUL`，`console_log` 在干净的描述符上重定向；之后再无 `FreeConsole`。转储类型 `MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules`：各线程的栈和栈上指针周围 1 KB，不含整块内存。
- 试：`SRW64_CRASH_TEST=access|stack|abort|invalid|terminate|throw` 让宿主在 `attach` 之后立刻按该方式崩溃（启动时读取，`--play` 清掉 `SRW64_*` 之前；诊断参数和 `--play` 都能用）。
- 实机发现并修好两个既有问题：Windows 上 `console_log::flush_now` 对管道读端的 `PeekNamedPipe`/`_read` 会排在泵线程阻塞的 `_read` 后面永远等（同步管道一次只办一个请求），所以 `abort()` 一直卡死不退；现在 Windows 只等泵 0.1 秒。导出报告时目录遍历给的文件大小是上次关闭时的值，本次运行还开着的日志在 Windows 上都是 0 而被漏掉；现在用 `fs::file_size` 取实际大小。
- 实测（GTX 1080 Ti、D3D12）：六种崩溃都写出转储并在 `console.log` 留下 `SRW64_CRASH` 行，各约 170–240 KB，栈溢出约 1.2 MB（栈本身）；标题画面 68 个线程时同样参数的转储约 740 KB；报告 zip 里压缩到约四分之一。
- 问题报告把每次运行目录里最新的 2 个 `.dmp`（单个不超过 32 MiB）原样放进 zip（二进制，不做 `~` 替换；模块路径里可能有用户名）。

## 显卡检测与画不出画面时的提示（Windows，2026-10-13）

玩家反馈（Win10 老笔记本）：0.4.7 第二次起每次报 `SRW64_WINDOW_FAILED Installed Vulkan doesn't implement the VK_KHR_surface extension` 后 abort（第一次没报错是在导入 ROM，窗口还没出来）。原因是 Windows 上建窗口带了 `SDL_WINDOW_VULKAN`，SDL 先加载 `vulkan-1.dll` 并要求它报出 `VK_KHR_surface`；加载器在、背后没有能用的驱动时窗口就建不出来，RT64 的「先 D3D12、不行再 Vulkan」根本没机会运行。plume 在 Windows 上 D3D12 和 Vulkan 都直接用 HWND 建交换链，不需要这个标志，现在 Windows 不再带它（`graphics.cpp`）。

- 建窗口前 `gpu_report::log()`（`src/host/windows/gpu_report_windows.cpp`）把每块显卡写成一行 `SRW64_GPU adapter=<号> name="…" vendor=… device=… driver=… vram_mb=… d3d12 fl=<特性级别> sm=<着色器模型> device8=<yes/no> rt64=<yes/no>`（按 plume 选设备的条件：11_0、SM 6.0、`ID3D12Device8`），再写一行 `SRW64_GPU vulkan=loader version=… extensions=… surface=… win32_surface=…`（没有加载器时 `vulkan=no-loader`）。DLL 都是动态加载，缺了也照样出行。
- 窗口建不出来，或 RT64 的两条路都失败（`SRW64_RT64_SETUP_FAILED`）时，交互运行（`SRW64_INTERACTIVE=1`，即玩家启动）按保存的语言弹提示（`startup_failure.hpp`：要 DirectX 12 或 Vulkan、去显卡厂商官网装驱动、显卡名、`console.log` 路径），写一行 `SRW64_GRAPHICS_FAILURE_SHOWN`，以退出码 3 退出，不再留崩溃转储。Windows 用 `MessageBoxW` 加 `MB_TOPMOST`：不能以游戏窗口为父窗口，窗口属于主线程，而主线程此时在等渲染线程。工具与测试运行照旧 abort。
- 实测（GTX 1080 Ti）：在 exe 旁放一个假的 `vulkan-1.dll`（能加载、扩展列表为空、建实例失败）模拟玩家的情况，0.4.7 原包报出与玩家完全相同的错误和地址（`+0x00459B01`）；新版走 D3D12 正常出帧；诊断启动加 `SRW64_GRAPHICS_API=vulkan` 让两条路都失败时，中英日提示都在最上层，关掉后退出码 3、无 `.dmp`；Vulkan 正常时照旧选 D3D12。玩家的启动方式也在假 DLL 下测过：`LOCALAPPDATA` 指到测试目录后双击 exe（含首次导入）11 次、`Marchwind64.cmd` 1 次，每次都是 D3D12 出帧、无转储。窗口建不出来的那条提示路径没有实测（与 RT64 失败共用同一个函数）。`VK_ICD_FILENAMES` 指向不存在的文件复现不了：新版加载器没有驱动也会报 `VK_KHR_surface`。


## 安卓公共导出（2026-10-09；2026-10-11 改）

选了存档文件夹（默认 Documents/Marchwind64，[存档设计 §11](../design/save-slots-autosave.md)）时，报告直接复制到它的 `reports/`，反馈页显示 `Documents/Marchwind64/reports/<文件名>`。没有存档文件夹时：Android 10+ 导出的报告通过 `MediaStore.Files` 保存到 **内部共享存储/Documents/Marchwind64/reports/**（2026-10-09 版写在 Download/Marchwind64/reports），无需存储权限；反馈页在保存成功后显示实际公共路径，「打开文件夹」进入该目录。Android 9 使用系统文件选择器选择报告 ZIP 的保存位置，同样无需存储权限。发布前保持 pending，输出流关闭失败时删除不完整下载，失败不会显示成功。

原始运行日志继续位于私有 `files/user/sessions/`，可从系统「文件」的 Marchwind64 入口访问；公共报告仍只包含本页规定的脱敏内容。不申请「管理所有文件」，不要求玩家进入 `Android/data`。

## 玩家强制 Vulkan（issue #12）

2026-10-24。issue #12 的 Ryzen 5 5600G（核显 Vega 7，驱动 31.0.21925.1001＝Polaris/Vega 分支 Adrenalin 26.5.2）在 D3D12 下黑屏后驱动重置；转储显示崩溃发生在 RT64 纹理缓存上传线程：`D3D12Buffer::map` 不检查 `Map()` 的返回值，设备被移除后返回空指针，`rt64_texture_cache.cpp:1085` 的 memcpy 往空指针写。同一驱动号在 LEGO Dimensions Recompiled #41（5600GT，`DEVICE_HUNG`）、Solidcraft #3321（5600U/5700G/5400U）上也是 D3D12 挂起、Vulkan 正常。

此前启动器（`launch.cpp`）在启动渲染器前清掉所有 `SRW64_` 环境变量，玩家没有办法改图形接口（RT64 的 `rt64.json` 也被 `useConfigurationFile=false` 关掉）。现在放行 `SRW64_GRAPHICS_API`（`vulkan`／`d3d12`），玩家在 cmd 里先 `set SRW64_GRAPHICS_API=vulkan` 再运行 `Marchwind64.exe` 即可。1080 Ti 实测：`SRW64_GRAPHICS_API 1`（Vulkan），标题、战斗鉴赏的合体技对白画面与 D3D12 一致。AMD 核显上的 Vulkan 没有实测机器。
