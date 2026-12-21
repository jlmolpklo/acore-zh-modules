-- mod-zh-base / 序位 4: DataLoader 数据加载
-- 表结构参照旧核心线上库 (世界库 acore_world)。
-- 数据内容由线上 mysqldump 导出导入, 此处仅保证表存在。
--
-- ⚠️ 存量表绝不 DROP(CONVENTIONS.md §3): 本文件原有的 5 处 `DROP TABLE IF EXISTS` 已于 2026-09-18
--    移除 —— 这些表在线上库**已存在且有运营数据**(旧核心中文表名 = 线上真实表名), 运维若按
--    "先导 dump、后跑模块 SQL" 的顺序执行, DROP 会把配置整表抹掉。仅保留 `CREATE TABLE IF NOT EXISTS`
--    (线上已存在时是空操作), 两种导入顺序都安全。

CREATE TABLE IF NOT EXISTS `_坐骑_使用区域` (
    `坐骑技能ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '坐骑技能 ID',
    `是否允许室内使用` TINYINT UNSIGNED NOT NULL DEFAULT 0,
    `是否允许副本使用` TINYINT UNSIGNED NOT NULL DEFAULT 0,
    `是否允许战场使用` TINYINT UNSIGNED NOT NULL DEFAULT 0,
    `禁用地图ID1` INT NOT NULL DEFAULT -1,
    `禁用地图ID2` INT NOT NULL DEFAULT -1,
    `禁用地图ID3` INT NOT NULL DEFAULT -1,
    `禁用地图ID4` INT NOT NULL DEFAULT -1,
    `禁用地图ID5` INT NOT NULL DEFAULT -1,
    `禁用地图ID6` INT NOT NULL DEFAULT -1,
    `禁用地图ID7` INT NOT NULL DEFAULT -1,
    `禁用地图ID8` INT NOT NULL DEFAULT -1,
    `禁用地图ID9` INT NOT NULL DEFAULT -1,
    `禁用地图ID10` INT NOT NULL DEFAULT -1,
    PRIMARY KEY (`坐骑技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '坐骑使用区域限制(DataLoader)';

CREATE TABLE IF NOT EXISTS `__连杀` (
    `连杀数量` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '连杀数量阈值',
    `连杀奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0,
    `终结奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0,
    `提示类型` INT UNSIGNED NOT NULL DEFAULT 0,
    `连杀奖励类型` INT UNSIGNED NOT NULL DEFAULT 0,
    `终结奖励类型` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`连杀数量`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '连杀奖励配置(DataLoader)';

CREATE TABLE IF NOT EXISTS `_物品_购买幻化` (
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0,
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '幻化购买配置(DataLoader)';

CREATE TABLE IF NOT EXISTS `_属性调整_玩家掉率修改` (
    `玩家GUID` INT UNSIGNED NOT NULL DEFAULT 0,
    `掉落倍率` FLOAT NOT NULL DEFAULT 1.0,
    PRIMARY KEY (`玩家GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '玩家掉率倍率修改(DataLoader)';

CREATE TABLE IF NOT EXISTS `_属性调整_地域可视距离` (
    `地域ID` INT UNSIGNED NOT NULL DEFAULT 0,
    `可视距离` FLOAT NOT NULL DEFAULT 0.0,
    PRIMARY KEY (`地域ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '地域可视距离调整(DataLoader)';

-- 聊天屏蔽词。
-- ⚠️ 这是序位 4 的**第 6 张表** —— 2026-09-18 补齐。此前迁移时漏掉了它:
--    旧 `DataLoader::Load()` 共读 6 张表(坐骑/连杀/幻化购买/玩家掉率/地域可视距离/聊天屏蔽词),
--    本模块最初只迁了前 5 张, 而 `DirtyWordVector` 的**消费点在核心文件**
--    (`src/server/game/Handlers/ChatHandler.cpp:305` 的 `sString->Replace(msg, *itr, "***")`),
--    零核心改动下改由 `PlayerScript::OnPlayerBeforeSendChatMessage` 接管(见 ModZhBaseLoader.cpp)。
-- 旧核心双表名分支: `CONFIG_ZHCN_DB ? "SELECT 屏蔽词 FROM __聊天屏蔽词列表" : "SELECT DirtyWord FROM _dirtyword"`
--    ⇒ 线上跑中文分支, `__聊天屏蔽词列表` 即线上真实表名, 沿用、零迁移。英文表 `_dirtyword` 不迁移。
-- ⚠️ 不设主键: 旧核心从未提供该表 DDL, 且它是"运营手工维护的词表"(可能重复词)。
--    ⚠️ 运营注意: **不要留空行**(空串)或只含 `*` 的行 —— `CoreString::Replace` 的前进量是替换串
--       长度, 这两类词会让替换死循环、挂住世界会话线程。代码侧已加跳过守卫, 但表里最好也别留。
CREATE TABLE IF NOT EXISTS `__聊天屏蔽词列表` (
    `屏蔽词` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '需在聊天中替换为 *** 的词; 空串或 * 会被代码跳过'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '聊天屏蔽词表(DataLoader)';