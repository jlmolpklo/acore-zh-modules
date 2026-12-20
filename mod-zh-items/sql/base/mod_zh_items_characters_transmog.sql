-- mod-zh-items / 序位 17: Transmogrification 幻化
-- 本文件目标库: **角色库 acore_characters**。导入:
--     mysql -u<user> -p acore_characters < mod_zh_items_characters_transmog.sql
-- (迁移块用 DATABASE() 判定; 若连接未指定默认库, DATABASE() 返回 NULL, 迁移会被**静默跳过**,
--  所以务必带上库名。世界库侧的对象见 mod_zh_items_world.sql。)
--
-- 列名必须与 Transmogrification.cpp / Transmogrifier.cpp 中的 SELECT/REPLACE 顺序一致,
-- 不要调整列顺序 (内核按位置取值 fields[i])。
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   角色库表用无前缀 `_名称`; 这两张表旧核心无中文名(上游 mod 命名), 中文名由本次约定确定。
--
-- 另: 幻化购买配置表 `_物品_购买幻化` 属世界库, 由 mod-zh-base 的 DataLoader 自管
--     (见 mod-zh-base/sql/base/mod_zh_base_world_dataloader.sql), 此处不重复建表。
--
-- 另: 本功能依赖世界库 acore_string 中的以下提示文本行(编号与旧核心枚举一一对应,
--     文本内容由线上 mysqldump 导入, 此处不写死以免覆盖线上文案):
--     11100 LANG_ERR_TRANSMOG_OK                  幻化成功
--     11101 LANG_ERR_TRANSMOG_INVALID_SLOT        部位非法
--     11102 LANG_ERR_TRANSMOG_INVALID_SRC_ENTRY   占位(代码未使用, 但编号必须保留)
--     11103 LANG_ERR_TRANSMOG_MISSING_SRC_ITEM    缺少幻化源物品
--     11104 LANG_ERR_TRANSMOG_MISSING_DEST_ITEM   缺少被幻化装备
--     11105 LANG_ERR_TRANSMOG_INVALID_ITEMS       两件物品不能互相幻化
--     11106 LANG_ERR_TRANSMOG_NOT_ENOUGH_MONEY    金币不足
--     11107 LANG_ERR_TRANSMOG_NOT_ENOUGH_TOKENS   代币不足
--     11108 LANG_ERR_UNTRANSMOG_OK                取消幻化成功
--     11109 LANG_ERR_UNTRANSMOG_NO_TRANSMOGS      没有可取消的幻化
--     11110 LANG_PRESET_ERR_INVALID_NAME          套装名非法
--     缺失时内核会直接回显 "No entry for acore_string (N) in DB.", 便于定位。
--
-- 另: 世界库还需两处配置(同样随线上库导入, 不在本文件内建):
--   creature_template.ScriptName = 'Creature_Transmogrify'  -> 幻化主 NPC
--   creature_template.ScriptName = 'TRANS_ITEM_NPC'         -> 购买幻化物品 NPC
--   npc_text.ID = 50000 (Transmogrification.TransmogNpcText) / 50001 (Transmogrification.SetNpcText)
--   两个 ID 可通过 worldserver.conf 的 [Transmogrification] 段调整, 需与 npc_text 表一致。

-- ==================================================================================================
-- [存量迁移] 英文表名 -> 中文表名。全新库 / 已迁移库自动跳过, 幂等, 可重复执行。
--
-- !! 本段必须位于下方 CREATE TABLE 之前 !!
--    若先执行 CREATE TABLE IF NOT EXISTS `_幻化`, 中文表就被建出来了, 迁移守卫的
--    "新表不存在" 条件随即失效, 线上库里的旧幻化数据将永远迁不过来。
--
-- 不使用 DELIMITER / 存储过程: 本目录的 SQL 由运维手工导入, 可能使用 GUI 客户端,
-- 而 GUI 不保证支持 DELIMITER。SET @sql + PREPARE/EXECUTE 是纯普通语句, 到处都能跑。
-- ==================================================================================================

-- 1) 表改名: custom_transmogrification -> _幻化
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'custom_transmogrification');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_幻化');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `custom_transmogrification` TO `_幻化`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- 2) 列改名: _幻化 的 GUID/FakeEntry/Owner -> 物品GUID/幻化物品ID/角色GUID
--    守卫用 COLUMNS(旧列是否还在), 因此表改名成功后才会执行, 且重复执行安全。
SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_幻化'
                      AND COLUMN_NAME = 'GUID');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_幻化` '
              'CHANGE COLUMN `GUID`      `物品GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 GUID'', '
              'CHANGE COLUMN `FakeEntry` `幻化物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''幻化外观物品 ID'', '
              'CHANGE COLUMN `Owner`     `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''所属角色 GUID''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- 3) 表改名: custom_transmogrification_sets -> _幻化套装
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'custom_transmogrification_sets');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_幻化套装');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `custom_transmogrification_sets` TO `_幻化套装`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- 4) 列改名: _幻化套装 的 Owner/PresetID/SetName/SetData -> 角色GUID/预设编号/预设名称/预设数据
SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_幻化套装'
                      AND COLUMN_NAME = 'Owner');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_幻化套装` '
              'CHANGE COLUMN `Owner`    `角色GUID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''所属角色 GUID'', '
              'CHANGE COLUMN `PresetID` `预设编号` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''预设编号'', '
              'CHANGE COLUMN `SetName`  `预设名称` VARCHAR(255) NOT NULL DEFAULT '''' COMMENT ''预设名称'', '
              'CHANGE COLUMN `SetData`  `预设数据` TEXT DEFAULT NULL COMMENT ''部位-外观对, 空格分隔''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- ==================================================================================================
-- 建表
--
-- 这两张表是**存量线上表**(含玩家幻化数据), 因此:
--   - 只写 CREATE TABLE IF NOT EXISTS, **刻意不加 DROP TABLE** —— 加 DROP 会清空全部玩家的幻化记录。
--   - 列改名 / 表改名由上方迁移段负责, 此处只保证全新库能建出正确的结构。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 单件幻化记录: 每件被幻化的物品一行
--   物品GUID   = item_instance.guid (物品低 GUID)
--   幻化物品ID = 对外展示的幻化物品 ID
--   角色GUID   = 所属角色 GUID
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_幻化` (
    `物品GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 GUID (= item_instance.guid)',
    `幻化物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '幻化外观物品 ID',
    `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属角色 GUID',
    PRIMARY KEY (`物品GUID`),
    KEY `idx_角色GUID` (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '幻化单件记录(Transmogrification)';

-- --------------------------------------------------------------------------------------------------
-- 幻化套装预设 (PRESETS)
--   角色GUID = 所属角色 GUID
--   预设编号 = 预设编号 0 .. MaxTransSets-1
--   预设名称 = 预设名(已过滤 " 与 \)
--   预设数据 = 部位-外观对, 空格分隔: "slot entry slot entry "
--              例: "0 12345 1 23456 " 表示 0 号部位显示 12345, 1 号部位显示 23456
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_幻化套装` (
    `角色GUID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属角色 GUID',
    `预设编号` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '预设编号',
    `预设名称` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '预设名称',
    `预设数据` TEXT DEFAULT NULL COMMENT '部位-外观对, 空格分隔',
    PRIMARY KEY (`角色GUID`, `预设编号`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '幻化套装预设(Transmogrification PRESETS)';
