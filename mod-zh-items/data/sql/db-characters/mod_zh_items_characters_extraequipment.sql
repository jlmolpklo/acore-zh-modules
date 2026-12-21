-- mod-zh-items / 序位 18: ExtraEquipment 双甲
-- 本文件目标库: **角色库 acore_characters**。导入:
--     mysql -u<user> -p acore_characters < mod_zh_items_characters_extraequipment.sql
-- (迁移块用 DATABASE() 判定; 若连接未指定默认库, DATABASE() 返回 NULL, 迁移会被**静默跳过**,
--  所以务必带上库名。世界库侧的对象见 mod_zh_items_world.sql。)
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   角色库表用无前缀 `_名称`; 本表旧核心无中文名, 中文名由本次约定确定。
--
-- 列名与 SELECT 顺序: ExtraEquipment.cpp::LoadPlayerData 取的是
--   (物品ID, 装备位, 附魔列表), Update 写的是 (角色GUID, 物品ID, 装备位, 附魔列表)。
-- 不要调整列顺序 (内核按位置取值 fields[i])。

-- ==================================================================================================
-- [存量迁移] 英文表名 -> 中文表名。全新库 / 已迁移库自动跳过, 幂等, 可重复执行。
--
-- !! 本段必须位于下方 CREATE TABLE 之前 !!
--    若先执行 CREATE TABLE IF NOT EXISTS `_双甲`, 中文表就被建出来了, 迁移守卫的
--    "新表不存在" 条件随即失效, 线上库里的旧双甲数据将永远迁不过来。
--
-- 不使用 DELIMITER / 存储过程: 本目录的 SQL 由运维手工导入, 可能使用 GUI 客户端,
-- 而 GUI 不保证支持 DELIMITER。SET @sql + PREPARE/EXECUTE 是纯普通语句, 到处都能跑。
-- ==================================================================================================

-- 1) 表改名: characters_extra_equipments -> _双甲
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters_extra_equipments');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_双甲');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `characters_extra_equipments` TO `_双甲`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- 2) 列改名: guid/itemEntry/equip_slot/enchantments -> 角色GUID/物品ID/装备位/附魔列表
--    守卫用 COLUMNS(旧列是否还在), 因此表改名成功后才会执行, 且重复执行安全。
SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_双甲'
                      AND COLUMN_NAME = 'guid');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_双甲` '
              'CHANGE COLUMN `guid`         `角色GUID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''角色 GUID'', '
              'CHANGE COLUMN `itemEntry`    `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''双甲物品 ID'', '
              'CHANGE COLUMN `equip_slot`   `装备位`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''装备位 0-18'', '
              'CHANGE COLUMN `enchantments` `附魔列表` VARCHAR(255) NOT NULL DEFAULT '''' COMMENT ''各附魔位 ID, 空格分隔''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- ==================================================================================================
-- 建表
--
-- 本表是**存量线上表**(含玩家双甲数据), 旧核心从未提供过 CREATE TABLE 语句(只在重置指令里做过
-- TRUNCATE characters_extra_equipments)。因此只写 CREATE TABLE IF NOT EXISTS,
-- **刻意不加 DROP TABLE** —— 加 DROP 会清空全部玩家的双甲数据。
--
-- 代码侧 (ExtraEquipment.cpp::Update) 沿用旧核心的 SELECT + UPDATE/INSERT 两步写,
-- 不依赖本文件定义的主键形态。也就是说: 若线上表已存在且主键与本文件不同,
-- 建表语句会被忽略, 功能依然正常工作; 无需迁移数据。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 双甲记录: 每个 (角色, 装备位) 至多一行
--   角色GUID = 角色 GUID (Player::GetGUID().GetCounter())
--   物品ID   = 被吸收的物品 ID (物品本体已销毁, 仅留此 ID 用于还原属性/取回)
--   装备位   = 装备位 (0 .. EQUIPMENT_SLOT_END-1 = 18)
--   附魔列表 = 各附魔位 ID, 空格分隔, 固定 MAX_ENCHANTMENT_SLOT(=12) 段,
--              形如 "0 2343 0 0 0 0 0 0 0 0 0 0 " (PERM_ENCHANTMENT_SLOT .. MAX-1)
-- --------------------------------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS `_双甲` (
    `角色GUID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID',
    `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '双甲物品 ID',
    `装备位`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '装备位 0-18',
    `附魔列表` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '各附魔位 ID, 空格分隔',
    PRIMARY KEY (`角色GUID`, `装备位`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '双甲记录(ExtraEquipment)';

-- --------------------------------------------------------------------------------------------------
-- 本功能依赖的世界库 (acore_world) 对象 —— 均为存量数据, 由线上 mysqldump 导入, 此处不重复建表。
-- 注意: 这些是世界库对象, 本文件是角色库脚本, **不要在本文件里写它们的迁移或建表语句**
--       (迁移块用 DATABASE() 判定, 只在被应用的库上生效)。世界库侧的说明见
--       mod_zh_items_world.sql。
--
--   _物品_双甲        全局倍率配置, 只取第一行 (旧英文名 _itemmod_extra_equipments):
--                       属性倍率         属性倍率   (ExtraEquipment._statMuil)
--                       附魔属性倍率     附魔属性倍率(ExtraEquipment._enchantStatMuil)
--                       是否可以取回     是否允许取回原物品(_originItemBack)
--                      表缺失时按 1.0 / 1.0 / false 降级, 不会崩。
--
--   _物品_双甲列表    可吸收物品白名单 (旧英文名 _itemmod_extra_equipments_enable):
--                       物品ID
--                      表为空 ⇒ 不做白名单限制, 任何护甲/武器都可吸收;
--                      表非空 ⇒ 仅白名单内的物品可吸收 (见 IsForSlot)。
--
--   creature_template.ScriptName = 'NPCExtraEquipment'  -> 双甲主 NPC
--                                    (CreatureScript 按 creature_template.ScriptName 查找,
--                                     与旧核心 NPCExtraEquipment 的注册名保持一致)
--
--   另: 第一层菜单以 creature->GetEntry() 作为 npc_text 标题 ID, 因此该 NPC 的 entry
--       最好在 npc_text 表中有对应行; 缺失时仅标题为空, 不影响功能。
--       第二层菜单统一使用 DEFAULT_GOSSIP_MESSAGE, 无 DB 依赖。
-- --------------------------------------------------------------------------------------------------
