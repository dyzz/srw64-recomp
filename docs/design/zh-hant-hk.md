# 繁体中文的香港版（zh-Hant-HK）

2026-11-27。现有的繁体中文（zh-Hant，见 [srw64-zh-hant 的做法](../../tools/translation/make_zh_hant.py)）是台湾的用字、用语和译名。这次加香港版。

## 1. 用户定的事（2026-11-27）

- **做进游戏**，随下一个版本发布，不做成语言包 MOD。
- **底层是独立语言 `zh-Hant-HK`，界面上是繁体中文的两个地区**，不像两种语言：语言列表只有一个「繁體中文」，下面再选「台灣／香港」。
- **译名参考机战 Z 的港台成果**（srwz-zh 仓库里 zh-hant 配置下的港台专名表、用语规则表、港字形表）。
- **字体沿用 HarmonyOS Sans TC**，不另加香港字形的字体。

## 2. 界面

- **设置 › 一般**：「语言」一行有五个按钮（日本語、简体中文、繁體中文、English、한국어）。阅读繁中时，下面多一行「地區：台灣｜香港」（词条 `settings_region`、`region_tw`、`region_hk`）。点「繁體中文」时，进入上次选的地区。
- **菜单栏的语言菜单**（Mac、Windows）：「繁體中文」是一个子菜单，里面是台灣、香港两项，当前地区打勾。
- **F7、手柄语言键**：一次换一种语言，繁中只经过当前选的那个地区。
- **记住地区**：设置文件里存 `regions: {"zh-Hant": "zh-Hant-HK"}`，切到别的语言再切回来，下次启动后也一样。
- **首次启动**：系统语言是香港、澳门（zh-HK、zh-MO、zh-Hant-HK，脚本是 Hans 的除外）时用港版；台湾、Hant 用台版。Steam 只有一个 tchinese，Switch 没有香港代码，这两处都用台版。
- **RecompLauncher 的语言列表**：它只能平铺，所以写成「繁體中文（台灣）」「繁體中文（香港）」两项，挨在一起。
- **启动前的提示**（选 ROM、显卡失败、存档同步、重复启动）：港版用台版的文字。

## 3. 目录与退回

- `content/locales/zh-Hant.json` 加 `"region": "TW"`；`content/locales/zh-Hant-HK.json` 写 `"fallback": "zh-Hant", "region": "HK"`，**只存与台版不同的界面词条和数据条目**。
- `content/dialogue/zh-Hant-HK/` 也只存与台版不同的台词条目；宿主先铺台版的台词文件，再铺港版的（与韩文在英文之上相同，`native_dialogue.cpp load_text`；主机版 `console_data.cpp` 同样处理）。
- 退回链：`zh-Hant-HK → zh-Hant → zh-Hans → ja`（`localization::fallbacks`）。排版按台版（`style()` 是 `zh-Hant`），字体、章节标题卡毛笔字、世界地图名牌（繁中本来就用简体名牌）都跟台版。
- **地区的定义**：一个带 `region` 的语言，退回到另一个带 `region` 的语言，就是它的一个地区（`localization::family/region/regions/chosen_region/language_options`，`catalog.cpp`）。语言包不能退回到港版。
- 图鉴的特殊名字（`library-names.json`）加 `zh-Hant-HK`，查不到时用台版那一条。

## 4. 港版文字怎么来

照机战 Z 的做法，**不经过台版的 s2twp 台湾用词**，从简中直接派生（`src/srw64_native/zh_hant_hk.py`）：

1. **专名**：`content/translation/zh-Hant-HK/names.json`，与台版专名表一一对应（按日文名）。依据（`basis`）：
   - `srwz`：机战 Z 已定的港名；
   - `hk_dub`／`hk_release`／`hk_common`：这次调研的结果（TVB／亚视港配、香港官方如 hk.gundam-official.com、香港常用如维基 zh-hk 转换）；
   - `derived`：台版名字里套上已知港名与作品名（Z鋼彈 → Z高達）；
   - `tw`／`keep_tw`：没找到香港写法，沿用台版名字的港字形。
2. **用语**：`regional.json` 的 `terms`。机战 Z 的 45 条（高达 高達、机器人 機械人、导弹 導彈 等，部分只在日文含某词时生效），加上我们补的 `group: srw64` 规则（界面、电脑用语：窗口 視窗、手柄 手掣、分辨率 解像度 等）。
3. **字形**：OpenCC s2tw（只转字形）后，按 `regional.json` 的 `characters` 换成香港字形（說→説、裡→裏、著→着 等，机战 Z 人工挑过的 27 组）。
4. **章节标题卡**：毛笔字体是台版标题的子集，缺的港字形（啓、衞、裏）在标题里保留台版字形，和机战 Z 的贴图沿用台湾字形一样。
5. 引号用「」『』，与台版一样。
6. **OpenCC 选错字**（2026-11-28 加）：一简对多繁的字（只 隻、干 乾/幹、里 裡、发 髮、别 彆、出 齣、回 迴、复 覆），OpenCC 按自己的词组表选字，会把句子切错（总是只能→總是隻能、资料里根本 里“根”成了人名）或把音译名里的 里 当成 裡。`content/translation/zh-Hant/phrases.json` 列出这些词的正确写法，台港共用（港版再套港字形）：
   - `phrases`：在专名之后、OpenCC 之前锁住（只能、干得、组织里、弗里德、乞力马扎罗 等）；
   - `guard`：在专名之前锁住，防止专名把另一个名字切开（迪斯盖亚 不是“迪斯”加台版的 盖亚）；
   - `dialogue_guard`：只在台词里、专名之前锁住，让同时是游戏术语的常用词在叙述里保持原词（集中火力不变成 專注火力）；
   - `dialogue_words`：只对台版台词生效，s2twp 在界面里对、在叙述里错的词（设置 設置、保存、支持）。
   港版另外把简中原有的“著”锁住（简中的著只读 zhù：显著、著），不让港字形把它换成“着”。`import_srwz_hk.py` 不再对已经是繁体的台版名再跑一次 s2tw（奇里 曾被写成 奇裏、岩浆兽 写成 巖漿獸、游击队员 写成 遊擊隊員），没有台版名的行取台版转换器写出的名字。

**工具**：

- `tools/translation/import_srwz_hk.py --srwz <srwz-zh 目录>`：从机战 Z 重新导入（2026-11-29 改）。
  - **默认只读预览**，加 `--write` 才写入；`--report <文件>` 把完整差异写成 JSON。
  - **读的是提交**：用 `--rev`（默认 HEAD）指定的提交里的三个表文件，不读工作区。记下的提交号、提交时间和文件哈希都对应读到的内容；srwz-zh 工作区有未提交修改时，预览会提示一句。
  - **重算范围**：`srwz/derived/tw` 行重算；调研过、用户定过的行（其他 basis）保留；`srw64` 用语保留。
  - **预览分四类**：
    - 不变（unchanged）：名字没变，`checked/alt/note` 原样保留。
    - 自动派生（derived）：没人看过的行换了新名字，直接写入。
    - 需要重审（review）：看过的行（有 `checked/alt/note`）要换新名字。写入时去掉顶层的 `checked`，把旧名和当时的 `checked/alt/note` 收进 `review`，所以新名字不会顶着旧审核日期。人工看过后补 `checked`、删掉 `review`；再导入时如果名字回到 `review.was`，审核记录自动恢复。
    - 上游冲突（conflict）：保留行在机战 Z 里叫法不同，或我们的 `srw64` 规则和机战 Z 的规则管同一个词。一律保留我们的。
  - **拒绝写入**：会丢掉保留行或看过的行（它的日文不再是台版专名）时拒绝写入，`--allow-lost` 才写。
  - **派生规则**：派生专名套用地区用语时，和转换器用同一个判断 `zh_hant_hk.fires`：要有 `jp` 里的词，不能有 `jp_not` 里的词。原来派生不看 `jp_not`，franchise 规则也跳过 `jp`。
  - **典型流程**：
    1. 预览：`PYTHONPATH=src:tools .venv/bin/python tools/translation/import_srwz_hk.py --srwz ~/Super-Robot-Wars-Z/srwz-zh --report /tmp/hk-import.json`
    2. 看 review/conflict；确认后同一条命令加 `--write`。
    3. 运行 `make_zh_hant.py` 和 `make_zh_hant.py --check`。
    4. 运行测试 `tests/test_import_srwz_hk.py`（不需要 ROM）。
- `tools/translation/make_zh_hant.py`：同时写出台版和港版（港版只写差异），并更新 `library-names.json` 与 `src/host/library_names_table.hpp`。改简中或译名表后重跑。

## 5. 字体覆盖

HarmonyOS Sans TC 缺香港字形（説、着、温、脱、户、悦、啓、衞 等），游戏文字和共享界面都会接着用 HarmonyOS Sans SC 显示这些字。两者设计一致，不会出现方框。

## 6. 待定

- **译名审核已定（2026-12-15，用户委托 Claude 定）。** 原则：机战 Z 港版已定的跟它；其余取香港官方现行叫法；港配中式人名只用在机战 Z 没有的作品上；依据不足的不用。审核页 https://claude.ai/artifact/9h6C8fNnQPhon2By3bcE3d 留作出处记录。
  - 总体：港配中式人名保持现状（超力電磁俠、六神合體 用，三一、魔神系按机战 Z 不用）；0079 机体用 TVB 旧名；口径一律写「毫米」（原先漏掉的 11 条已补）；括号里的搭档名用简称（（萬能俠）（萬能俠2號）（量產2號）），全名在图鉴详情页被截掉。
  - 改动的译名（`basis: decided`，行内 note 记了原值）：バズーカ 一族作「火箭筒」（机战 Z 港版）；ビット 与 ファンネル 同作「浮游砲」（ローゼスビット 玫瑰浮游圓錐砲、レフレクタービット 反射浮游砲、ビットガン 浮游砲）；アクティブカノン、バルカンファランクス 的 砲 改 炮；マスターアジア 作「東方不敗亞洲盟主」（台词里一直叫東方不敗）；シャピロ 用回「夏比羅」（港配「扎比」只凭配音员对上）。其余 93 条备选都保持现用名。
  - 用语 23 条全部采用，只有「设备」收窄：只在「这台设备」「连接的设备」「设备驱动」里作 裝置，台词里的基地、研究设备保持 設備。
  - 排版审计（`run_audit.py --only 'zh-Hant-HK$'`）：改短后合体技名字不再被截；图鉴详情页（Deck 特大）名字后的 P／MAP 标记仍有 10–16 dp 被截，台版同样，属页面本身。
- 实机验证：设置页的地区行、菜单子菜单、F7、记住地区、首次启动按系统地区选择。
- 官网没有香港版页面；`frontend.cpp` 里的官网链接按台版（`tw`）。
