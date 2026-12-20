-- mod-zh-misc / B8 杂项域 —— 世界库建表
-- 本文件目标库: **世界库 acore_world**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_world < mod_zh_misc_world.sql
--
-- ⚠️ 必须带库名(见 CONVENTIONS.md §2.3)。
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md §1.1 / §4.5。
--
-- 本文件含四张表:
--   序位 67 `__全服提示`        —— 全服提示配置
--   序位 69 `__抢答`            —— 抢答题库
--   序位 72 `_任务`             —— 任务增强配置(传送坐标 + 交任务随机奖励)
--   序位 72 `_任务_随机配置`    —— 随机任务池(加权抽取)
-- ==================================================================================================
-- 序位 67 ServerAnnounce(全服提示) —— `__全服提示`
-- ==================================================================================================
-- 旧核心 `ServerAnnounce::Load()`(`Custom/ServerAnnounce/ServerAnnounce.cpp:13-15`)是双分支:
--     中文分支 `SELECT 物品或物体ID,动作类型,提示位置,提示文本 FROM __全服提示`
--     英文分支 `SELECT entry,flag,announceType,text FROM _server_announce`
--              (走 CONFIG_ZHCN_DB; 对照登记 = CONVENTIONS.md §4.5)
-- 线上跑在中文分支下 ⇒ `__全服提示` 就是**线上真实表名**,
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。
-- 英文表 `_server_announce` 不迁移(线上未使用, 与序位 37 `__招募` / 60 `__玩家掉落` /
-- 61 `__自定义阵营` 同一判据)。
--
-- 内容 = 运维手工配置(按"物品/物体 entry + 动作类型"配置一条全服提示文案),
-- **无法由线上 dump 复原** ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE
-- (线上表已存在时本语句是空操作, 真实结构不受影响)。
--
-- ⚠️ 列名与列序必须与 ServerAnnounce.cpp 的 SELECT 逐字一致(verify_module.py 第 [6] 项双向核对):
--     `SELECT `物品或物体ID`,`动作类型`,`提示位置`,`提示文本` FROM `__全服提示``
--    旧核心的 SELECT 没有反引号, 这里两边都加上(表名/列名本身一字未改)。
--
-- ⚠️ **不设 PRIMARY KEY —— 这是刻意的, 不是遗漏**。
--    代码侧语义是"同一 (物品或物体ID, 动作类型) 可以配**多行**, 逐行都播报"
--    (旧核心 `Announce()` 遍历整个 vector, 命中就发; 新实现 `FindLocked()` 同样返回全部命中行)。
--    若指定 `PRIMARY KEY (物品或物体ID, 动作类型)` 会建出"重复行直接报错"的约束,
--    与代码语义**不一致**(且线上表已存在, 本语句对线上是空操作, 真实约束不受影响)。
--    与序位 60 `__玩家掉落` / 61 `__自定义阵营` 同一判据。
--
-- ⚠️ 每列语义(判据 = 旧 `ServerAnnounce.h:1-7 struct ServerAnnounceTemplate` 与 `Announce()`):
--     物品或物体ID = 触发源的 entry。`动作类型 = 0` 时是 **gameobject** 的 entry;
--                    `1 / 2` 时是 **item** 的 entry;
--                    `3`(生物刷新)时是 **creature** 的 entry —— 该类型本模块**不迁移**, 见下。
--     动作类型     = 0 = 玩家打开该 gameobject 的拾取界面;
--                    1 = 玩家打开该物品(容器 / 可拾取物);
--                    2 = 玩家获得该物品;
--                    3 = 生物刷新(**本模块不迁移** —— 新核心没有等价触发点, 逐条留证见
--                        modules/mod-zh-misc/src/ServerAnnounce/ServerAnnounce.cpp 文件头 (5);
--                        线上若配了 3 的行, 本模块读进来但**永远不会触发**)。
--     提示位置     = 玩家触发型(0/1/2): 0 = 左下角系统消息, 1 = 屏幕中间。
--                    ⚠️ 生物刷新型(3)在旧核心是**另一套语义**(0 = 全服聊天框 / 1 = 屏幕上方 /
--                       3 = 两者都发), 因该型不迁移故不在此列; 其余取值代码侧**静默不发**。
--     提示文本     = 文案模板。可含至多 **2 个 `%s`**, 依次替换为
--                    「触发者显示名」与「物品/物体名(物品带品质色链接)」;
--                    `%%` 输出一个字面 `%`; 其它 `%x` 原样保留
--                    (⚠️ 旧核心把本列当 printf 格式串用 ⇒ 写 `%d` / `%n` 会触发未定义行为;
--                       新实现只认 `%s`, 见 ServerAnnounce.cpp 文件头缺陷 (b))。
--
-- ⚠️ 触发者显示名受 `__通用配置` 的 `ST_SEVER_ANNOUNCE`(= 56, "世界公告刷屏配置")开关影响,
--    与旧核心同源(旧 `sCF->GetPlayerTotalName(player, sSwitch->GetFlag(ST_SEVER_ANNOUNCE))`)。
-- ==================================================================================================

-- 全服提示配置: 按"物品或物体ID + 动作类型"逐行配置(旧核心 `Custom/ServerAnnounce/`)。
CREATE TABLE IF NOT EXISTS `__全服提示` (
    `物品或物体ID` INT UNSIGNED     NOT NULL DEFAULT 0  COMMENT '触发源 entry(gameobject / item / creature, 由 动作类型 决定)',
    `动作类型`     TINYINT UNSIGNED NOT NULL DEFAULT 0  COMMENT '0=打开gameobject 1=打开物品 2=获得物品 3=生物刷新(本模块不迁移)',
    `提示位置`     TINYINT UNSIGNED NOT NULL DEFAULT 0  COMMENT '0=左下角系统消息 1=屏幕中间(其余取值静默不发)',
    `提示文本`     VARCHAR(255)     NOT NULL DEFAULT '' COMMENT '文案模板, 可含至多 2 个 %s(触发者名 / 物品或物体名)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-misc 序位 67: 全服提示配置(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 69 QuickResponse(抢答) —— `__抢答`
-- ==================================================================================================
-- 旧核心 `QuickResponse::Load()`(`Custom/QuickResponse/QuickResponse.cpp:16-18`)是双分支:
--     中文分支 `SELECT 奖励模板ID,问题文本,正确选项,选项A,选项B,选项C,选项D FROM __抢答`
--     英文分支 `SELECT rewId,question,correctAnswer,answerA,answerB,answerC,answerD FROM _quick_response`
--              (走 CONFIG_ZHCN_DB; 对照登记 = CONVENTIONS.md §4.5)
-- 线上跑在中文分支下 ⇒ `__抢答` 就是**线上真实表名**,
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。
-- 英文表 `_quick_response` 不迁移(线上未使用, 与序位 37 / 60 / 61 / 67 同一判据)。
--
-- 内容 = 运维手工配置(一行一题, 由 `QuickResponse::Announce()` 随机抽一题全服播报),
-- **无法由线上 dump 复原** ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE
-- (线上表已存在时本语句是空操作, 真实结构不受影响)。
--
-- ⚠️ 列名与列序必须与 QuickResponse.cpp 的 SELECT 逐字一致(verify_module.py 第 [6] 项双向核对):
--     `SELECT `奖励模板ID`,`问题文本`,`正确选项`,`选项A`,`选项B`,`选项C`,`选项D` FROM `__抢答``
--    旧核心的 SELECT 没有反引号, 这里两边都加上(表名/列名本身一字未改)。
--
-- ⚠️ **不设 PRIMARY KEY —— 这是刻意的, 不是遗漏**。
--    代码侧语义是"每一行都是一道独立的题, 全部参与随机抽取"
--    (旧核心 `Anounce()` 在整个 vector 上 `urand(0, len-1)`; 新实现直接取下标)。
--    没有自然键: 两行题目文本相同也只是让该题被抽中的概率翻倍, 不构成"重复数据"。
--    与序位 60 `__玩家掉落` / 61 `__自定义阵营` / 67 `__全服提示` 同一判据。
--
-- ⚠️ 每列语义(判据 = 旧 `QuickResponse.h:1-10 struct QuickResponseTemplate` 与 `Anounce()`):
--     奖励模板ID = 答对后发放的奖励模板 id, 走 framework 接缝 `sRew->Rew(player, rewId)`
--                  (`mod-zh-framework/src/Reward/Reward.h:72`)。`0` 视为无效模板(不发奖)。
--     问题文本   = 题干, 播报为 `|cFFFF1717[抢答]|r <问题文本>`。
--     正确选项   = 单个**大写**字母 `A` / `B` / `C` / `D`。
--                  ⚠️ 必须大写: 玩家的作答在比较前会被转成大写(`ToUpper`), 而这一侧不转
--                     ⇒ 配成小写 `a` 会**永远不匹配**(旧核心同样如此, 本模块保持同一行为,
--                     不擅自改数据契约 —— 改了等于静默改变发奖结果)。
--     选项A..D   = 四个选项的显示文本。**空串 = 该选项不播报**
--                  (旧核心逐个 `if (!answerX.empty())`; 新实现同判据)。
--                  ⚠️ 代码**不校验** `正确选项` 与这四个选项的一致性:
--                     若 `正确选项 = 'A'` 而 `选项A` 为空, 该题仍可被答对(只是玩家看不到 A 的内容)。
--                     这是旧核心的既有行为, 属**运营数据自洽性**问题, 不在迁移范围内改动。
-- ==================================================================================================

-- 抢答题库: 一行一题(旧核心 `Custom/QuickResponse/`)。
CREATE TABLE IF NOT EXISTS `__抢答` (
    `奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0  COMMENT '答对后发放的奖励模板 id(走 sRew->Rew; 0 = 无效模板)',
    `问题文本`   VARCHAR(255) NOT NULL DEFAULT '' COMMENT '题干, 播报为 |cFFFF1717[抢答]|r <问题文本>',
    `正确选项`   VARCHAR(8)   NOT NULL DEFAULT '' COMMENT '单个大写字母 A/B/C/D(小写永远不匹配)',
    `选项A`      VARCHAR(255) NOT NULL DEFAULT '' COMMENT '选项 A 的显示文本(空串 = 不播报该选项)',
    `选项B`      VARCHAR(255) NOT NULL DEFAULT '' COMMENT '选项 B 的显示文本(空串 = 不播报该选项)',
    `选项C`      VARCHAR(255) NOT NULL DEFAULT '' COMMENT '选项 C 的显示文本(空串 = 不播报该选项)',
    `选项D`      VARCHAR(255) NOT NULL DEFAULT '' COMMENT '选项 D 的显示文本(空串 = 不播报该选项)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-misc 序位 69: 抢答题库(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 72 Quest(任务增强) —— `_任务` / `_任务_随机配置`
-- ==================================================================================================
-- 旧核心 `QuestMod::Load()`(`Custom/Quest/QuestMod.cpp:18-47`)是**双分支**:
--     中文分支 `SELECT 任务ID,接受任务需求模板ID,是否消耗需求,任务传送坐标ID,
--                       随机奖励模板ID1..4,随机奖励几率1..4 FROM _任务`
--              `SELECT 任务ID,接到几率 FROM _任务_随机配置`
--     英文分支 `SELECT questId,reqId,desReq,telePosId,randomRewId1..4,rewChance1..4 FROM _quest_mod`
--              `SELECT questId,chance FROM _quest_random`
--              (走 CONFIG_ZHCN_DB; 对照登记 = CONVENTIONS.md §4.5 的 `_任务` / `_任务_随机配置` 两行)
-- 线上跑在中文分支下 ⇒ `_任务` / `_任务_随机配置` 就是**线上真实表名**,
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。
-- 英文表 `_quest_mod` / `_quest_random` 不迁移(线上未使用, 与序位 37 / 60 / 61 / 67 / 69 同一判据)。
--
-- 内容 = 运维手工配置(哪些任务给传送点 / 哪些任务给随机奖励 / 随机任务池的权重),
-- **无法由线上 dump 复原** ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE
-- (线上表已存在时本语句是空操作, 真实结构不受影响)。
--
-- ⚠️ 列名与列序必须与 QuestMod.cpp 的 SELECT **逐字一致**(verify_module.py 第 [6] 项双向核对)。
--    `_任务` 的 SELECT **刻意省略**了前两列(无消费者, 见下) ⇒ 剩余列是建表列序的
--    **有序子序列**, 第 [6] 项明确允许这种写法。
--
-- ★★ 本序位**补了两个主键** —— 旧核心这两张表线上**没有主键**(旧核心自己也没建 DDL)。
--    判据: 两表的自然键都是 `任务ID`(一个任务一份配置), 而旧核心用
--    `std::unordered_map::insert`(重复键**静默保留先出现的行**)。补主键后:
--      (1) 重复行在导入阶段就报错, 不再静默丢配置;
--      (2) 与 QuestMod.cpp 的 `loadedMod[questId] = temp`(后行覆盖)语义一致。
--    与序位 60 / 61 / 67 / 69 的"刻意不设主键"**不矛盾**: 那几张表本来就没有自然键
--    (`__全服提示` 允许同键多行、`__抢答` 一行一题), 这里 `任务ID` 是**真**自然键。
--
-- ⚠️ 每列语义(判据 = 旧 `QuestMod.h:5-12 struct QuestModTemplate` 与三个消费函数):
--     任务ID            = 目标任务 id(`quest_template.entry`)。主键。
--     接受任务需求模板ID = 【**本模块无消费者**】旧核心用它做"接任务前需求门槛"
--                        (`Player::CanAddQuest` 顶部 `sReq->Check`)。新核心 `Player::CanAddQuest`
--                        **没有任何脚本钩子**(函数体内一处 `sScriptMgr->` 都没有) ⇒ 定案不迁移。
--                        该列保留是为了与线上表逐字一致(改了列序会让运维侧的对表工具对不上),
--                        值填什么都不影响行为。运营替代方案见 QuestMod.cpp 文件头 (3)。
--     是否消耗需求       = 【**本模块无消费者**】同上, 配合上一列使用。0 / 1。
--     任务传送坐标ID     = framework `_模板_坐标` 的坐标模板 id(走 `sCustomScript->GetCoord`)。
--                        `0` = 该任务**不提供**传送(不参与任务传送子菜单; 菜单只列出
--                        "进行中且此列非 0"的任务)。
--     随机奖励模板ID1..4 = 交任务时按**对应几率**逐条掷骰, 命中即 `sRew->Rew(player, 模板ID)`
--                        (framework `_模板_奖励`)。`0` = 该条不掷(`Reward.h:72` 对 `rewId == 0`
--                        直接 return)。四条**互相独立**, 可以同时命中多个。
--     随机奖励几率1..4   = 百分数(1..100), 与同序号的模板 ID 配对。
--                        `urand(1, 100) <= 几率` 即命中; `0` = 永不命中, `>= 100` = 必中。
--     接到几率           = 【`_任务_随机配置` 的列】**权重, 不是百分数** ——
--                        代码侧先求和 `sum`, 再 `frand(0, sum)` 落在哪一段就抽中哪一条
--                        (旧 `QuestMod.cpp:218-235`)。因此填 `1` / `10` / `100` 表示**相对**权重,
--                        不必加起来等于 100。`0` 权重 = 永不抽中(但仍占一个候选名额)。
--                        该表只装"任务模板存在"的候选行; 玩家已领过(QUEST_STATUS_REWARDED)的
--                        会被**跳过**、进行中的会**占名额**, 见 QuestMod.cpp 的 AddRandomQuest。
-- ==================================================================================================

-- 任务增强配置: 一行一个任务(旧核心 `Custom/Quest/QuestMod.cpp`)。
CREATE TABLE IF NOT EXISTS `_任务` (
    `任务ID`             INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '目标任务 id(quest_template.entry), 主键',
    `接受任务需求模板ID` INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '【无消费者】接任务前需求模板 id(新核心无钩子, 定案不迁移)',
    `是否消耗需求`       TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '【无消费者】接任务时是否消耗该需求(同上)',
    `任务传送坐标ID`     INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT 'framework _模板_坐标 的坐标 id; 0 = 不提供传送',
    `随机奖励模板ID1`    INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '交任务随机奖励 1 的奖励模板 id(0 = 不掷)',
    `随机奖励模板ID2`    INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '交任务随机奖励 2 的奖励模板 id(0 = 不掷)',
    `随机奖励模板ID3`    INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '交任务随机奖励 3 的奖励模板 id(0 = 不掷)',
    `随机奖励模板ID4`    INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '交任务随机奖励 4 的奖励模板 id(0 = 不掷)',
    `随机奖励几率1`      INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '奖励 1 的命中百分数(1..100; 0 = 永不, >=100 = 必中)',
    `随机奖励几率2`      INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '奖励 2 的命中百分数(1..100; 0 = 永不, >=100 = 必中)',
    `随机奖励几率3`      INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '奖励 3 的命中百分数(1..100; 0 = 永不, >=100 = 必中)',
    `随机奖励几率4`      INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '奖励 4 的命中百分数(1..100; 0 = 永不, >=100 = 必中)',
    PRIMARY KEY (`任务ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-misc 序位 72: 任务增强配置(旧核心中文分支表名, 零迁移)';

-- 随机任务池: 一行一个可被"随机任务"功能抽到的任务。
CREATE TABLE IF NOT EXISTS `_任务_随机配置` (
    `任务ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '候选任务 id, 主键',
    `接到几率` FLOAT        NOT NULL DEFAULT 0 COMMENT '加权抽取的权重(不是百分数; 0 = 永不抽中)',
    PRIMARY KEY (`任务ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-misc 序位 72: 随机任务池(旧核心中文分支表名, 零迁移)';

