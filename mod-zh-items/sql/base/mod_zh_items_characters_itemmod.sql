-- mod-zh-items / 序位 20: ItemMod 物品改造(含解绑 / 每日上限)
-- 本文件目标库: **角色库 acore_characters**。导入:
--     mysql -u<user> -p acore_characters < mod_zh_items_characters_itemmod.sql
-- (迁移块用 DATABASE() 判定; 若连接未指定默认库, DATABASE() 返回 NULL, 迁移会被**静默跳过**,
--  所以务必带上库名。世界库侧的对象见 mod_zh_items_world.sql。)
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   角色库表用无前缀 `_名称`; 这两张表旧核心无中文名, 中文名由本次约定确定。
--
-- 列名必须与 ItemModState.cpp / ItemMod.cpp 中的 SQL 一致, 不要随意改名:
--   ItemModState.cpp:75   SELECT 物品GUID, 是否已解绑 FROM _物品_解绑记录
--   ItemModState.cpp:96   INSERT INTO _物品_解绑记录 (物品GUID, 是否已解绑) ... ON DUPLICATE KEY UPDATE 是否已解绑 = ?
--   ItemMod.cpp:1041      DELETE FROM _物品_每日上限记录                      (每日重置, 等价旧核心 TRUNCATE)
--   ItemMod.cpp:1053      SELECT 物品ID, 今日已获得 FROM _物品_每日上限记录 WHERE 角色GUID = ?
--   ItemMod.cpp:1084      INSERT INTO _物品_每日上限记录 (角色GUID, 物品ID, 今日已获得) ... ON DUPLICATE KEY UPDATE 今日已获得 = ?
--
-- --------------------------------------------------------------------------------------------------
-- 这两张表为什么存在(旧核心的做法 / 新核心的替代):
--
--   1) 每日上限
--        旧核心: Player::PDayLimitItemMap(内存) + 角色库表 `character_day_item`(guid, entry, count),
--                由 Player::InitDayLimitItem / CanStoreDayLimitItem 读写,
--                World.cpp 每日重置时走 CHAR_DEL_ITEM_DAY(= TRUNCATE character_day_item)。
--        新核心: 内存侧改挂 ItemModPlayerState::dayLimitItems(见 ItemModState.h, 随会话生命周期),
--                持久化侧改本模块自管的 `_物品_每日上限记录`。
--        迁移: 旧表 `character_day_item` 整体 RENAME 过来并改列名, 数据不丢。
--
--   2) 解绑标记
--        旧核心: 直接给核心表 item_instance **加了一列** `unbind`
--                (见旧核心 Item.cpp 的 CHAR_REP_ITEM_INSTANCE / CHAR_SEL_ITEM_INSTANCE 列表,
--                 以及 Item.h 的 `bool UnBinded;`)。
--        新核心: 零核心改动红线 -> 不能动 item_instance。改为模块自管 `_物品_解绑记录`。
--        迁移: 把旧库 item_instance 里 unbind = 1 的行搬过来。
--              **刻意不 DROP item_instance.unbind** —— 那是核心表, 本模块不碰;
--              留着的后果只是新核心写 item_instance 时不再列出该列, 旧值静默保留, 无副作用。
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   两张表都是存量玩家数据, 统一只写 `CREATE TABLE IF NOT EXISTS`, **刻意不加 DROP TABLE**。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- [存量迁移 1] character_day_item -> _物品_每日上限记录
--
-- !! 本段必须位于下方 CREATE TABLE 之前 !!
--    若先执行 CREATE TABLE IF NOT EXISTS `_物品_每日上限记录`, 中文表就被建出来了, 迁移守卫的
--    "新表不存在" 条件随即失效, 线上库里的旧每日上限数据将永远迁不过来。
--
-- 不使用 DELIMITER / 存储过程: 本目录的 SQL 由运维手工导入, 可能使用 GUI 客户端,
-- 而 GUI 不保证支持 DELIMITER。SET @sql + PREPARE/EXECUTE 是纯普通语句, 到处都能跑。
-- ==================================================================================================

-- 1.1) 表改名: character_day_item -> _物品_每日上限记录
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'character_day_item');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_每日上限记录');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `character_day_item` TO `_物品_每日上限记录`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- 1.2) 列改名: guid/count -> 角色GUID/今日已获得 (entry -> 物品ID)
--      守卫用 COLUMNS(旧列是否还在), 因此表改名成功后才会执行, 且重复执行安全。
--      逐列判定而不是一次 ALTER: 若上次迁移中途失败, 已改过的列不会让整条 ALTER 报 "Unknown column"。
SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_每日上限记录'
                      AND COLUMN_NAME = 'guid');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_每日上限记录` '
              'CHANGE COLUMN `guid`  `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''角色 GUID'', '
              'CHANGE COLUMN `entry` `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 entry'', '
              'CHANGE COLUMN `count` `今日已获得` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''当日已获得数量''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- 1.3) 补主键: 新核心用 ON DUPLICATE KEY UPDATE 写这张表, 没有唯一键时每次写入都会新增一行,
--      同一天反复获得同一物品会让表无限膨胀, 且 SELECT 回来的是多行重复。
--      旧表只有普通索引(甚至无索引), 所以这里按需补。守卫 = 当前不存在名为 PRIMARY 的索引。
SET @has_pk = (SELECT COUNT(*) FROM information_schema.STATISTICS
               WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_每日上限记录'
                 AND INDEX_NAME = 'PRIMARY');
-- 只有表存在时才补; 表不存在(全新库)时下方 CREATE TABLE 自带主键。
SET @tbl_exists = (SELECT COUNT(*) FROM information_schema.TABLES
                   WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_每日上限记录');
SET @sql = IF(@tbl_exists = 1 AND @has_pk = 0,
              'ALTER TABLE `_物品_每日上限记录` ADD PRIMARY KEY (`角色GUID`, `物品ID`)',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- ==================================================================================================
-- [建表] 全新库 / 已迁移库都是 no-op, 幂等
-- ==================================================================================================

-- 2.1) 解绑记录: 物品实例 GUID -> 是否已被解绑工具解除绑定
--      ItemModState.cpp 里 g_itemUnbinded 的全量镜像, LoadItemUnbindedAll() 启动时整表读入内存。
--      PRIMARY KEY (物品GUID) 是 SetItemUnbinded 的 ON DUPLICATE KEY UPDATE 能生效的前提。
CREATE TABLE IF NOT EXISTS `_物品_解绑记录` (
  `物品GUID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品实例 GUID (item_instance.guid)',
  `是否已解绑`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0=未解绑, 1=已解绑(重新装备时不自动绑定)',
  PRIMARY KEY (`物品GUID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='mod-zh-items ItemMod: 已解绑物品清单';

-- 2.2) 每日上限记录: 角色 -> 物品 -> 当日已获得数量
--      每日重置时整表 DELETE (ItemMod::ResetDayLimitItem), 与旧核心 TRUNCATE character_day_item 等价。
--      PRIMARY KEY (角色GUID, 物品ID) 是 AddDayLimitItemCount 的 ON DUPLICATE KEY UPDATE 能生效的前提。
CREATE TABLE IF NOT EXISTS `_物品_每日上限记录` (
  `角色GUID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID (characters.guid)',
  `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 entry (item_template.entry)',
  `今日已获得`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '当日已获得数量, 每日 6:00 重置',
  PRIMARY KEY (`角色GUID`, `物品ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='mod-zh-items ItemMod: 每日上限物品当日计数';

-- ==================================================================================================
-- [存量迁移 2] item_instance.unbind -> _物品_解绑记录
--
-- 与迁移 1 不同, 这里的守卫条件**不是** "目标表不存在", 而是 "源列存在 + 目标表为空",
-- 所以本段必须放在 CREATE TABLE **之后**(否则目标表还不存在, INSERT 直接报错)。
-- 上面那条"迁移必须在建表之前"的规则只针对**表改名**型迁移, 不适用于本段, 特此说明以免被"顺手挪上去"。
--
-- 旧核心给核心表 item_instance 加了 `unbind` 列; 新核心没有这一列, 所以:
--   - 列不存在(全新库 / 已迁移库) -> 整段跳过;
--   - 列存在(直接拿旧核心线上 dump 导入的库) -> 把 unbind = 1 的物品搬进模块表。
-- 用 INSERT IGNORE 而不是 INSERT: 源表理论上可能有重复 guid(历史脏数据), 不能让整个迁移因
-- 一条重复键报错中断。目标表为空才执行, 因此不会覆盖模块上线后产生的新数据。
-- ==================================================================================================

SET @has_src_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'item_instance'
                      AND COLUMN_NAME = 'unbind');
SET @has_row = (SELECT COUNT(*) FROM `_物品_解绑记录`);
SET @sql = IF(@has_src_col = 1 AND @has_row = 0,
              'INSERT IGNORE INTO `_物品_解绑记录` (`物品GUID`, `是否已解绑`) '
              'SELECT `guid`, 1 FROM `item_instance` WHERE `unbind` = 1',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 本文件不涉及、但本批功能依赖的角色库对象 (随线上 dump 导入):
--   item_instance.unbind   -> 仅在**旧核心**库里存在; 本模块不读不写, 只在上面的迁移里当数据源。
--                             新核心写入 item_instance 的语句不含该列, 旧值静默保留, 无副作用。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- [序位 20 ItemMod / NoPatchItem] 无补丁物品实例状态
--
-- 旧核心的做法: 直接给**核心表 item_instance 加了 9 个自定义列** ——
--   spells / stats / damages / name / leveldata / mapdata / delay / tempindex / unbind
--   (见旧核心 common/Database/Implementation/CharacterDatabase.cpp:129-130 的
--    CHAR_REP_ITEM_INSTANCE / CHAR_UPD_ITEM_INSTANCE)。
--   其中 `unbind` 已由本文件上半部分迁到 `_物品_解绑记录`, 剩下 8 列由本表承接。
--
-- 新核心: 零核心改动红线 -> 不能动 item_instance。改为模块自管 `_物品_无补丁实例`。
--
-- 为什么必须落库(而不是像别的模块状态那样只放内存):
--   无补丁物品的 属性/技能/伤害 是**创建时随机掷出来**的, 无法由 entry 重算。
--   不落库 = 每次重启, 全服无补丁物品都退化成它的基础 entry(随机属性/技能全丢)。
--
-- 与 `_物品_解绑记录` 同构: 模块启动时整表读进内存(全局 map, 键 = 物品 GUID 低位),
--   创建 / 升级 / 合成时同步写, 物品被销毁时删。
--
-- 键的选择: 用 `item_instance.guid` —— 与旧核心同键, 存量迁移可直接列对列对拷。
--
-- 关于 DROP TABLE: 存量玩家数据, 只写 CREATE TABLE IF NOT EXISTS, 刻意不加 DROP。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_物品_无补丁实例` (
  `物品GUID`   INT UNSIGNED    NOT NULL DEFAULT 0  COMMENT '物品实例 GUID (item_instance.guid)',
  `物品ID`     INT UNSIGNED    NOT NULL DEFAULT 0  COMMENT '基础物品 entry (item_template.entry)',
  `名称`       VARCHAR(255)    NOT NULL DEFAULT '' COMMENT '实例自定义物品名(前缀 + 原名 + 后缀)',
  `等级数据`   BIGINT UNSIGNED NOT NULL DEFAULT 0  COMMENT '打包标签: entry<<32 | 等级<<24 | 品质<<16 | 物品等级',
  `地图数据`   BIGINT UNSIGNED NOT NULL DEFAULT 0  COMMENT '打包标签: mapId<<32 | 等级<<24 | 难度<<16 | 挑战层',
  `模板索引`   INT UNSIGNED    NOT NULL DEFAULT 0  COMMENT '地图模板索引(非地图来源时为 0)',
  `攻速`       INT UNSIGNED    NOT NULL DEFAULT 0  COMMENT '实例武器速度(毫秒)',
  `技能`       TEXT DEFAULT NULL COMMENT '5 组, 空格分隔; 每组 7 项逗号分隔: 类别,类别冷却,充能,冷却,技能ID,PPM,触发类型',
  `属性`       TEXT DEFAULT NULL COMMENT '10 组, 空格分隔; 每组 2 项逗号分隔: 类型,数值',
  `伤害`       TEXT DEFAULT NULL COMMENT '2 组, 空格分隔; 每组 3 项逗号分隔: 最大,最小,类型',
  PRIMARY KEY (`物品GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品实例状态(NoPatchItem)';

-- --------------------------------------------------------------------------------------------------
-- [存量迁移] 旧核心 item_instance 的 8 个自定义列 -> `_物品_无补丁实例`
--
-- 守卫 = "源列存在 + 目标表为空", 所以本段必须放在 CREATE TABLE **之后**。
--   - 源列不存在(全新库 / 已迁移库) -> 整段跳过;
--   - 源列存在(直接拿旧核心线上 dump 导入的库) -> 把 leveldata > 0 或 mapdata > 0 的物品搬过来。
--
-- 串格式**原样保留**(技能/属性/伤害三列都是旧核心写的空格分组 + 逗号分项文本),
-- 因此这里是纯列对列拷贝, 不做任何重新序列化 —— 这也让 `Item::SaveToDB` 那套格式成为唯一权威。
-- ==================================================================================================

SET @has_src_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'item_instance'
                      AND COLUMN_NAME = 'leveldata');
SET @has_row = (SELECT COUNT(*) FROM `_物品_无补丁实例`);
SET @sql = IF(@has_src_col = 1 AND @has_row = 0,
              'INSERT IGNORE INTO `_物品_无补丁实例` '
              '(`物品GUID`, `物品ID`, `名称`, `等级数据`, `地图数据`, `模板索引`, `攻速`, `技能`, `属性`, `伤害`) '
              'SELECT `guid`, `itemEntry`, IFNULL(`name`, ''''), IFNULL(`leveldata`, 0), IFNULL(`mapdata`, 0), '
              'IFNULL(`tempindex`, 0), IFNULL(`delay`, 0), `spells`, `stats`, `damages` '
              'FROM `item_instance` WHERE `leveldata` > 0 OR `mapdata` > 0',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;
