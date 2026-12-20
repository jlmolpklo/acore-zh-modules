-- mod-zh-pvp / B7 PVP 域 —— 世界库建表
-- 本文件目标库: **世界库 acore_world**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_world < mod_zh_pvp_world.sql
--
-- ⚠️ 必须带库名(见 CONVENTIONS.md §2.3)。
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md §1.1 / §4.5。
--
-- ==================================================================================================
-- 序位 60 PlayerLoot(PVP 掉落) —— `__玩家掉落`
-- ==================================================================================================
-- 旧核心 `PlayerLoot::Load()`(`Custom/PlayerLoot/PlayerLoot.cpp:6-27`)是双分支:
--     中文分支 `SELECT 物品ID,掉落数量,掉落几率,是否禁止银行掉落,是否禁止背包掉落 FROM __玩家掉落`
--     英文分支 `SELECT entry,lootCount,chance,banBank,banBag FROM _pvp_killed_loot`
--              (走 CONFIG_ZHCN_DB; 对照登记 = CONVENTIONS.md §4.5)
-- 线上跑在中文分支下 ⇒ `__玩家掉落` 就是**线上真实表名**,
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。
-- 英文表 `_pvp_killed_loot` 不迁移(线上未使用, 与序位 37 `__招募` 的处理一致)。
--
-- 内容 = 运营手工配置(按物品 entry 配置"PVP 击杀后从死者身上转移该物品"的规则),
-- **无法由线上 dump 复原** ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE
-- (线上表已存在时本语句是空操作)。
--
-- ⚠️ 列名与列序必须与 PlayerLoot.cpp 的 SELECT 逐字一致(apps/verify_module.py 第 [6] 项双向核对):
--     `SELECT 物品ID,掉落数量,掉落几率,是否禁止银行掉落,是否禁止背包掉落 FROM __玩家掉落`
--    旧核心的 SELECT 没有反引号, 这里建表时加上(表名/列名本身一字未改)。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL(全仓 grep 无 CREATE TABLE), 且它是
--    "运营手工维护的少量配置行"。代码侧语义是"重复 物品ID 先到先得"(旧核心 `map::insert` /
--    新实现 `emplace` 同语义) ⇒ 凭空指定 PRIMARY KEY(物品ID) 会建出"重复行直接报错"的
--    约束, 与代码语义不完全一致, 故**不设 PRIMARY KEY**(与序位 37 `__招募` 同一判据);
--    线上表已存在, 本语句对线上是空操作, 真实约束不受影响。
--
-- ⚠️ 每列语义(判据 = 旧 `PlayerLootTemplate`, `PlayerLoot.h:4-10` 与 `GetLootInfo()`):
--     物品ID           = 物品 entry(掉落物);
--     掉落数量         = 单次转移的数量上限(实际转移 = min(死者持有量, 本值));
--     掉落几率         = 百分数, 旧核心判据 roll_chance_f(逐候选物品掷点, 见 PlayerLoot.cpp);
--     是否禁止银行掉落 = 非 0 ⇒ 银行本体/银行袋里的该物品不参与候选与计数;
--     是否禁止背包掉落 = 非 0 ⇒ 背包/随身包/钥匙环/代币页的该物品不参与候选与计数;
--                        (装备栏恒参与, 旧核心如此)
-- ==================================================================================================

-- PVP 掉落配置: 按物品 entry 逐行配置(旧核心 `Custom/PlayerLoot/`)。
CREATE TABLE IF NOT EXISTS `__玩家掉落` (
    `物品ID`             INT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '物品 entry(掉落物)',
    `掉落数量`           INT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '单次转移的数量上限(实际 = min(死者持有量, 本值))',
    `掉落几率`           FLOAT         NOT NULL DEFAULT 0 COMMENT '百分数(旧核心判据 roll_chance_f, 逐候选物品掷点)',
    `是否禁止银行掉落`   INT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '非 0 = 银行里的该物品不参与掉落',
    `是否禁止背包掉落`   INT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '非 0 = 背包/随身包/钥匙环里的该物品不参与掉落(装备恒参与)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-pvp 序位 60: PVP 掉落配置(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 61 Faction(自定义阵营 / "门派") —— `__自定义阵营`
-- ==================================================================================================
-- 旧核心 `Faction::Load()`(`Custom/Faction/Faction.cpp:19-25`)是双分支:
--     中文分支 `SELECT 自定义阵营ID, 自定义阵营名称, 菜单文本, 加入阵营奖励模板ID, 名字后缀,
--                       退出阵营需求模板ID FROM __自定义阵营`
--     英文分支 `SELECT faction, name, gossipText, rewId, suffix, quitReqId FROM _faction`
--              (走 CONFIG_ZHCN_DB; 对照登记 = CONVENTIONS.md §4.5)
-- 线上跑在中文分支下 ⇒ `__自定义阵营` 就是**线上真实表名**,
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。
-- 英文表 `_faction` 不迁移(线上未使用, 与序位 37 `__招募` / 序位 60 `__玩家掉落` 同一判据)。
--
-- 内容 = 运营手工配置(若干"门派"的定义行), **无法由线上 dump 复原**
-- ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE(线上表已存在时本语句是空操作)。
--
-- ⚠️ 列名与列序必须与 Faction.cpp 的 SELECT 逐字一致(verify_module.py 第 [6] 项双向核对):
--     0 自定义阵营ID / 1 自定义阵营名称 / 2 菜单文本 / 3 加入阵营奖励模板ID
--     4 名字后缀     / 5 退出阵营需求模板ID
--    旧核心的 SELECT 没有反引号, 这里建表时加上(表名/列名本身一字未改)。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL, 且它是"运营手工维护的少量配置行"。
--    代码侧语义是"重复 自定义阵营ID 先到先得"(旧核心 `map::insert` / 新实现 `emplace` 同语义)
--    ⇒ 凭空指定 PRIMARY KEY(自定义阵营ID) 会建出"重复行直接报错"的约束, 与代码语义不完全一致,
--    故**不设 PRIMARY KEY**(与序位 60 `__玩家掉落` / 序位 37 `__招募` 同一判据);
--    线上表已存在, 本语句对线上是空操作, 真实约束不受影响。
--
-- ⚠️ 隐含约束(配表时注意, 旧核心同样存在): **自定义阵营ID 必须落在 1 .. 999** 内。
--    原因见 Faction.h 的"gossip action 空间布局" —— 选择层的 action 是 `1000 + 门派ID`,
--    ID >= 1000 会让它跨进确认层的值域(2000 + x)而被误判。
--
-- ⚠️ 每列语义(判据 = 旧 `Faction.h:1-8 struct FactionTemplate` 与各取值口):
--     自定义阵营ID       = 门派 ID(action 编码的偏移量, 见上一条);
--     自定义阵营名称     = 菜单上的门派名(GET 的 `GetName`; 也是需求文案里的门派名);
--     菜单文本           = 进入某门派条目后, 子菜单首条显示的说明文字(`GetGosstipText`);
--     加入阵营奖励模板ID = 加入时发放的 `_模板_奖励` ID(0 = 不发; `Rew(player, 0)` 是 no-op);
--     名字后缀           = 加入后挂在角色名后的后缀(**照读不显示**: 序位 73 CharNameMod 已定案不可表达);
--     退出阵营需求模板ID = 退出时校验并扣除的 `_模板_需求` ID(0 = 无门槛)。
-- ==================================================================================================

-- 自定义阵营(门派)配置: 每个门派一行(旧核心 `Custom/Faction/`)。
CREATE TABLE IF NOT EXISTS `__自定义阵营` (
    `自定义阵营ID`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '门派 ID(gossip action 偏移量; 必须 < 1000, 见 Faction.h)',
    `自定义阵营名称`       VARCHAR(255) NOT NULL DEFAULT '' COMMENT '门派名(菜单显示 + 需求文案)',
    `菜单文本`             VARCHAR(255) NOT NULL DEFAULT '' COMMENT '子菜单首条的说明文字',
    `加入阵营奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '加入时发放的 `_模板_奖励` ID(0 = 不发)',
    `名字后缀`             VARCHAR(255) NOT NULL DEFAULT '' COMMENT '加入后挂在角色名后的后缀(照读不显示; 序位 73 已定案不可表达)',
    `退出阵营需求模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '退出时校验并扣除的 `_模板_需求` ID(0 = 无门槛)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-pvp 序位 61: 自定义阵营(门派)配置(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 62 GvgSys(公会战) —— `_活动_公会战`
-- ==================================================================================================
-- 旧核心 `GvgSys::LoadgvgSys()`(`Custom/GvgSys/GvgSys.cpp:129-137`)只有一条查询、
-- **没有** CONFIG_ZHCN_DB 中英分支(表名直接写中文):
--     SELECT id,mapid,m_x,m_y,m_z,m_o,min_x,max_x,min_y,max_y,min_z,max_z,areaids,itemid
--     FROM _活动_公会战
-- ⇒ `_活动_公会战` 就是**线上真实表名**(CONVENTIONS.md §4.6 的"只有中文名"12 张之一),
--   本模块沿用中文表名、**零迁移**、不改名、不 DROP。
--
-- 内容 = 运营手工配置(战场定义 / 双方出生点 / 攻城方随机传送点 / 每日收益物品),
-- **无法由线上 dump 复原** ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE
-- (线上表已存在时本语句是空操作)。
--
-- ⚠️ 列名与列序必须与 GvgSys.cpp:`Load()` 的 SELECT 逐字一致(verify_module.py 第 [6] 项双向核对):
--     0 id / 1 mapid / 2 m_x / 3 m_y / 4 m_z / 5 m_o
--     6 min_x / 7 max_x / 8 min_y / 9 max_y / 10 min_z / 11 max_z / 12 areaids / 13 itemid
--    旧核心的 SELECT 没有反引号, 这里建表时加上(表名/列名本身一字未改)。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL, 且它是"运营手工维护的少量配置行"。
--    代码侧语义是"重复 id 先到先得"(旧核心 `map::insert` / 新实现 `emplace` 同语义)
--    ⇒ 凭空指定 PRIMARY KEY(id) 会建出"重复行直接报错"的约束, 与代码语义不完全一致,
--    故**不设 PRIMARY KEY**(与序位 60 `__玩家掉落` / 61 `__自定义阵营` 同一判据);
--    线上表已存在, 本语句对线上是空操作, 真实约束不受影响。
--
-- ⚠️ 每行语义(判据 = 旧核心的裸 `Findgvg(N)` 调用点, 已在 GvgSys.h 命名化):
--     id = 1  占领方(守城方)出生点 —— 也用 mapid/m_x..m_o;
--     id = 2  攻城方出生点         —— 也用 mapid/m_x..m_o;
--     id = 3  **战场定义**          —— m_*/min_*/max_* 是判定矩形, areaids 是地域集合,
--                                     itemid 是"每日收益"发放的物品(**只有这一行用 itemid**);
--     id = 4 ~ 10  攻城方传入场内用的随机传送点(旧核心 `urand(4, 10)`);
--     ⚠️ **id = 3 那一行是硬依赖**: 缺了它, 公会战无法开战(旧核心会空指针崩服, 见 GvgSys.h
--        缺陷 [1]; 新实现改为装载期 LOG_WARN + 整体跳过)。配表时务必保留。
--
-- ⚠️ `areaids` 的格式: 以 `#` 分隔的地域 id 串(如 `3703#3704#`), 由业务层装载期预解析成集合。
--    旧实现用 `atol()` 且不判空 ⇒ 串尾多一个 `#` 会把 **area 0** 塞进集合(脏数据);
--    新实现跳过空 token(缺陷 [4]), 故这里给个"允许尾部分隔符"的长度即可。
-- ==================================================================================================

-- 公会战配置: 每类用途一行(旧核心 `Custom/GvgSys/`)。
CREATE TABLE IF NOT EXISTS `_活动_公会战` (
    `id`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '行用途: 1=守方出生点 / 2=攻方出生点 / 3=战场定义 / 4-10=攻方随机传送点',
    `mapid`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '地图 ID',
    `m_x`     FLOAT        NOT NULL DEFAULT 0 COMMENT 'X 坐标(出生点/传送点)',
    `m_y`     FLOAT        NOT NULL DEFAULT 0 COMMENT 'Y 坐标(出生点/传送点)',
    `m_z`     FLOAT        NOT NULL DEFAULT 0 COMMENT 'Z 坐标(出生点/传送点)',
    `m_o`     FLOAT        NOT NULL DEFAULT 0 COMMENT '朝向(orientation)',
    `min_x`   FLOAT        NOT NULL DEFAULT 0 COMMENT '战场矩形下界 X(仅 id=3 使用)',
    `max_x`   FLOAT        NOT NULL DEFAULT 0 COMMENT '战场矩形上界 X(仅 id=3 使用)',
    `min_y`   FLOAT        NOT NULL DEFAULT 0 COMMENT '战场矩形下界 Y(仅 id=3 使用)',
    `max_y`   FLOAT        NOT NULL DEFAULT 0 COMMENT '战场矩形上界 Y(仅 id=3 使用)',
    `min_z`   FLOAT        NOT NULL DEFAULT 0 COMMENT '战场矩形下界 Z(仅 id=3 使用)',
    `max_z`   FLOAT        NOT NULL DEFAULT 0 COMMENT '战场矩形上界 Z(仅 id=3 使用)',
    `areaids` VARCHAR(255) NOT NULL DEFAULT '' COMMENT "以 '#' 分隔的地域 id 串(仅 id=3 使用; 尾部分隔符会被跳过)",
    `itemid`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每日收益物品 ID(仅 id=3 使用)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-pvp 序位 62: 公会战配置(旧核心中文表名, 零迁移; id=3 行为硬依赖)';

-- ==================================================================================================
-- 序位 63 CharPvpTop(比武大会 / PVP 排行榜) —— `_活动_比武大会`
-- ==================================================================================================
-- 旧核心 `CharPvpTop::LoadTopSys()`(`Custom/CharPvpTop/CharPvpTop.cpp:28`)只有一条查询、
-- **没有** CONFIG_ZHCN_DB 中英分支(表名直接写中文):
--     SELECT entry,name,itemid,buff from _活动_比武大会
-- ⇒ `_活动_比武大会` 就是**线上真实表名**(CONVENTIONS.md §4.6 的"只有中文名"12 张之一),
--   本模块沿用中文表名 + 英文列名、**零迁移**、不改名、不 DROP。
--
-- ⚠️ 源文件编码: 旧核心 `CharPvpTop.cpp` 是 **GBK**(第 1 行 `#pragma execution_character_set("utf-8")`
--    只影响编译出的字面量, 源文件本身仍是 GBK)。转录表名时按 GBK 解码, 与线上表名逐字节一致。
--
-- 内容 = 运营手工配置(每个名次一行: 菜单文案 / 奖励物品 / 名次光环),
-- **无法由线上 dump 复原** ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE
-- (线上表已存在时本语句是空操作)。
--
-- ⚠️ 列名与列序必须与 CharPvpTop.cpp:`Load()` 的 SELECT 逐字一致(verify_module.py 第 [6] 项双向核对):
--     0 entry / 1 name / 2 itemid / 3 buff
--    旧核心的 SELECT 没有反引号, 这里建表时加上(表名/列名本身一字未改)。
--
-- ⚠️⚠️ **行的物理顺序 = 名次**(本表最特殊的约束, 配表时务必注意):
--    旧核心装载时用 `int nCount = 1; ... VCTopSys.insert(nCount, tmpmorph); nCount++;`
--    ——即以**结果集的返回顺序**做 key, 第 1 行 = 名次 1, 第 2 行 = 名次 2 …… 依次类推。
--    `SELECT` **没有** `ORDER BY`, 所以名次完全由存储顺序决定:
--      · 插入/调换行的顺序 = 改变名次, 不是"换了一行配置"这么简单;
--      · 想改某人的名次, 不要 UPDATE 某行的值, 而要保证"名次 N 的配置"落在第 N 行;
--      · 本模块**逐位保留**这一语义(新实现按行号 1..N 作为 key, 与旧核心同构),
--        故 `CREATE TABLE` 里**不设** AUTO_INCREMENT、**不设**唯一键 —— 任何"让库重排行"的
--        约束/优化(如给 entry 加唯一索引后按它排序)都会**静默改变名次映射**。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL, 且它是"运营手工维护的少量配置行"。
--    代码侧语义是"重复行号后到者覆盖无效"(旧核心 `map::insert` 对同 key 不覆盖),
--    但没有业务主键 —— `entry` 列在旧核心**只写不读**(旧 `CTopSys::entry` 无任何消费点),
--    不能当主键(合法配置里 entry 重复不报错)。故**不设 PRIMARY KEY**
--    (与序位 60 `__玩家掉落` / 61 `__自定义阵营` / 62 `_活动_公会战` 同一判据);
--    线上表已存在, 本语句对线上是空操作, 真实约束不受影响。
--
-- ⚠️ 每列语义(判据 = 旧 `LoadTopSys()` 的取值口 + 各消费点):
--     entry  = 死列。旧核心 `tmpmorph.entry = fields[0]` 之后再无任何读取
--              ⇒ 本模块照旧**读入但不用**(保留列位, 不改名、不删列), 避免改动线上结构;
--     name   = 该名次的**菜单文案**(旧 `CTopSys::text`), 用于 NPC 排行榜 gossip 条目文字;
--              旧核心还用它给出"当前名次说明"与冠军提示;
--     itemid = 该名次可领取的**奖励物品 entry**(0 = 该名次无奖励);
--              旧核心在领奖分支里 `sObjectMgr->GetItemTemplate(itemid)` 校验后 `AddItem(itemid, 1)`;
--     buff   = 该名次的**称号光环 spell id**(0 = 无色), 由 `AddAura(buff, player)` 上;
--              旧核心另有一份 `topbufflists`(全部 buff 的去重候选)用于"清掉其它名次光环",
--              本模块改为 `unordered_set` 去重集合, 语义等价(见 CharPvpTop.h:`m_allBuffs`)。
-- ==================================================================================================

-- 比武大会名次配置: 每个名次一行, **行序 = 名次**(旧核心 `Custom/CharPvpTop/`)。
CREATE TABLE IF NOT EXISTS `_活动_比武大会` (
    `entry`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '死列: 旧核心只装载不读取, 保留列位以不改变线上结构',
    `name`   VARCHAR(255) NOT NULL DEFAULT '' COMMENT '该名次的菜单文案(gossip 条目文字)',
    `itemid` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '该名次可领取的奖励物品 entry(0 = 无奖励)',
    `buff`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '该名次的称号光环 spell id(0 = 无色)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-pvp 序位 63: 比武大会名次配置(旧核心中文表名, 零迁移; 行序即名次)';

-- ==================================================================================================
-- 序位 64 PvP(区域 PVP) —— `_属性调整_区域`
-- ==================================================================================================
-- 旧核心 `PvP::Load()`(`Custom/PvP/PvP.cpp:18-22`)是双分支:
--     中文分支 `SELECT 地域ID,区域属性,进入提示文本,进入获得名字前缀,生命值下限,区域ID,
--                       生命值上限,击杀奖励模板ID,被杀奖励模板ID,获得奖励时满足的事件组,
--                       进入自动满血 FROM _属性调整_区域`                    ← **11 列**
--     英文分支 `SELECT area,type,notice,prefix,minHp,zone,maxHp,killRewId,killedRewId,
--                       rewEventData FROM _pvp`                            ← 10 列
--              (走 CONFIG_ZHCN_DB; 对照登记 = CONVENTIONS.md §4.5 的 `_属性调整_区域` ⇄ `_pvp` 一行)
-- 线上跑在中文分支下 ⇒ `_属性调整_区域` 就是**线上真实表名**,
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。
--
-- ⚠️ 英文表 `_pvp` **不迁移**, 而且这一条不是"选择性的"而是**必须**的:
--    两条分支的列数不同(英文分支没有 `进入自动满血`), 而旧核心的循环体**无条件**读
--    `fields[10].GetBool()` ⇒ 走英文分支是**越界读**(未定义行为)。旧核心线上从未走英文分支
--    (CONFIG_ZHCN_DB = true), 所以这个 UB 一直没暴露。本模块只保留中文分支
--    (与序位 37 `__招募` / 60 `__玩家掉落` / 61 `__自定义阵营` 的判据一致), 该路径整体消失。
--
-- 内容 = 运营手工配置(按"顶层区域 zone / 子地域 area"配置 PVP 规则), **无法由线上 dump 复原**
-- ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE(线上表已存在时本语句是空操作)。
--
-- ⚠️ 列名与列序必须与 PvP.cpp:`Load()` 的 SELECT 逐字一致(verify_module.py 第 [6] 项双向核对):
--     0 地域ID / 1 区域属性 / 2 进入提示文本 / 3 进入获得名字前缀 / 4 生命值下限 /
--     5 区域ID / 6 生命值上限 / 7 击杀奖励模板ID / 8 被杀奖励模板ID /
--     9 获得奖励时满足的事件组 / 10 进入自动满血
--    旧核心的 SELECT 没有反引号, 这里建表时加上(表名/列名本身一字未改)。
--
-- ⚠️⚠️ **本表最坑的一点: 列名的字面意思与代码里的用途是反的**(旧核心如此, 逐位保留):
--      `地域ID`(列 0) → `PvPAreaConf::area` —— 它是 **area**(子地域) id;
--      `区域ID`(列 5) → `PvPAreaConf::zone` —— 它是 **zone**(顶层区域) id。
--    判据是旧核心的赋值(`Temp.area = fields[0]` / `Temp.zone = fields[5]`)与匹配式里的用法
--    (`row.zone == zone && row.area == area`)。配表时把这两个填反 = 规则**一条都不命中**
--    且不报错(本模块装载期只对"区域属性 文本无法识别"打 LOG_WARN, 不校验 id 组合)。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL, 且它是"运营手工维护的少量配置行"。
--    **但本表比其它表更需要小心**: 匹配语义是"**先到先得**"(结果集顺序里第一条命中的行胜出,
--    见 PvP.cpp:`FindConfLocked`), 而 `EnableGroup` 又是"**任一条**命中行是禁止组队就禁止"
--    (见 PvP.cpp:`EnableGroup` 的注释)—— 二者都依赖"同一 (zone,area) 允许出现多行"这一事实
--    ⇒ 凭空指定 `PRIMARY KEY(区域ID,地域ID)` 会建出"重复行直接报错"的约束, 与代码语义冲突,
--    故**不设 PRIMARY KEY**(与序位 60/61/62/63 同一判据);
--    线上表已存在, 本语句对线上是空操作, 真实约束不受影响。
--
-- ⚠️ 每列语义(判据 = 旧 `PvP.h:15-28 struct PvPTemplate` 与各消费点):
--     地域ID               = **area** 子地域 id; 0 = "整区生效行"(该 zone 下所有 area 都命中);
--     区域属性             = 规则类型**文本**, 精确匹配(CONFIG_ZHCN_DB 时代是 `strcmp`),
--                            仅认这 5 个值(多一个空格/半角括号都会静默降级成"保持原状"):
--                              `安全区` / `自由PVP` / `自由PVP - 禁止组队` / `自定义阵营` / `公会PVP`;
--     进入提示文本         = 玩家进入该区域时收到的系统消息(空 = 不发; 只要行命中就发, 与类型无关);
--     进入获得名字前缀     = 进入后挂在角色名前的**前缀**。⚠️ **新核心已无此机制**
--                            (`UpdateNamePrefixSuffix` / `Player::namePrefix` / `nameSuffix` 整体不存在)
--                            ⇒ 本模块照读但不生效(列位保留, 见 features.txt 序位 64 节 [已知差异 1]);
--     生命值下限           = 该区域内容许的**最大生命下限**(可把血少的角色"抬"到该值; 0 = 不限);
--     区域ID               = **zone** 顶层区域 id(与 `地域ID` 反向, 见上方⚠️⚠️);
--     生命值上限           = 该区域内最大生命上限(**0 = 不限**, 判据是 `maxHp != 0 && value > maxHp`);
--     击杀奖励模板ID       = 击杀者获得的 `_模板_奖励` ID(0 = 不发, `Rew(player, 0)` 是 no-op);
--     被杀奖励模板ID       = 被杀者获得的 `_模板_奖励` ID(同上);
--     获得奖励时满足的事件组 = **空格分隔**的游戏事件 id 串(如 `1 5 23`); 空串 = 无条件发放,
--                            非空 = **任一**事件处于激活态才发放(`sGameEventMgr->IsActiveEvent`);
--                            ⚠️ 旧核心的 `Tokenizer` 会跳过空 token, 本模块同语义 ⇒ 串尾多一个空格无害;
--     进入自动满血         = 非 0 ⇒ **每次区域刷新**把玩家补满血(不是"进入时一次")。
-- ==================================================================================================

-- 区域 PVP 配置: 按 (zone, area) 逐行配置(旧核心 `Custom/PvP/`)。
CREATE TABLE IF NOT EXISTS `_属性调整_区域` (
    `地域ID`                   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '⚠️ area 子地域 id(列名与用途反向, 见文件头); 0 = 该 zone 整区生效',
    `区域属性`                 VARCHAR(255) NOT NULL DEFAULT '' COMMENT '规则类型文本: 安全区 / 自由PVP / 自由PVP - 禁止组队 / 自定义阵营 / 公会PVP(精确匹配)',
    `进入提示文本`             VARCHAR(255) NOT NULL DEFAULT '' COMMENT '进入该区域时发给玩家的系统消息(空 = 不发; 只要行命中就发)',
    `进入获得名字前缀`         VARCHAR(255) NOT NULL DEFAULT '' COMMENT '进入后挂的角色名前缀。⚠️ 新核心无此机制 ⇒ 照读不生效(已知差异 1)',
    `生命值下限`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '区域内最大生命下限(可抬高血量少的角色); 0 = 不限',
    `区域ID`                   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '⚠️ zone 顶层区域 id(列名与用途反向, 见文件头)',
    `生命值上限`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '区域内最大生命上限; **0 = 不限**(判据 maxHp != 0)',
    `击杀奖励模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '击杀者获得的 `_模板_奖励` ID(0 = 不发)',
    `被杀奖励模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被杀者获得的 `_模板_奖励` ID(0 = 不发)',
    `获得奖励时满足的事件组`   VARCHAR(255) NOT NULL DEFAULT '' COMMENT '空格分隔的事件 id 串; 空 = 无条件发放, 非空 = 任一事件激活才发放',
    `进入自动满血`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '非 0 = 每次区域刷新把玩家补满血'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-pvp 序位 64: 区域 PVP 规则(旧核心中文分支表名, 零迁移; 地域ID=area / 区域ID=zone 反向)';
