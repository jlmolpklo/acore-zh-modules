-- mod-zh-instance / B5 副本·活动·地图 —— 世界库建表
-- 本文件目标库: **世界库 acore_world**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_world < mod_zh_instance_world.sql
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   世界库表 `_类别_名称`(框架级 `__名称`), 列名一并中文 —— 旧核心 CONFIG_ZHCN_DB 的
--   中文分支就是线上库真实表名/列名, 只读英文名会直接 `Unknown column`。
--
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   本文件的表是**存量线上表**(内容由运营手工配置 / mysqldump 导入)
--   ⇒ 一律只写 `CREATE TABLE IF NOT EXISTS`, **刻意不加 DROP TABLE**。
--   线上表已存在时 CREATE IF NOT EXISTS 是空操作, 因此列类型即使与线上有细微出入也不会被覆盖。
--
-- 关于迁移块:
--   本文件 **0 段迁移** —— 下表沿用线上真实表名, 不存在"英文名 -> 中文名"的搬迁。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- 序位 42 ResetInstance —— 副本重置
-- 旧核心双分支(ResetInstance.cpp:24-25):
--     中文 `SELECT 地图ID,难度,需求模板ID from _副本_重置需求`
--     英文 `SELECT mapid,diff,reqId from _instance_reset`
-- 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**
-- (英文表 `_instance_reset` 不迁移, 线上未使用)。
--
-- ⚠️ 列序即 SELECT 取值的"位置契约": 旧核心用 fields[0..2] 按位置取值
--    (apps/verify_module.py 第 [6] 项会双向核对列序与数量)。顺序: 地图ID / 难度 / 需求模板ID。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL(运营手工维护的配置表)。按 CONVENTIONS.md
--    §2.5, 多行表用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
--
-- ⚠️ `难度` 用 TINYINT UNSIGNED 而不是 INT: 旧核心 `fields[1].GetUInt8()` 读进 uint8 成员,
--    而难度取值只可能是 0..3(见 DBCEnums.h 的 Difficulty)。宽度收窄不改变任何可写入的合法值,
--    但能让"运营配了 300 这种越界值"在导入时就暴露, 而不是等到运行时被静默截断成 44。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_副本_重置需求` (
    `地图ID`      INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '副本地图 ID(sMapStore 的 MapID)',
    `难度`        TINYINT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '难度(0 普通 / 1 英雄或 25 人 / 2 10H / 3 25H)',
    `需求模板ID`  INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '重置该副本需要满足的需求模板 ID(_模板_需求)',
    KEY `地图ID` (`地图ID`, `难度`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='副本重置需求(序位 42, 旧 _副本_重置需求)';

-- ==================================================================================================
-- 序位 43 MapMod —— 地图控制(3 张表 + 1 段区域触发器绑定)
--
-- 三张表都属 CONVENTIONS.md §4.5(旧核心有中英双分支 ⇒ 沿用中文名、零迁移、不 DROP)与
-- §4.6(旧核心只有中文名 ⇒ 同上)。线上跑在 CONFIG_ZHCN_DB = true 下, 真实表名是中文那个:
--     `_属性调整_地图`           旧英文名 `_map`(27 列, 已废弃) —— **不读英文表**
--     `_属性调整_地图_玩家`      无英文分支
--     `_地图装备控制`            无英文分支
--
-- ⚠️ 列序即"位置契约": 旧核心按 `fields[0..N]` 取值, 本模块逐字沿用该顺序
--    (apps/verify_module.py 第 [6] 项双向核对 C++ SELECT 与建表列序)。
--
-- ⚠️ `_属性调整_地图` 的列名 `地域ID` / `区域ID` 与旧代码里的字段名 `Zone` / `Area` 是**交叉**的:
--    旧代码 `Zone = fields[2]`(区域ID)、`Area = fields[1]`(地域ID)。这是旧核心自己的命名,
--    而线上库的值是按旧代码的**用法**填的(SetMod 里 `zone = GetZoneId()` 比 `Zone`)。
--    ⇒ 列名与列序一律照抄, 不要"修"。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- `_属性调整_地图`(35 列)—— 地图级生物属性 / 进入需求 / 离开重置, 全由本表驱动
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 不猜主键(同序位 42): 旧核心从未提供这张表的 DDL, 属运营手工维护的配置表。
--    按 CONVENTIONS.md §2.5 用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
--
-- ⚠️ `是否加载原掉落` 这一列**本模块不生效**(新核心的掉落钩子是 After, 无法阻止原掉落),
--    但列照建 —— 线上表本来就有它, 而且它是运营配置的一部分(见 features.txt 序位 43 的 [已知差异 2])。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_属性调整_地图` (
    `地图ID`                 INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '地图 ID',
    `地域ID`                 INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '地域(zone)ID —— 旧核心的 Area 字段读的是这一列',
    `区域ID`                 INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '区域(area)ID —— 旧核心的 Zone 字段读的是这一列',
    `进入需求模板ID`         INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '进入本图需要满足的需求模板 ID(_模板_需求), 0 = 无需求',
    `副本难度`               TINYINT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '副本难度(0/1/2/3)',
    `怪物类型`               TINYINT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '0 普通怪物 / 1 BOSS / 2 普通怪物+BOSS',
    `等级`                   TINYINT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '等级(0 = 不覆写)',
    `生命值`                 INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '生命值(0 = 不覆写)',
    `物理伤害值或倍率`       FLOAT             NOT NULL DEFAULT 0 COMMENT '物理伤害: >0 覆写 / <0 倍率 / 0 不生效',
    `法术伤害倍率`           FLOAT             NOT NULL DEFAULT 1 COMMENT '法术伤害倍率',
    `治疗效果倍率`           FLOAT             NOT NULL DEFAULT 1 COMMENT '治疗效果倍率',
    `减伤百分比`             FLOAT             NOT NULL DEFAULT 0 COMMENT '减伤百分比',
    `抗性值`                 INT               NOT NULL DEFAULT -1 COMMENT '抗性(-1 = 由 creature_template 决定)',
    `击杀奖励模板ID`         INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '击杀者奖励模板 ID(_模板_奖励)',
    `击杀奖励几率`           FLOAT             NOT NULL DEFAULT 0 COMMENT '击杀者奖励几率',
    `击杀是否全服提示`       TINYINT(1)        NOT NULL DEFAULT 0 COMMENT '击杀时是否全服公告',
    `护甲值`                 INT               NOT NULL DEFAULT -1 COMMENT '护甲(-1 = 由 creature_template 决定)',
    `副本挑战等级`           INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '挑战等级(取值口 = mod-zh-base 的 sCF->GetMapChallengeLevel, 序位 46 注册)',
    `攻击间隔`               INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '物理攻击间隔(毫秒, 0 = 不覆写)',
    `击杀奖励法宝值`         INT               NOT NULL DEFAULT 0 COMMENT '击杀奖励法宝值',
    `击杀奖励自定义等级值`   INT               NOT NULL DEFAULT 0 COMMENT '击杀奖励自定义等级值',
    `离开副本后是否重置`     TINYINT(1)        NOT NULL DEFAULT 0 COMMENT '离开副本后自动解绑重置',
    `掉落ID1`                INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '额外掉落表 ID(creature_loot_template)',
    `掉落ID2`                INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '同上',
    `掉落ID3`                INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '同上',
    `掉落ID4`                INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '同上',
    `掉落ID5`                INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '同上',
    `光环组`                 VARCHAR(255)      NOT NULL DEFAULT '' COMMENT '# 分隔; 正=固定光环, 负=随机池成员',
    `随机光环数`             INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '随机池里保留几个',
    `生命值倍率`             FLOAT             NOT NULL DEFAULT 1 COMMENT '生命值倍率(旧公式: 生命值 *= 本列)',
    `队伍击杀奖励模板ID`     INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '击杀者队伍奖励模板 ID',
    `队伍击杀奖励倍率`       FLOAT             NOT NULL DEFAULT 0 COMMENT '击杀者队伍奖励几率',
    `击杀召唤物体ID`         INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '击杀时召唤的物体(GameObject)ID',
    `是否加载原掉落`         TINYINT(1)        NOT NULL DEFAULT 1 COMMENT '本模块不生效(见 features.txt 已知差异 2)',
    `随机技能组模板ID`       INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '旧核心全库无读取点(死列, 仅留档)',
    KEY `地图ID` (`地图ID`, `地域ID`, `区域ID`, `副本难度`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='地图属性调整 / 进入需求(序位 43, 旧 _属性调整_地图 / _map)';

-- --------------------------------------------------------------------------------------------------
-- `_属性调整_地图_玩家`(4 列)—— 按 地图+难度 给玩家挂光环
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 3 列 `副本挑战等级` 与第 4 列 `获得光环组` 确实同属本表(旧 ReadLoader 就是这么读的)。
--    旧核心用 `Tokenizer(fields[3], ' ')` 按**空格**拆光环 ID。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_属性调整_地图_玩家` (
    `地图ID`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '地图 ID',
    `副本难度`           TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '副本难度(0/1/2/3)',
    `副本挑战等级`       INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '挑战等级(取值口 = mod-zh-base 的 sCF->GetMapChallengeLevel, 序位 46 注册)',
    `获得光环组`         VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '空格分隔的光环 ID 列表',
    KEY `地图ID` (`地图ID`, `副本难度`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='玩家地图光环(序位 43, 旧 _属性调整_地图_玩家)';

-- --------------------------------------------------------------------------------------------------
-- `_地图装备控制`(18 列 = 19 个装备部位布尔位 + 地图ID) —— 旧核心遗留存量表, **2026-09-22 补建**
--
--   旧核心的 SELECT 是:
--       SELECT 头部,颈部,肩部,衬衣,胸部,腰部,腿部,靴子,手腕,手部,
--              戒指,戒指,饰品,饰品,背部,主手,副手,远程,战袍,地图ID FROM _地图装备控制
--   注意 `戒指` 与 `饰品` **各出现两次**(FINGER1/FINGER2、TRINKET1/TRINKET2 共用同一列)。
--
--   ★★ 更正(2026-09-22): 原先记的是"MySQL 不允许重名列 ⇒ 无法建表, 只能 dump" —— **这个结论是错的**。
--      MySQL 不允许的是**建表**时重名列; 而 **SELECT 列表里同一列出现两次完全合法**(结果集返回两列,
--      列名都叫 `戒指`)。⇒ 正确做法 = **按去重后的 18 个唯一列建表**, 代码那条 20 项 SELECT 会自动把
--      `戒指` 取出两遍(结果集第 11、12 项) / `饰品` 取出两遍(第 13、14 项), 于是
--      `fields[10]` 与 `fields[11]` 取到的是**同一列同一个值**(`fields[12]`/`fields[13]` 同理)
--      —— 与旧核心线上表的行为**逐位一致**。
--      ⇒ 8 张旧核心遗留存量表**全部可以重建**, 不再有"必须 dump"的一张。
--
--   ⚠️ 为什么**必须**建: 表不存在时 `MapMod::LoadMapItems()`(`MapMod.cpp:93-95`)无条件查它 ⇒
--      `[1146]` ⇒ `MySQLConnection::_HandleMySQLErrno` 落到 `case ER_NO_SUCH_TABLE`
--      (`src/server/database/Database/MySQLConnection.cpp:628-635`) ⇒ **LOG_FATAL + ABORT() 直接终止进程**
--      ⇒ **worldserver 根本起不来**!
--      (`MapMod.cpp:110` 那句"未找到则打 INFO"的降级**永远走不到** —— 表不存在时进程已经死了;
--       它只在"表存在但 0 行"时生效。)
--
--   ⚠️ 列名 100% 由 `MapMod.cpp:94` 的 SELECT 反推; 类型由 `fields[i].Get<bool>()` 推为布尔位
--      (TINYINT(1)); `地图ID` 由 `fields[19].Get<uint32>()` 推为 INT UNSIGNED。
--      主键**不猜**(同序位 42/44): 本表在模块侧**只读** —— 全仓唯一引用是 `MapMod.cpp:95` 的 SELECT,
--      无 INSERT/UPDATE/REPLACE ⇒ 按 CONVENTIONS.md §2.5 用 `KEY` 而非 `PRIMARY KEY`。
--      权威结构仍以旧核心库 dump 为准; 线上已存在时本语句是空操作, 不会碰已有数据。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_地图装备控制` (
    `头部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'HEAD',
    `颈部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'NECK',
    `肩部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'SHOULDERS',
    `衬衣`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'BODY',
    `胸部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'CHEST',
    `腰部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'WAIST',
    `腿部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'LEGS',
    `靴子`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'FEET',
    `手腕`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'WRISTS',
    `手部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'HANDS',
    `戒指`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'FINGER1/FINGER2 共用一列(旧 SELECT 取两遍)',
    `饰品`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'TRINKET1/TRINKET2 共用一列(旧 SELECT 取两遍)',
    `背部`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'BACK',
    `主手`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'MAINHAND',
    `副手`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'OFFHAND',
    `远程`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'RANGED',
    `战袍`   TINYINT(1)   NOT NULL DEFAULT 0 COMMENT 'TABARD',
    `地图ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '地图 ID',
    KEY `地图ID` (`地图ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='旧核心存量表: mod-zh-instance 序位 43 地图装备控制(一行 = 一张地图的 19 个部位可否穿戴)';

-- ==================================================================================================
-- 序位 44 Deadline —— 限时模式(1 张表)
--
-- 旧核心双分支(Deadline.cpp:13-15):
--     中文 `SELECT 地图ID,时间,通关奖励模板ID,通关需击杀生物ID,副本挑战等级,事件状态ID,
--              通关召唤物体ID,副本难度 FROM _副本_限时模式`
--     英文 `SELECT mapId,countDown,rewId,killedEntry,challengeLv,worldStat,gobEntry,diff FROM _deadline`
-- 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**
-- (英文表 `_deadline` 不迁移, 线上未使用)。
--
-- ⚠️ 列序即"位置契约": 旧核心用 fields[0..7] 按位置取值
--    (apps/verify_module.py 第 [6] 项会双向核对列序与数量)。
--
-- ⚠️ 不猜主键(同序位 42/43): 旧核心从未提供这张表的任何 DDL(运营手工维护的配置表)。
--    按 CONVENTIONS.md §2.5 用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
--
-- ⚠️ `副本挑战等级` 用**有符号** INT: 旧核心按 `fields[4].GetInt32()` 读(旧配置里 -1 是常见写法),
--    声明成 UNSIGNED 会让导表时就丢掉这个语义。
--    ⚠️ 新核心没有"挑战等级"这个概念 ⇒ 本模块一律按 **0** 参与匹配 ⇒ `副本挑战等级 != 0`
--    的行**不会命中**(与 combat 序位 26 / instance 序位 43 的处置完全一致,
--    见 features.txt 序位 44 的 [已知差异 1])。
--
-- ⚠️ `时间` 的单位是**分钟**: 旧核心装载时做 `* MINUTE * IN_MILLISECONDS` 转成毫秒。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_副本_限时模式` (
    `地图ID`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '地图 ID',
    `时间`               INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '限时总时长(分钟; 装载时 *60*1000 转毫秒)',
    `通关奖励模板ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '通关奖励模板 ID(_模板_奖励), 0 = 不发奖',
    `通关需击杀生物ID`   INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '击杀该生物视为通关(creature_template.entry)',
    `副本挑战等级`       INT             NOT NULL DEFAULT 0 COMMENT '挑战等级(新核心无此概念, 现按 0 匹配; 见 features.txt 已知差异 1)',
    `事件状态ID`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '世界状态字段(world_state), 0 = 不发世界状态',
    `通关召唤物体ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '通关时在尸体位置召唤的物体(GameObject)ID',
    `副本难度`           TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '副本难度(0/1/2/3)',
    KEY `地图ID` (`地图ID`, `副本挑战等级`, `副本难度`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='副本限时模式(序位 44, 旧 _副本_限时模式 / _deadline)';

-- ==================================================================================================
-- 区域触发器绑定 —— 序位 43 唯一一处写**内核表**的数据(逐条说明为什么必须写)
--
-- 旧核心在 `WorldSession::HandleAreaTriggerOpcode` 末尾对**所有**触发器无条件兜底调
-- `sMapMod->PopOrTele(player, triggerId)`。新核心没有那种"无条件兜底"钩子, 唯一的区域触发器
-- 钩子是 `sScriptMgr->OnAreaTrigger`, 而它按 `areatrigger_scripts` 表**每触发器只取一个脚本**
-- (ScriptMgr 的 `GetScriptById`)。⇒ 只能把"需要走进入需求"的触发器绑到本模块的脚本名上。
--
-- 绑哪些? 只绑"目标地图在 `_属性调整_地图` 里配了 `进入需求模板ID > 0` 的整图行"的那些触发器 ——
-- 其余触发器本模块什么都不做(旧核心对它们也不做事), 保持完全不受影响。
--
-- ⚠️ 三条必须知道的约束:
--   1) 本语句会**覆盖**这些触发器原有的脚本绑定(PK 是 `entry`)。线上核查:
--          SELECT s.`entry`, s.`ScriptName` FROM `areatrigger_scripts` s
--          JOIN `areatrigger_teleport` at ON at.`ID` = s.`entry`
--          JOIN `_属性调整_地图` m ON m.`地图ID` = at.`target_map` AND m.`地域ID` = 0
--                                 AND m.`区域ID` = 0 AND m.`进入需求模板ID` > 0;
--      若结果里出现不是 `ZhInstanceMapModAreaTrigger` 的行, 说明该触发器原本已有别的脚本
--      (旧核心此时是"两条路径并存", 新核心只能二选一) —— 需要人工确认。
--   2) 运营**之后**给某张地图新配了进入需求时, 要重跑本语句(它是快照, 不会自动跟随配置变化)。
--   3) 序位 46 Challenge(挑战模式)落地时**不要**去抢这个绑定, 改在模块里
--      `sCF->RegisterAreaTriggerHandler(...)` 注册抢占处理器 —— 本模块的脚本会先问它们。
-- ==================================================================================================
INSERT INTO `areatrigger_scripts` (`entry`, `ScriptName`)
SELECT at.`ID`, 'ZhInstanceMapModAreaTrigger'
FROM `areatrigger_teleport` at
JOIN `_属性调整_地图` m
     ON m.`地图ID` = at.`target_map`
    AND m.`地域ID` = 0
    AND m.`区域ID` = 0
    AND m.`进入需求模板ID` > 0
ON DUPLICATE KEY UPDATE `ScriptName` = 'ZhInstanceMapModAreaTrigger';

-- ==================================================================================================
-- 序位 45 InstanceDieTele —— 副本死亡传送(1 张表)
--
-- 旧核心双分支(InstanceDieTele.cpp:10-12):
--     中文 `SELECT 地图ID,联盟死亡传送坐标ID,部落死亡传送坐标ID,是否唯一 FROM _副本_死亡传送`
--     英文 `SELECT MapId,DieTelePos_A,DieTelePos_H,IsUnique FROM _instance`
-- 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**
-- (英文表 `_instance` 不迁移, 线上未使用)。属 CONVENTIONS.md §4.5(中英双分支 ⇒ 沿用中文名、
-- 零迁移、不 DROP)。
--
-- ⚠️ 列序即"位置契约"(旧核心用 fields[0..3] 按位置取值; apps/verify_module.py 第 [6] 项会
--    双向核对列序与数量)。顺序: 地图ID / 联盟死亡传送坐标ID / 部落死亡传送坐标ID / 是否唯一。
--
-- ⚠️ 两个坐标列存的是 `_模板_坐标`.`坐标ID`(不是坐标本身) —— 那张共享坐标表已由
--    **B1 mod-zh-framework 序位 12** 建好(mod_zh_framework_world_scripts.sql), 本模块不重复建。
--
-- ⚠️ 不猜主键(同序位 42/43/44): 旧核心从未提供这张表的 DDL(运营手工维护的配置表)。
--    按 CONVENTIONS.md §2.5 用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
--
-- ⚠️ `是否唯一` 本模块**不生效**(旧核心的 5 个判断点全在核心函数里, 新核心没有对应钩子,
--    详见 features.txt 序位 45 的 [已知差异 1]); 但列照建 —— 线上表本来就有它, 而且它是运营
--    配置的一部分。装载时对 `是否唯一 = 1` 的行打 LOG_WARN, 让这个缺口在开服日志里可见。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_副本_死亡传送` (
    `地图ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '副本地图 ID(sMapStore 的 MapID)',
    `联盟死亡传送坐标ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '联盟侧死亡传送点(_模板_坐标.坐标ID)',
    `部落死亡传送坐标ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '部落侧死亡传送点(_模板_坐标.坐标ID)',
    `是否唯一`               TINYINT(1)      NOT NULL DEFAULT 0 COMMENT '本模块不生效(见 features.txt 已知差异 1)',
    KEY `地图ID` (`地图ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='副本死亡传送(序位 45, 旧 _副本_死亡传送 / _instance)';

-- ==================================================================================================
-- 序位 46 Challenge —— 挑战模式 + 闯关模式(2 张表)
--
-- 两张表都属 CONVENTIONS.md §4.5(旧核心有中英双分支 ⇒ 沿用中文名、零迁移、不 DROP)。
-- 线上跑在 CONFIG_ZHCN_DB = true 下, 真实表名是中文那个:
--     `_副本_挑战模式`   旧英文名 `_challenge`(challenge.cpp:18-22)
--     `_副本_闯关模式`   旧英文名 `_stage`    (stage.cpp:10-14)
-- ⇒ 两张英文表都**不迁移、不读**(线上未使用)。
--
-- ⚠️ 列序即"位置契约": 旧核心按 `fields[0..3]` 取值, 本模块逐字沿用该顺序
--    (apps/verify_module.py 第 [6] 项双向核对 C++ SELECT 与建表列序)。
--
-- ⚠️ 不猜主键(同序位 42/43/44/45): 旧核心从未提供这两张表的 DDL(运营手工维护的配置表)。
--    按 CONVENTIONS.md §2.5 用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- `_副本_挑战模式`(4 列)—— 同一张副本地图配多个难度档
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 3 列 `需求模板ID` 必须是**有符号** INT: 旧核心按 `fields[2].GetInt32()` 读, 而负数
--    在旧代码里是一个**有含义的分支** —— `reqId < 0` 表示"只校验队长, 不给队员扣需求"
--    (见 Challenge.cpp 的 ChangeLevel / AddGossipOrTele)。声明成 UNSIGNED 会让导表时就丢掉
--    abs() 之前那个符号, 整条分支静默消失。
-- ⚠️ 第 2 列 `挑战等级` 是**本序位真正的入口**: 它就是 43 号序位 `_属性调整_地图`.`副本挑战等级`
--    与 44 号序位 `_副本_限时模式`.`副本挑战等级` 一直在等的那份"当前挑战等级"。
--    本序位落地后, 那两处不再恒按 0 匹配(经 base 的 `sCF->GetMapChallengeLevel` 取值)。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_副本_挑战模式` (
    `地图ID`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '副本地图 ID(sMapStore 的 MapID)',
    `挑战等级`       INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '难度档位(1..N; 0 = 非挑战档)',
    `需求模板ID`     INT             NOT NULL DEFAULT 0 COMMENT '选该档的需求模板 ID(_模板_需求); <0 表示只校验队长',
    `菜单文本`       VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '该档在 gossip 菜单里的标题',
    KEY `地图ID` (`地图ID`, `挑战等级`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='副本挑战模式(序位 46, 旧 _副本_挑战模式 / _challenge)';

-- --------------------------------------------------------------------------------------------------
-- `_副本_闯关模式`(4 列)—— 逐关召唤 / 通关
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 2 列 `召唤生物组ID` 就是 `creature_template.summon_group`(旧核心与新核心都走
--    `WorldObject::SummonCreatureGroup(group)` -> `sObjectMgr->GetSummonGroup(entry,
--    SUMMONER_TYPE_CREATURE, group)`) —— 不是本模块自己解析的格式。
-- ⚠️ 装载时 `Stage::GetSumId` 查不到会返回 **1**(旧核心原样), 所以"配置里没有这个关卡"会去
--    召唤**第 1 组**, 而不是什么都不召唤(见 Stage.h [已知差异 5])。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_副本_闯关模式` (
    `关卡ID`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '关卡序号(从 1 开始; 与 AI 自增的 stage 对应)',
    `召唤生物组ID`       INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT 'creature_template.summon_group 的组号',
    `通关召唤物体ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '本关清空后在击杀者位置召唤的物体(GameObject)ID',
    `菜单文本`           VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '该关在 gossip 菜单里的说明文本',
    KEY `关卡ID` (`关卡ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='副本闯关模式(序位 46, 旧 _副本_闯关模式 / _stage)';

-- ==================================================================================================
-- 序位 47a CustomEvent —— 活动框架(10 张表)
--
-- 10 张表全部属 CONVENTIONS.md §4.5(旧核心有中英双分支 ⇒ 沿用中文名、零迁移、不 DROP),
-- 出处行号见 CONVENTIONS.md §4.5 的 `CustomEvent/Event.cpp:544/642/659/685/715/733/749/777/800/820`。
-- 线上跑在 CONFIG_ZHCN_DB = true 下, 真实表名是中文那些; 对应的 10 张英文表
-- (`_event` / `_event_team` / `_event_stop` / `_event_active` / `_event_active_team` /
--  `_event_phase` / `_event_phase_team` / `_event_worldstate` / `_event_worldstate_team` /
--  `_event_spawn`)**不迁移、不读**(线上未使用)。
--
-- ⚠️ 列序即"位置契约": 旧核心按 `fields[0..N]` 取值, 本模块逐字沿用该顺序
--    (apps/verify_module.py 第 [6] 项双向核对 C++ SELECT 与建表列序)。
-- ⚠️ `事件ID` 不出现在任何 SELECT 的列清单里 —— 它是每张表的 **WHERE 条件列**
--    (`WHERE 事件ID = '{}'`), 因此建表必须带上, 否则开服即 `Unknown column '事件ID'`。
-- ⚠️ 不猜主键(同序位 42–46): 旧核心从未提供这些表的 DDL(运营手工维护的配置表)。
--    按 CONVENTIONS.md §2.5 用 `KEY` 而非 `PRIMARY KEY`。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- `_事件`(14 列)—— 活动主表(一个 game_event 一条)
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 4 列 `区域ID` 必须是**有符号** INT: 旧核心按 `fields[3].GetInt32()` 读, 且
--    `_ZoneId < 0` 是一个**有含义的分支** —— 负数表示"这是一张地图而不是区域"
--    (`_Map = sMapMgr->FindMap(abs(_ZoneId), 0)`), 正数才走 `GetMapIdByZone()` 反查。
--    声明成 UNSIGNED 会让 `abs()` 之前那个符号在导表时就丢掉, 整类"按地图配的活动"静默失效。
-- ⚠️ 第 5/6/7 列是**中文字符串枚举**(不是数字 ID), 取值必须逐字命中 `CustomEvent::InitParams`
--    里的 `strcmp` 表, 写错(哪怕是全角空格)都只会让该行**静默不生效**:
--      事件类型     = 战场 - 战歌 / 战场 - 阿拉希 / 战场 - 风暴之眼 / 战场 - 远古海滩 /
--                     战场 - 奥山 / 战场 - 征服之岛 / 仅传送 / 对线 / 自定义阵营 / 公会 / 单人
--                     (前 6 个"战场"类的报名入口在新核心**不可表达**, 见 features.txt 序位 47a)
--      组队类型     = 对线 - 全部阵营1 / 对线 - 联盟阵营1BL阵营2 / 对线 - 联盟部落随机 /
--                     对线 - 玩家随机
--      重新加入类型 = 重新加入 - 禁止 / 重新加入- 之前队伍(注意这里"加入"后**没有**空格) /
--                     重新加入 - 系统分配
--    且 `事件类型` 必须解析成 `>= C_ET_TELE` 才会继续装载(否则 InitParams 直接 return,
--    该活动的其余 9 张子表都不会被读)。
-- ⚠️ `事件ID` 必须 `>= 100`(`InitParams` 开头 `if (eventId < 100) return;`)。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件` (
    `事件ID`                     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '活动 ID(= game_event 的 eventEntry; 必须 >= 100)',
    `事件名称`                   VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '活动名(gossip 列表里的标题)',
    `弹窗提示文本`               VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '报名确认弹窗的提示文本',
    `菜单提示文本`               VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '队伍聊天前缀用的文本',
    `区域ID`                     INT             NOT NULL DEFAULT 0 COMMENT '正数 = zone id(反查地图); 负数 = 地图 id 取反',
    `事件类型`                   VARCHAR(64)     NOT NULL DEFAULT '' COMMENT '中文字符串枚举(见上方注释)',
    `组队类型`                   VARCHAR(64)     NOT NULL DEFAULT '' COMMENT '中文字符串枚举(见上方注释)',
    `重新加入类型`               VARCHAR(64)     NOT NULL DEFAULT '' COMMENT '中文字符串枚举(见上方注释)',
    `胜利奖励模板ID`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '胜方奖励模板 ID(_模板_奖励)',
    `失败奖励模板ID`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '败方奖励模板 ID(_模板_奖励)',
    `获得奖励最小伤害值`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '低于该伤害不发奖',
    `获得奖励最小治疗值`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '低于该治疗不发奖',
    `获得奖励最小击杀数`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '低于该击杀数不发奖',
    `获得奖励最小被杀数`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '低于该被杀数不发奖',
    KEY `事件ID` (`事件ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动主表(序位 47a, 旧 _事件 / _event)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_队伍配置`(5 列)—— 活动的阵营(队伍)划分与进出场坐标
-- --------------------------------------------------------------------------------------------------
-- `队伍ID` 就是旧核心的 `EventFactionId`(模块内到处以它索引), 取值由运营自定义(1/2 最常见)。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_队伍配置` (
    `事件ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `队伍ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '阵营(队伍)ID',
    `队伍名称`               VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '阵营名(公告里显示)',
    `事件开始传送坐标ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '活动开始时把该阵营传送到哪(_模板_坐标.坐标ID)',
    `事件结束传送坐标ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '活动结束时把该阵营传送到哪(_模板_坐标.坐标ID)',
    KEY `事件ID` (`事件ID`, `队伍ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动阵营配置(序位 47a, 旧 _事件_队伍配置 / _event_team)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_结束条件配置`(5 列)—— 活动结束的判据(可多条, 按权重随机)
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 2 列 `结束类型` 是中文字符串枚举, 取值必须逐字命中:
--      击杀生物 - guid / 摧毁物体 - guid / 击杀玩家 - 数量
--    命中不了时 `Temp.StopType` 保持结构体默认值 `TYPEID_UNIT`(见 EventStopTemplate 的初始化)
--    —— 即"写错 = 当成击杀生物处理", 不报错。
-- ⚠️ `权重值` 全 0 时 `GetWeightLeft()` 恒为 0(旧核心原样, 不"顺手修正")。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_结束条件配置` (
    `事件ID`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `结束类型`           VARCHAR(64)     NOT NULL DEFAULT '' COMMENT '中文字符串枚举: 击杀生物 - guid / 摧毁物体 - guid / 击杀玩家 - 数量',
    `队伍ID`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '该条件归属的阵营; 0 = 任意阵营',
    `参数`               INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '结束类型的参数(生物/物体 entry 或玩家数)',
    `权重值`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '随机权重',
    KEY `事件ID` (`事件ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动结束条件(序位 47a, 旧 _事件_结束条件配置 / _event_stop)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_生物或物体激活条件配置`(14 列)—— 激活事件阶段所需的击杀/摧毁目标(最多 5 组)
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 2 列 `生物或物体GUID` 是 **int64**(`GetInt64`): 它是"世界库里的 guid 低 32 位 + 类型编码",
--    同一列要能表达正负两种语义(旧核心用 `-TargetEntry` 区分 GameObject), 所以**必须有符号**。
-- ⚠️ 目标对是 `需击杀生物或摧毁物体IDn` + `数量n`(n = 1..5, 固定 5 组, 与 `ALT_GUID_MAX` 对应);
--    组内按位置取值, 列序不能动。ID 为 0 表示该组空着。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_生物或物体激活条件配置` (
    `事件ID`                         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `生物或物体GUID`                 BIGINT          NOT NULL DEFAULT 0 COMMENT '被击杀/摧毁对象的 guid(有符号; 负数表达 GameObject)',
    `生物或物体激活后FLAG`           INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '该对象被击杀/摧毁后置的激活标记位',
    `激活时提示文本`                 VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '激活时给全场的提示',
    `需击杀生物或摧毁物体ID1`        BIGINT          NOT NULL DEFAULT 0 COMMENT '第 1 组目标 ID',
    `数量1`                          INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '第 1 组需要数量',
    `需击杀生物或摧毁物体ID2`        BIGINT          NOT NULL DEFAULT 0 COMMENT '第 2 组目标 ID',
    `数量2`                          INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '第 2 组需要数量',
    `需击杀生物或摧毁物体ID3`        BIGINT          NOT NULL DEFAULT 0 COMMENT '第 3 组目标 ID',
    `数量3`                          INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '第 3 组需要数量',
    `需击杀生物或摧毁物体ID4`        BIGINT          NOT NULL DEFAULT 0 COMMENT '第 4 组目标 ID',
    `数量4`                          INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '第 4 组需要数量',
    `需击杀生物或摧毁物体ID5`        BIGINT          NOT NULL DEFAULT 0 COMMENT '第 5 组目标 ID',
    `数量5`                          INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '第 5 组需要数量',
    KEY `事件ID` (`事件ID`, `生物或物体GUID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动激活条件(序位 47a, 旧 _事件_生物或物体激活条件配置 / _event_active)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_生物或物体激活条件队伍配置`(5 列)—— 按阵营细分的激活条件(击杀玩家数 / 被杀数)
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_生物或物体激活条件队伍配置` (
    `事件ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `生物或物体GUID`         BIGINT          NOT NULL DEFAULT 0 COMMENT '对应的激活对象 guid',
    `队伍ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '阵营(队伍)ID',
    `击杀玩家数`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '该阵营需击杀的玩家数',
    `玩家被杀数`             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '该阵营可被杀的玩家数',
    KEY `事件ID` (`事件ID`, `生物或物体GUID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动激活条件(阵营)(序位 47a, 旧 _事件_生物或物体激活条件队伍配置 / _event_active_team)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_阶段生物或物体配置`(3 列)—— 每个阶段的"通关目标"
-- --------------------------------------------------------------------------------------------------
-- `阶段ID` 用 TINYINT UNSIGNED(旧核心 `GetUInt8` 读进 uint8)。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_阶段生物或物体配置` (
    `事件ID`                                 INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `阶段ID`                                 TINYINT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '阶段序号(从 1 开始)',
    `阶段结束需击杀生物或摧毁物体GUID`       BIGINT            NOT NULL DEFAULT 0 COMMENT '击杀/摧毁该对象即结束本阶段',
    KEY `事件ID` (`事件ID`, `阶段ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动阶段目标(序位 47a, 旧 _事件_阶段生物或物体配置 / _event_phase)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_阶段队伍配置`(11 列)—— 阶段 x 阵营 的墓地 / 复活 / 结束条件 / 文案
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 4 列 `墓地保护区范围` 在旧核心是 `fields[3].GetUInt32()` 读进 uint32, 但**用法是浮点比较**
--    (`GetDistance(...) < i->GraveyardSafe`) ⇒ 线上按"坐标距离"填(通常几十)。
--    类型保持 INT UNSIGNED 与读取口径一致, 不要改成 FLOAT(会让 `Get<uint32>()` 取到被截断的值)。
-- ⚠️ 第 8 列 `阶段结束集体传送坐标ID` 是 `_模板_坐标.坐标ID` 的引用(不建真实外键)。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_阶段队伍配置` (
    `事件ID`                             INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `阶段ID`                             TINYINT UNSIGNED  NOT NULL DEFAULT 0 COMMENT '阶段序号',
    `队伍ID`                             INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '阵营(队伍)ID',
    `墓地坐标ID`                         INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '本阶段该阵营的墓地坐标(_模板_坐标.坐标ID)',
    `墓地保护区范围`                     INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '墓地保护区半径(与 GetDistance 的返回值同单位)',
    `墓地灵魂医者ID`                     INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '墓地灵魂医者的 creature entry',
    `阶段结束需击杀玩家数`               INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '本阶段该阵营需击杀的玩家数(0 = 不限)',
    `阶段结束需玩家被杀数`               INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '本阶段该阵营可被杀的玩家数(0 = 不限)',
    `阶段结束集体传送坐标ID`             INT UNSIGNED      NOT NULL DEFAULT 0 COMMENT '阶段结束时把该阵营传到哪(_模板_坐标.坐标ID)',
    `进入墓地保护区提示文本`             VARCHAR(255)      NOT NULL DEFAULT '' COMMENT '踏进敌方墓地保护区时的提示',
    `阶段结束提示文本`                   VARCHAR(255)      NOT NULL DEFAULT '' COMMENT '本阶段结束时的提示',
    KEY `事件ID` (`事件ID`, `阶段ID`, `队伍ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动阶段阵营配置(序位 47a, 旧 _事件_阶段队伍配置 / _event_phase_team)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_世界状态配置`(11 列)—— 活动驱动的世界状态(最多 3 组"击杀某目标 => 状态增减")
-- --------------------------------------------------------------------------------------------------
-- ⚠️ `世界状态初始值` / `更新世界状态增减值n` / `世界状态达到该值时提示` 都是**有符号** INT:
--    旧核心按 `GetInt32()` 读, 而"增减值"为负是常规配置(状态递减)。
-- ⚠️ `世界状态ID` 是核心的 worldstate id(经 `sWorldState->setWorldState`)。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_世界状态配置` (
    `事件ID`                             INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `世界状态ID`                         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '世界状态 ID',
    `世界状态初始值`                     INT             NOT NULL DEFAULT 0 COMMENT '活动开始时写入的初值',
    `更新世界状态需要击杀生物或摧毁物体ID1`  BIGINT      NOT NULL DEFAULT 0 COMMENT '第 1 组触发目标的 ID',
    `更新世界状态增减值1`                INT             NOT NULL DEFAULT 0 COMMENT '第 1 组的增减值(可负)',
    `更新世界状态需要击杀生物或摧毁物体ID2`  BIGINT      NOT NULL DEFAULT 0 COMMENT '第 2 组触发目标的 ID',
    `更新世界状态增减值2`                INT             NOT NULL DEFAULT 0 COMMENT '第 2 组的增减值(可负)',
    `更新世界状态需要击杀生物或摧毁物体ID3`  BIGINT      NOT NULL DEFAULT 0 COMMENT '第 3 组触发目标的 ID',
    `更新世界状态增减值3`                INT             NOT NULL DEFAULT 0 COMMENT '第 3 组的增减值(可负)',
    `世界状态达到该值时提示`             INT             NOT NULL DEFAULT 0 COMMENT '达到该值时播报提示',
    `提示文本`                           VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '播报文本',
    KEY `事件ID` (`事件ID`, `世界状态ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动世界状态(序位 47a, 旧 _事件_世界状态配置 / _event_worldstate)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_世界状态队伍配置`(7 列)—— 按阵营细分的世界状态增减
-- --------------------------------------------------------------------------------------------------
-- ⚠️ 第 4 列 `击杀或被杀` 是 bool(旧核心 `fields[2].GetBool()`): true = 击杀时触发,
--    false = 被杀时触发。用 TINYINT(1) 与读取口径一致。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_世界状态队伍配置` (
    `事件ID`                     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `世界状态ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '世界状态 ID',
    `队伍ID`                     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '阵营(队伍)ID',
    `击杀或被杀`                 TINYINT(1)      NOT NULL DEFAULT 0 COMMENT '1 = 击杀时触发; 0 = 被杀时触发',
    `更新世界状态增减值`         INT             NOT NULL DEFAULT 0 COMMENT '增减值(可负)',
    `世界状态达到该值时提示`     INT             NOT NULL DEFAULT 0 COMMENT '达到该值时播报提示',
    `提示文本`                   VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '播报文本',
    KEY `事件ID` (`事件ID`, `世界状态ID`, `队伍ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动世界状态(阵营)(序位 47a, 旧 _事件_世界状态队伍配置 / _event_worldstate_team)';

-- --------------------------------------------------------------------------------------------------
-- `_事件_生物或物体刷新配置`(12 列)—— 活动期间定时刷新生物/物体 + 最多 3 条提前提示
-- --------------------------------------------------------------------------------------------------
-- ⚠️ `提示时间n` 必须是**有符号** INT: 旧核心 `fields[5 + i * 2].GetInt32()` 读, 而成员是 uint32
--    ⇒ 填负数会绕成巨大正数、"该提示永远不命中"。这是旧核心的既有行为, 本模块**逐字保留**
--    (见 CustomEvent.cpp 该处的注释); 类型跟着读取口径走, 不要改成 UNSIGNED(那会静默截断成 0)。
-- ⚠️ `刷新生物或物体ID` 是**有符号** BIGINT(`GetInt64`, 同 `_事件_生物或物体激活条件配置` 的 GUID)。
-- ⚠️ `刷新时间` / `持续时间` 的单位是**毫秒**(与 `_UpdateSpawnTimer` 的累加单位一致)。
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_事件_生物或物体刷新配置` (
    `事件ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属活动 ID',
    `刷新生物或物体ID`       BIGINT          NOT NULL DEFAULT 0 COMMENT '要刷新的 creature/gameobject ID(有符号)',
    `阶段ID`                 INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '在哪个阶段刷新(0 = 不限)',
    `刷新时间`               INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '距活动开始的刷新延迟(毫秒)',
    `刷新位置坐标ID`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '刷新位置(_模板_坐标.坐标ID)',
    `持续时间`               INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '刷新物存在时长(毫秒)',
    `提示时间1`              INT             NOT NULL DEFAULT 0 COMMENT '第 1 条提示的提前毫秒数(填负数 = 永不触发, 旧行为)',
    `提示文本1`              VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '第 1 条提示文本',
    `提示时间2`              INT             NOT NULL DEFAULT 0 COMMENT '第 2 条提示的提前毫秒数',
    `提示文本2`              VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '第 2 条提示文本',
    `提示时间3`              INT             NOT NULL DEFAULT 0 COMMENT '第 3 条提示的提前毫秒数',
    `提示文本3`              VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '第 3 条提示文本',
    KEY `事件ID` (`事件ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='活动刷新配置(序位 47a, 旧 _事件_生物或物体刷新配置 / _event_spawn)';

-- ==================================================================================================
-- 序位 47b-1 FixedTimeBG —— 定时战场(1 张表)
--
-- 旧核心双分支(FixedTimeBG.cpp:16-24):
--     中文 `SELECT 战场类型,胜利奖励模板ID, 失败奖励模板ID,结束击杀人数,获得奖励最小击杀数,
--              获得奖励最小被杀数,获得奖励最小伤害值,获得奖励最小治疗值,资源或旗帜,是否跨阵营,
--              最低血量,随机光环间隔时间, 随机光环ID1..随机光环ID5,战场名称 FROM __战场`
--     英文 `SELECT bgTypeId,winRewId, losRewId,endKills,RewKills,RewdKilleds,RewDmg,RewHeal,maxRes,
--              cf,limitHP,RandomBuffInterval, RandomBuff1..RandomBuff5,bgName FROM _battleground`
-- 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**
-- (英文表 `_battleground` 不迁移, 线上未使用)。
-- 表名对照登记在 modules/mod-zh-base/CONVENTIONS.md §4.5 第 280 行(`__战场` / `_battleground`)。
--
-- ⚠️ 列序即"位置契约": 旧核心用 `fields[0..17]` 按位置取值
--    (apps/verify_module.py 第 [6] 项会双向核对列序与数量)。顺序即上表中文分支的书写顺序。
--
-- ⚠️ 不猜主键(同序位 42/43/44/47a): 旧核心从未提供这张表的任何 DDL(运营手工维护的配置表)。
--    按 CONVENTIONS.md §2.5, 多行表用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
--    ⚠️ 尤其不能把 `战场类型` 设成 PRIMARY KEY / UNIQUE: 旧核心读表用的是
--    `FixedTimeBGMap.insert(...)`, 重复行的语义是"**第一行生效、后面的静默丢弃**"而不是报错;
--    加唯一约束会把"运营配重复行"从静默行为变成**导入失败**。
--
-- ⚠️ `是否跨阵营` 用 TINYINT UNSIGNED 而不是 INT: 旧核心 `fields[9].GetBool()` 读进 bool,
--    新核心对应 `fields[9].Get<bool>()`(见 Field.h 的类型对照表: TINYINT -> Get<bool>)。
--    宽度收窄不改变任何可写入的合法值。
--
-- ⚠️ `随机光环间隔时间` 的单位是**秒**: 查询口 `GetRandomBuffInterval()` 内部
--    `* IN_MILLISECONDS` 转成毫秒(旧核心如此, 见 FixedTimeBG.h ★)。
-- ⚠️ `随机光环ID1..5` 允许为 0(未配置): 装载时按 `sSpellMgr->GetSpellInfo(id) != nullptr` 过滤,
--    移除时对 0 调 `RemoveAura(0)` 是空操作 —— 都是旧核心的既有行为, 不要加 `NOT NULL` 之外的约束。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__战场` (
    `战场类型`               INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '战场类型 BattlegroundTypeId(旧 bgTypeId)',
    `胜利奖励模板ID`         INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '战场结束时胜方达标奖励模板 ID(_模板_奖励)',
    `失败奖励模板ID`         INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '战场结束时败方达标奖励模板 ID',
    `结束击杀人数`           INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '击杀数达到该值结束战场(新核心无钩子, 见 features.txt 已知差异 2)',
    `获得奖励最小击杀数`     INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '发奖门槛: 击杀数(0 = 恒真)',
    `获得奖励最小被杀数`     INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '发奖门槛: 被杀数(0 = 恒真)',
    `获得奖励最小伤害值`     INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '发奖门槛: 伤害量(0 = 恒真)',
    `获得奖励最小治疗值`     INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '发奖门槛: 治疗量(0 = 恒真)',
    `资源或旗帜`             INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '战场资源/旗帜上限(覆盖各战场子类常量; 新核心无钩子)',
    `是否跨阵营`             TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 跨阵营战场(新核心无钩子, 见 features.txt 已知差异 1)',
    `最低血量`               INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '进战场时改写的血量上限(新核心无钩子)',
    `随机光环间隔时间`       INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '随机光环间隔(**秒**; 0 = 不发; 查询时 *1000 转毫秒)',
    `随机光环ID1`            INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '候选随机光环 1(spell id; 0 = 空槽)',
    `随机光环ID2`            INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '候选随机光环 2',
    `随机光环ID3`            INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '候选随机光环 3',
    `随机光环ID4`            INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '候选随机光环 4',
    `随机光环ID5`            INT UNSIGNED     NOT NULL DEFAULT 0 COMMENT '候选随机光环 5',
    `战场名称`               VARCHAR(255)     NOT NULL DEFAULT '' COMMENT '播报用战场名(随机光环提示前缀)',
    KEY `战场类型` (`战场类型`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='定时战场配置(序位 47b-1, 旧 __战场 / _battleground)';
