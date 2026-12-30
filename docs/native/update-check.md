# 更新检查

2026-10-06。游戏内更新检查：游戏只读官网的 `/latest.json`，只报版本和平台、不带标识、不下载；首次联网前先问玩家，之后可在设置里关掉。起初只有桌面三平台（macOS、Windows、Linux／Steam Deck）；2026-10-30 起安卓和 Switch 也有（见「安卓与 Switch」），只有 Vita 不做（`update::supported()` 为假，「关于」页只有链接行）。

## 做什么、不做什么

- 读官网的 `https://srw64.dreamquest.club/latest.json`（网站 `web/src/pages/latest.json.ts` 生成，`schema` 为 `srw64.latest.v1`），把其中的 `version` 与本程序的 `SRW64_VERSION` 比较。
- 请求不带任何标识（没有 token、没有设备信息），只有一次 GET。2026-10-13 起 User-Agent 是 `Marchwind64/<版本> (<平台>; <架构>)`，平台为 `windows`／`macos`／`linux`／`steamdeck`（`on_steam_deck()`），10-30 起加 `android`／`switch`，架构为 `x86_64`／`arm64`，例如 `Marchwind64/0.4.8 (steamdeck; x86_64)`，好让官网的 CDN 日志按版本和平台统计检查次数；之前只有 `Marchwind64`。询问框与设置里的说明（`update_ask_note`、`settings_update_auto_note`）同步写明「只附带版本和平台」。
- 程序不下载、不安装：有新版时只给出版本和日期，按钮在系统浏览器里打开对应语言的下载页（`download.<zh|en|ja>`）和更新说明（`notes.<语言>`）。macOS 签名、Deck、Windows 的安装方式各不相同，先只提示。
- 例外是本版的文本更新（2026-10-30，`text_update.hpp`，[文本单独更新](../design/text-updates.md)）：`latest.json` 的 `text` 段（所有版本共用的全量文本清单）修订号比已装的新时，同一次检查后接着读清单、只下载和已装的不一样的文件、校验并套用；「关于」页的「文本更新」一行显示在用哪一版，可以切回随包文本。

## HD 包的版本

2026-10-07 起 HD 包有自己的版本号，和应用分开发布：

- 版本号和应用一样是数字（第一个是 `1.0`，之后默认末位加一：`1.1`、`1.2`…；大改时用 `--hd-version 2.0` 指定），写在包里 `hd.json` 的 `version`；`hd.json` 还有 `content_sha256`，是包内全部文件（路径＋内容，除 `hd.json`、`NOTICE.txt`）的摘要（`prepare_hd_bundle.py`）。HD 包可以复现：同一份素材连建两次，6644 个文件逐字节相同。
- `build_release.py` 每次都建 HD 包，把摘要和所建提交里的 `web/src/data/release.json` 的 `hd.content_sha256` 比较：相同就沿用那一版，不打包；不同就取新版本号（默认末位加一，`--hd-version` 可指定），打成 `Marchwind64-HD-<版本>.zip`，`release.json` 里多一条 `publish_hd`（标签 `hd-<版本>`，`--latest=false`，先于应用发布），另写 `hd-release-notes.md`。应用的发布说明只链接当前 HD 包的发布页。
- 发布后 `web/scripts/sync-release.mjs` 把 `hd` 写进官网的 `release.json`；`/latest.json` 给出各包的版本、各语言下载页、文件与校验值（见下一条）。没有版本号的旧包（0.3.5 随应用发布的那个）不出现在 `latest.json`。
- **包要求的程序版本（2026-12-30）。** HD 1.6 的战斗背景、爆炸和光束要 0.5.6 才画得出来，而 0.5.5.1 及以前的程序只比较 `hd.version`，见到新号就提示。所以每个包带 `needs`（能画出全部内容的最早程序版本），来源是 `prepare_hd_bundle.py` 的 `NEEDS`，写进 `hd.json` 和构建的 `release.json`；包里加了只有新程序才认得的东西时要把它调高。`build_release.py` 拒绝比所建版本还新的 `needs`，`sync-release.mjs` 拒绝没有 `needs` 的新包。
  - `/latest.json` 的 `hd_packs` 从新到旧列出还在提供的包；程序（0.5.6 起）用 `hd_offer()`（`hd_offer.hpp`）取第一个自己能用的，更新提示和 `--prepare` 共用。没有 `hd_packs` 时读 `hd`。
  - `hd` 只留给 0.5.5.1 及以前的程序：最新的一个没有 `needs` 的包，即 HD 1.5，以后不再变。它们先看到程序的新版，升级后才看到新的 HD 包。
  - 发布新包时 `publishPack()`（`web/src/lib/hd-packs.ts`）留下要求更低的旧包，去掉要求相同或更高的。安装页只有最新的包，旧包的下载页指向它自己的 GitHub 发布页，所以旧的 `hd-*` 发布不能删。
- 游戏读已装的包：`hd_pack::source()` 的美术目录（桌面、安卓是 `SRW64_ART_PACK`，即 `hd/art`）旁边的 `hd/hd.json`。开发运行的美术目录没有 `hd.json`，算没装。`hd_newer()`（`update_version.hpp`）：装了包、官网的版本比它新，或装的包没有版本号，才提示；没装 HD 的玩家不提示。

## 安卓与 Switch

2026-10-30 加入，界面与桌面相同（标题问一次、「关于」页检查按钮与开关、新版本提示），差别只在下面几处：

- **HTTP。** 安卓经 JNI 调 `SRW64Activity.httpGet`（`UpdateHttp.java`，`HttpURLConnection`，系统的 TLS 与证书），整个响应一次交回宿主再进 `Sink`，Java 侧上限 64 MB；`http_download` 的进度因此只在结束时报一次。Switch 静态链接 devkitPro 的 `switch-curl`，它的 TLS 走系统 SSL 服务（libnx `ssl`），用主机自带的证书，`curl_global_init` 自己初始化 nifm／ssl／csrng；代码与 Linux 共用，只是不 `dlopen`。
- **权限。** 安卓清单加了 `android.permission.INTERNET`（普通权限，安装时授予、不弹框）：这是安卓包第一次能联网，发布说明要写明只读官网的 `latest.json`。
- **HD 包缺文件（2026-12-17，#42）。** 清单里有、文件夹里没有的图片（或它旁边的透明通道 `.alpha.png`，缺了会画成不透明的方块）由 `hd_texture::present()` 计数并写 `SRW64_HD_MISSING <路径>`（前 5 张），那张图不登记，画面用原版的；头像、场间背景、标题与机体图、鉴赏缩略图、页面头像、战术地图都这样；世界地图模型（`native-models`）缺文件时只去掉那一个模型，殖民地动画帧缺了则带殖民地的地图整张用原版（`hd_texture::left_out()`，同一计数）。缺图时标题发一次通知（`update_notice_hd_incomplete`），「关于」页 HD 包一行多一句缺几张、请重新解压并替换整个 `hd`（`update_hd_incomplete`），问题报告写 `pictures missing`。0.5.4.1 及以前任何一处都抛异常、没人接，标题出现前就 abort（`0xE0535202`）。连 `hd.json` 或 `art/rt64.json` 都没有的文件夹仍在启动时报「incomplete or of another version」。
- **HD 包行。** 安卓「关于」页原本就有「导入 HD 包」一行；有新版 HD 时这一行多「有新版 HD X」和「下载 HD 包」按钮，不另起一行。
- **标题提示。** 触屏时标题左下角归虚拟摇杆，金色「新版本 X」不画；改为每次运行发一次通知（`update_notice`／`update_notice_hd`：「有新版本 X，见「设置 › 关于」」）。手柄、键盘时照旧。
- **Switch 的 HD 包。** Switch 不设 `SRW64_ART_PACK`，HD 包由 `hd_pack::source()` 自己找（NRO 的 romfs，或 NRO 旁的 `hd/`）；`update::init` 读它旁边的 `hd.json`（Switch 版 HD 包也带）。MOD 管理的美术页到 0.5.5 为止漏了同一处，装好了也写「没有找到 HD 包」；2026-12-20 起也用 `hd_pack::source()`，显示实际选中的那份的位置。
- **实机验证（2026-10-30）。** 安卓 Seeker：标题询问、真官网 HTTPS、假 `latest.json`（file://，0.9.9／HD 9.9）的触屏通知与「关于」页、「下载页」开 Chrome、HTTP 404 与连接被拒的错误显示，都过。Switch（`/switch/Marchwind64-update` 单独文件夹，带 HD 1.2）：「关于」页检查读到官网 0.5.2、HD 行显示「已安装 HD 1.2」。Switch 未测标题询问（调试模式不问，代码与安卓共用）。
- **Switch 的状态文件。** Switch 走 `run_prepared` 启动，10-30 起它也设 `SRW64_UPDATE_STATE`（用户目录的 `update.json`），否则不会询问、也不留结果。
- **打开网页。** 安卓的 `SDL_OpenURL` 用系统浏览器；Switch 的 SDL 打不开网页，「下载页」等按钮失败时照常发通知给出网址（`update_open_failed`）。

## RecompLauncher 的安装步骤

2026-10-28 起 `/latest.json` 的 HD 包还有第二个读者：`srw64-gfx-host --prepare`（`src/host/hd_prepare.cpp`），RecompLauncher 安装游戏时无窗口运行，
按 `hd_offer()` 选出的包的 `url`／`sha256`／`bytes` 下载 HD 包装进用户目录。它用同一个 `SRW64_UPDATE_URL` 覆盖和同一个 User-Agent；`http_download` 是流式写文件的版本，
无大小上限、按「多久没有数据」超时。细节见 `docs/guide/release.md` 的 RecompLauncher 一节。

## 入口

| 入口 | 行为 |
| --- | --- |
| 设置「关于」页 | 链接行：官网（`/<语言>/`）、源代码、问题反馈（GitHub issues）。更新行：「检查更新」按钮与结果（尚未检查／正在检查／已是最新／有新版本 X（日期）／检查失败：原因），有新版时多「下载页」「更新说明」。「启动时检查更新」开／关。 |
| macOS 应用菜单 | 「关于 Marchwind64」改为打开设置的「关于」页（替换 SDL 的系统关于面板）；其后新增「检查更新…」：打开「关于」页并立即检查。Windows／Linux 没有菜单栏，用设置里的「关于」页。 |
| 标题画面 | 第一次停在标题（`intro::title_waiting()`）时，在设置面板的框里问一次「要在启动时检查是否有新版本吗？」：「检查」「不检查」，关闭（B／Esc）算「不检查」。之后在「关于」页改。调试会话（`SRW64_DEBUG`）、隐藏窗口运行（`SRW64_BACKGROUND`）和没有用户目录的运行不问。 |
| 「关于」页 HD 包行 | 已安装的 HD 版本（没有版本号的旧包、未安装各有一句），官网有更新的版本时多一句「有新版 HD X」，「下载 HD 包」按钮打开安装页的 HD 一节。 |
| 标题左下角 | 某次检查发现新版本后，版本号上方出现金色「新版本 X」，点它打开「关于」页并把焦点放在「下载页」。本程序升级到该版本或更新后自动消失。应用已是最新而 HD 包有新版时显示「HD 包新版本 X」，焦点放在「下载 HD 包」。 |

## 状态与文件

`update.json`（用户目录，启动器经 `SRW64_UPDATE_STATE` 传入，与 `presentation.json` 同目录）：

```json
{"schema": "srw64.update-check.v1", "automatic": true, "checked_at": 1791262005, "latest": { …上次读到的 latest.json… }}
```

- `automatic` 缺省＝还没回答过（会在标题问）。
- 开着时，启动后（界面初始化时）距 `checked_at` 满一天才检查；自动检查失败不显示错误，保留上次结果。手动检查无视间隔，失败显示原因。
- 存下的 `latest` 让标题提示在离线时也能显示。

## 实现

| 文件 | 内容 |
| --- | --- |
| `src/host/update_check.{hpp,cpp}` | 状态、后台线程（分离线程，状态对象不释放）、`update.json` 读写、`latest.json` 解析、`SDL_OpenURL` |
| `src/host/update_version.hpp` | 版本比较 `newer`（按数字段，`0.3.10 > 0.3.9`，后缀忽略）与网站语言；`tests/native_update.cpp` 测它 |
| `src/host/update_http.cpp` | Windows：WinHTTP（链接 `winhttp`）；Linux／Deck：运行时 `dlopen` 系统的 `libcurl.so.4`（不进打包闭包，缺了只是检查失败）；安卓：JNI 调 `UpdateHttp.java`；Switch：静态链接 `switch-curl`（`curl z`） |
| `src/host/macos/update_http_macos.mm` | macOS：`NSURLSession`（无界面） |
| `src/native/ui/frontend.cpp` | `about_rows`、`update_ask_panel`、`open_about`、标题提示 `home-update`、`update-*`／`about-link:*` 按钮 |
| `src/host/macos/app_menu.mm` | 「关于」改道与「检查更新…」 |

所有请求 15 秒超时、响应上限 1 MB。界面文字键在 `src/srw64_native/profile.py` 的 UI_KEYS（`update_*`、`update_hd_*`、`settings_update*`、`about_link_*`、`menu_about`、`menu_check_updates`）。

## 验证

- `tests/native_update.cpp`（根 CMake 的 `native-update`）：版本比较、网站语言与 `hd_newer`。`tests/test_hd_release.py` 的 `HdVersionTests`：摘要只随内容变、版本号末位加一。
- 2026-10-07 用独立小程序（`update_check.cpp`＋`update_http_macos.mm`，`SRW64_UPDATE_URL` 指向本地 `latest.json`，`SRW64_ART_PACK` 指向假的 `hd/art`）验证四种情况：没有版本号的包、较旧的包提示，同版本、没装 HD 不提示。
- 测试时用 `SRW64_UPDATE_URL` 指向别处（本地 `file://` 或本地服务器）；启动器会保留这个变量。2026-10-06 用独立小程序（只链接 `update_check.cpp`、`update_http_macos.mm`）在 macOS 上验证：本地 0.3.6 对 0.3.5 报新版、对 0.3.6 报已是最新、链接按语言取、`update.json` 写入；官网尚未部署时报「HTTP 404」；非 `latest.json` 的 200 响应报「not a release description」。
- 「关于」页排版：`tools/recomp/ui_audit/run_audit.py --only about`，三语四种尺寸无溢出。
- Windows、Linux 的 HTTP 只做了编译层面的检查（Linux 分支在 macOS 上 `-fsyntax-only`），要在 CI 产物或真机上确认。
