-- mod-zh-items / 世界库对象: GS(序位 15) / ItemSet(序位 16) / ExtraEquipment(序位 18) /
--                               RandomEnchant(序位 19) / ItemMod(序位 20) 的世界库侧
-- 本文件目标库: **世界库 acore_world**。
--
-- --------------------------------------------------------------------------------------------------
-- 为什么按库分文件:
--   下方迁移块用 information_schema + DATABASE() 判定, 而 DATABASE() 取的是**当前连接的默认库**。
--   所以一个迁移块只对它被应用的那个库生效。角色库脚本与世界库脚本必须分开成两个文件,
--   各自用对应库的客户端导入:
--     mysql ... acore_world      < mod_zh_items_world.sql
--     mysql ... acore_characters < mod_zh_items_characters_transmog.sql
--     mysql ... acore_characters < mod_zh_items_characters_extraequipment.sql
--     mysql ... acore_characters < mod_zh_items_characters_itemmod.sql          (序位 20 ItemMod)
--   把世界库的迁移写在角色库文件里, 结果就是"跑完没报错但什么都没发生"。
-- --------------------------------------------------------------------------------------------------
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   世界库表用 `_类别_名称`。
--
-- --------------------------------------------------------------------------------------------------
-- 本文件涉及的表, 分两类:
--
--   A) 旧核心**已有**中文名的表 —— 线上库本来就是中文名, **不需要迁移**:
--        _itemmod_extra_equipments         -> `_物品_双甲`        (旧核心 CONFIG_ZHCN_DB 中文分支)
--        _itemmod_extra_equipments_enable  -> `_物品_双甲列表`
--        _itemmod_extract_enchant          -> `_物品_附魔提取与覆盖`  (序位 19)
--        ItemMod(序位 20) 的 17 张表, 见 CONVENTIONS.md §4.1
--      这里只补一个"若线上是英文名"的兜底迁移, 正常情况会自动跳过。
--
--   B) 旧核心**没有**中文名的表 —— 线上库是英文名, **必须迁移**:
--        _gs               -> `_装备_评分`      (旧核心该表从未启用)
--        _itemmod_set      -> `_装备_套装`      (旧核心 Load() 首行 return, 未启用)
--        _itemmod_set_items-> `_装备_套装部件`
--
--   C) 新核心下**模块自管**的表(旧核心靠给核心表加列实现, 新核心不允许改核心表):
--        npc_vendor 的 3 个自定义列 reqId / clientSlot / buyMaxCount
--          -> `_物品_商人购买`   (见本文件末尾的"存量列搬迁"块)
--
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   本文件里的表**全部是存量线上表**(数据由线上 mysqldump 导入), 因此统一只写
--   `CREATE TABLE IF NOT EXISTS`, **刻意不加 DROP TABLE**。
--   这与 mod-zh-base / mod-zh-framework 的 sql/base 写法略有不同 —— 那两处是纯配置表,
--   DROP 后可由 dump 重建; 这里若在运维导入 dump **之后**执行本文件, DROP 会直接清空
--   运营手工配好的倍率 / 白名单 / 套装数据。少一个 DROP, 少一次事故。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- [存量迁移] 英文表名 -> 中文表名。全新库 / 已迁移库自动跳过, 幂等, 可重复执行。
--
-- !! 本段必须位于下方 CREATE TABLE 之前 !!
--    若先执行 CREATE TABLE IF NOT EXISTS, 中文表就被建出来了, 迁移守卫的
--    "新表不存在" 条件随即失效, 线上库里的旧数据将永远迁不过来。
--
-- 不使用 DELIMITER / 存储过程: 本目录的 SQL 由运维手工导入, 可能使用 GUI 客户端,
-- 而 GUI 不保证支持 DELIMITER。SET @sql + PREPARE/EXECUTE 是纯普通语句, 到处都能跑。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 1) _gs -> _装备_评分
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_gs');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_装备_评分');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_gs` TO `_装备_评分`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_装备_评分'
                      AND COLUMN_NAME = 'Id');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_装备_评分` '
              'CHANGE COLUMN `Id`   `编号` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''载体 ID: 物品/技能 ID 或隐藏物品 ID'', '
              'CHANGE COLUMN `Type` `类型` VARCHAR(16) NOT NULL DEFAULT '''' COMMENT ''装备 / 技能 / 隐藏物品'', '
              'CHANGE COLUMN `GS`   `评分` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''评分值''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 2) _itemmod_set -> _装备_套装
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_set');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_装备_套装');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_set` TO `_装备_套装`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_装备_套装'
                      AND COLUMN_NAME = 'counts');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_装备_套装` '
              'CHANGE COLUMN `ID`          `套装ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''套装 ID'', '
              'CHANGE COLUMN `counts`      `需求件数` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''触发该条说明所需件数'', '
              'CHANGE COLUMN `spell1`      `技能1`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''件数达标时附加的技能'', '
              'CHANGE COLUMN `spell2`      `技能2`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''件数达标时附加的技能'', '
              'CHANGE COLUMN `spell3`      `技能3`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''件数达标时附加的技能'', '
              'CHANGE COLUMN `description` `说明`     TEXT DEFAULT NULL COMMENT ''套装说明文本''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 3) _itemmod_set_items -> _装备_套装部件
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_set_items');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_装备_套装部件');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_set_items` TO `_装备_套装部件`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_装备_套装部件'
                      AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_装备_套装部件` '
              'CHANGE COLUMN `ID`    `套装ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''所属套装 ID'', '
              'CHANGE COLUMN `entry` `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''部件物品 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 4) 兜底: _itemmod_extra_equipments -> _物品_双甲 (正常情况线上库已是中文名, 自动跳过)
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_extra_equipments');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_双甲');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_extra_equipments` TO `_物品_双甲`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_双甲'
                      AND COLUMN_NAME = 'stat_muil');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_双甲` '
              'CHANGE COLUMN `stat_muil`        `属性倍率`     FLOAT NOT NULL DEFAULT 1.0 COMMENT ''双甲基础属性倍率'', '
              'CHANGE COLUMN `enchant_muil`     `附魔属性倍率` FLOAT NOT NULL DEFAULT 1.0 COMMENT ''双甲附魔属性倍率'', '
              'CHANGE COLUMN `originItemEnable` `是否可以取回` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''1=允许取回原物品''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 5) 兜底: _itemmod_extra_equipments_enable -> _物品_双甲列表
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_extra_equipments_enable');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_双甲列表');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_extra_equipments_enable` TO `_物品_双甲列表`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_双甲列表'
                      AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_双甲列表` '
              'CHANGE COLUMN `entry` `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''可被双甲吸收的物品 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 6) 兜底: _itemmod_extract_enchant -> _物品_附魔提取与覆盖 (序位 19, 正常情况自动跳过)
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_extract_enchant');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_附魔提取与覆盖');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_extract_enchant` TO `_物品_附魔提取与覆盖`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_附魔提取与覆盖'
                      AND COLUMN_NAME = 'CanExtract');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_附魔提取与覆盖` '
              'CHANGE COLUMN `entry`      `物品ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `CanExtract` `是否可以提取附魔` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''1=可被提取附魔'', '
              'CHANGE COLUMN `CanEnchant` `是否可以覆盖附魔` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''1=可被覆盖附魔''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 7) 兜底: _itemmod_creation_enchant -> _物品_自带附魔 (序位 19 / ItemMod, 正常情况自动跳过)
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_creation_enchant');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_自带附魔');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_creation_enchant` TO `_物品_自带附魔`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_自带附魔'
                      AND COLUMN_NAME = 'groupId');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_自带附魔` '
              'CHANGE COLUMN `entry`   `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `groupId` `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的附魔组模板 ID'', '
              'CHANGE COLUMN `slot`    `附魔位置`     TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''附魔槽位'', '
              'CHANGE COLUMN `chance`  `自带附魔几率` FLOAT NOT NULL DEFAULT 0 COMMENT ''掷中该附魔位的几率(%)''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 8) 兜底: _itemmod_enchant_groups -> _模板_附魔组 (序位 19 / ItemMod, 正常情况自动跳过)
--    注意旧核心英文表名是复数 _itemmod_enchant_groups
-- --------------------------------------------------------------------------------------------------
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_enchant_groups');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_模板_附魔组');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_enchant_groups` TO `_模板_附魔组`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_模板_附魔组'
                      AND COLUMN_NAME = 'groupId');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_模板_附魔组` '
              'CHANGE COLUMN `groupId`   `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''附魔组模板 ID'', '
              'CHANGE COLUMN `enchantId` `附魔ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''候选附魔 ID'', '
              'CHANGE COLUMN `chance`    `抽取几率`     FLOAT NOT NULL DEFAULT 0 COMMENT ''组内抽取权重''',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 9) 序位 20 ItemMod: 12 张"表名 + 列名"都要改的存量表
--
-- 这些表在旧核心里走的是 CONFIG_ZHCN_DB 三元表达式: 中文分支即线上库真实表名与列名。
-- 新核心没有该配置项, 因此统一采用中文分支 —— 下面把英文表名/列名兜底迁到中文。
-- 正常情况(线上库已是中文名)两个守卫都会判为"不满足", 整段等价于 DO 0。
--
-- 每张表两段: (a) RENAME TABLE, (b) CHANGE COLUMN。分开写是因为二者守卫条件不同 ——
-- 若把列改名塞进 RENAME 里, 中文库(表名已对)的列就永远改不过来。
-- --------------------------------------------------------------------------------------------------

-- 9.1 _itemmod_on_buy -> _物品_当购买时
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_on_buy');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当购买时');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_on_buy` TO `_物品_当购买时`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当购买时' AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_当购买时` '
              'CHANGE COLUMN `entry` `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `reqId` `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''购买所需的需求模板 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.2 _itemmod_on_equip -> _物品_当装备时
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_on_equip');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当装备时');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_on_equip` TO `_物品_当装备时`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当装备时' AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_当装备时` '
              'CHANGE COLUMN `entry` `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `reqId` `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''装备所需的需求模板 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.3 _itemmod_on_sale -> _物品_当售卖时
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_on_sale');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当售卖时');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_on_sale` TO `_物品_当售卖时`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当售卖时' AND COLUMN_NAME = 'rewId');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_当售卖时` '
              'CHANGE COLUMN `entry`     `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `rewId`     `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''卖出后发放的奖励模板 ID'', '
              'CHANGE COLUMN `rewChance` `获得奖励几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''发放奖励的几率(1-100)'', '
              'CHANGE COLUMN `command`   `GM命令组`     TEXT DEFAULT NULL COMMENT ''卖出后执行的命令组''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.4 _itemmod_on_use -> _物品_当使用时
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_on_use');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当使用时');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_on_use` TO `_物品_当使用时`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_当使用时' AND COLUMN_NAME = 'spell1');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_当使用时` '
              'CHANGE COLUMN `entry`     `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `reqId`     `需求模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''使用所需的需求模板 ID'', '
              'CHANGE COLUMN `rewId`     `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''使用后发放的奖励模板 ID'', '
              'CHANGE COLUMN `rewChance` `获得奖励几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''发放奖励的几率(1-100)'', '
              'CHANGE COLUMN `command`   `GM命令组`     TEXT DEFAULT NULL COMMENT ''使用后执行的命令组'', '
              'CHANGE COLUMN `spell1`    `触发技能ID1`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''使用后触发的技能 1'', '
              'CHANGE COLUMN `spell2`    `触发技能ID2`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''使用后触发的技能 2'', '
              'CHANGE COLUMN `spell3`    `触发技能ID3`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''使用后触发的技能 3''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.5 _itemmod_description -> _物品_额外描述
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_description');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_额外描述');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_description` TO `_物品_额外描述`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_额外描述' AND COLUMN_NAME = 'HeroText');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_额外描述` '
              'CHANGE COLUMN `Entry`       `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `Description` `额外描述`   TEXT DEFAULT NULL COMMENT ''普通难度下追加的物品描述'', '
              'CHANGE COLUMN `HeroText`    `英雄模式文本` TEXT DEFAULT NULL COMMENT ''英雄模式下追加的物品描述''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.6 _itemmod_rate_stone -> _物品_几率宝石
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_rate_stone');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_几率宝石');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_rate_stone` TO `_物品_几率宝石`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_几率宝石' AND COLUMN_NAME = 'rate');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_几率宝石` '
              'CHANGE COLUMN `entry` `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''宝石物品 ID'', '
              'CHANGE COLUMN `type`  `类型`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''作用类型, 见 RateStoneTypes'', '
              'CHANGE COLUMN `rate`  `提高成功几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''持有时提高的成功几率(%)''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.7 _itemmod_unbind -> _物品_解除绑定
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_unbind');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_解除绑定');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_unbind` TO `_物品_解除绑定`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_解除绑定' AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_解除绑定` '
              'CHANGE COLUMN `entry` `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `reqId` `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''解绑消耗的需求模板 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.8 _itemmod_gem_remove -> _物品_移除宝石
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_gem_remove');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_移除宝石');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_gem_remove` TO `_物品_移除宝石`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_移除宝石' AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_移除宝石` '
              'CHANGE COLUMN `entry`  `宝石物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''要摘除的宝石物品 ID'', '
              'CHANGE COLUMN `reqId`  `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''摘除消耗的需求模板 ID'', '
              'CHANGE COLUMN `chance` `成功几率`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''摘除成功几率(%)''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.9 _itemmod_exchange_item -> _物品_升级
--     注意: 英文名是 _itemmod_exchange_item, 不存在 _itemmod_upgrade 这张表。
--           `upFlag` 列区分 0=升级 / 1=强化。
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_exchange_item');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_升级');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_exchange_item` TO `_物品_升级`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_升级' AND COLUMN_NAME = 'upFlag');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_升级` '
              'CHANGE COLUMN `item`          `物品ID`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''原物品 ID'', '
              'CHANGE COLUMN `exchangedItem` `升级后物品ID`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''成功后获得的物品 ID'', '
              'CHANGE COLUMN `reqId`         `需求模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级消耗的需求模板 ID'', '
              'CHANGE COLUMN `chance`        `成功几率`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级成功几率(%)'', '
              'CHANGE COLUMN `upFlag`        `升级方式`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''0=升级 1=强化'', '
              'CHANGE COLUMN `rewIdOnFail`   `失败时奖励模板ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''失败时发放的奖励模板 ID'', '
              'CHANGE COLUMN `destroyOnFail` `失败时是否摧毁原物品` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''1=失败时摧毁原物品'', '
              'CHANGE COLUMN `keepEnchant`   `升级后是否保留附魔效果` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''1=升级后保留原有附魔''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.10 _itemmod_strengthen_item -> _物品_强化
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_strengthen_item');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_强化');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_strengthen_item` TO `_物品_强化`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_强化' AND COLUMN_NAME = 'enchant_id');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_强化` '
              'CHANGE COLUMN `enchant_id`        `附魔ID`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''本条附魔 ID'', '
              'CHANGE COLUMN `prev_enchant_id`   `上级附魔ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''前置附魔 ID(0=无前置)'', '
              'CHANGE COLUMN `enchantReqId`      `需求模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''强化消耗的需求模板 ID'', '
              'CHANGE COLUMN `removeEnchantRewId` `移除时附魔奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''移除该附魔时返还的奖励模板 ID'', '
              'CHANGE COLUMN `description`       `菜单文本`             TEXT DEFAULT NULL COMMENT ''菜单中显示的附魔名'', '
              'CHANGE COLUMN `chance`            `成功几率`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''强化成功几率(%)'', '
              'CHANGE COLUMN `itemMask`          `物品类型掩码`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''可强化物品类型掩码, 见 ITEM_MASK'', '
              'CHANGE COLUMN `flagMask`          `分组掩码`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''分组掩码'', '
              'CHANGE COLUMN `classMask`         `职业掩码`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''可强化的职业掩码''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.11 _itemmod_gem_limit -> _物品_宝石上限
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_gem_limit');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_宝石上限');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_gem_limit` TO `_物品_宝石上限`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_宝石上限' AND COLUMN_NAME = 'limitCount');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_宝石上限` '
              'CHANGE COLUMN `entry`      `宝石物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''宝石物品 ID'', '
              'CHANGE COLUMN `limitCount` `数量上限`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''全身最多可镶嵌的数量''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.12 _itemmod_refresh -> _物品_刷新附魔
--      中文表有 6 列(含 `是否需要当前位置有附魔`), 而旧核心英文分支的 SELECT 只写了 5 列,
--      代码却读 fields[5] —— 英文分支本身越界。这里按**中文分支**建 6 列。
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_refresh');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_刷新附魔');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_refresh` TO `_物品_刷新附魔`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_刷新附魔' AND COLUMN_NAME = 'groupId');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_刷新附魔` '
              'CHANGE COLUMN `entry`      `物品ID`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `groupId`    `附魔组模板ID`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''刷新时抽取的附魔组模板 ID'', '
              'CHANGE COLUMN `reqId`      `需求模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''刷新消耗的需求模板 ID'', '
              'CHANGE COLUMN `slot`       `附魔位置`             TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''目标附魔槽位'', '
              'CHANGE COLUMN `gossipText` `菜单文本`             TEXT DEFAULT NULL COMMENT ''鉴定菜单说明文本''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 9.12b 补列: `是否需要当前位置有附魔`(中文库若缺该列则补上, 避免 SELECT 报 Unknown column)
SET @has_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_刷新附魔'
                  AND COLUMN_NAME = '是否需要当前位置有附魔');
SET @has_tbl = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_刷新附魔');
SET @sql = IF(@has_tbl = 1 AND @has_col = 0,
              'ALTER TABLE `_物品_刷新附魔` '
              'ADD COLUMN `是否需要当前位置有附魔` TINYINT UNSIGNED NOT NULL DEFAULT 0 '
              'COMMENT ''1=仅当该槽位已有附魔时才允许刷新'' AFTER `菜单文本`',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 10) 序位 20 ItemMod: 3 张只有"列名"要改的存量表
--     (表名在旧核心就是中文, 无需 RENAME)
-- --------------------------------------------------------------------------------------------------

-- 10.1 _itemmod_hidden -> _物品_背包中获得属性 (表名旧核心已是中文)
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_hidden');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_背包中获得属性');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_hidden` TO `_物品_背包中获得属性`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_背包中获得属性' AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_背包中获得属性` '
              'CHANGE COLUMN `entry` `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''放在背包/银行中即生效的物品 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 10.2 _itemmod_currency_like -> _物品_徽章掉落方式
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_currency_like');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_徽章掉落方式');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_currency_like` TO `_物品_徽章掉落方式`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_徽章掉落方式' AND COLUMN_NAME = 'entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_徽章掉落方式` '
              'CHANGE COLUMN `entry` `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''按"徽章类"处理的物品 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 10.3 _itemmod_day_limit -> _物品_每日上限
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_day_limit');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_每日上限');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_day_limit` TO `_物品_每日上限`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_每日上限' AND COLUMN_NAME = 'limitCount');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_每日上限` '
              'CHANGE COLUMN `entry`      `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 ID'', '
              'CHANGE COLUMN `limitCount` `每日上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''每角色每日最多可获得数量''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 11) 序位 20 ItemMod: `npc_vendor` 自定义列 -> `_物品_商人购买`
--
-- 旧核心直接给核心表 npc_vendor 加了 3 个自定义列(reqId / clientSlot / buyMaxCount) ——
-- 这是核心改动, 新架构不允许。改为模块自管一张 `_物品_商人购买` 表。
--
-- 搬迁分三步, 每步都有守卫, 重复执行安全:
--   (a) 目标表先建出来 —— 注意本表**就建在本段内**(下方"建表"区不再重复),
--       因为搬迁语句必须在建表之后、而"建表"区在本段之后。
--   (b) 仅在 npc_vendor 确实有那 3 个列、且目标表为空时, 把数据搬过去
--   (c) 不删 npc_vendor 的旧列 —— 删核心表列属于运维决策, 且留着不影响新核心
--       (新核心的 npc_vendor 结构由 base SQL 决定, 多出的列不会被 SELECT *)
-- --------------------------------------------------------------------------------------------------

-- (a) 目标表(仅此一处建表)
CREATE TABLE IF NOT EXISTS `_物品_商人购买` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '出售的物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买所需的需求模板 ID(0=无需求)',
    `商人ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '商人 creature_template.entry',
    `客户端位`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '客户端菜单中的位次(1 基)',
    `购买上限`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单次购买上限(0=用物品自身 BuyCount)',
    KEY `idx_物品_商人_位` (`物品ID`, `商人ID`, `客户端位`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '商人购买需求与上限(ItemMod)';

-- (b) 数据搬迁
SET @has_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'npc_vendor' AND COLUMN_NAME = 'reqId');
SET @has_row = (SELECT COUNT(*) FROM `_物品_商人购买`);
SET @sql = IF(@has_col = 1 AND @has_row = 0,
              'INSERT INTO `_物品_商人购买` (`物品ID`, `需求模板ID`, `商人ID`, `客户端位`, `购买上限`) '
              'SELECT `item`, `reqId`, `entry`, `clientSlot`, `buyMaxCount` FROM `npc_vendor` '
              'WHERE `reqId` > 0',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- --------------------------------------------------------------------------------------------------
-- 12) 序位 20 ItemMod / NoPatchItem(无补丁物品): 15 张表 —— 表名 + 列名都要改
--
-- 与第 9 节(走 CONFIG_ZHCN_DB 三元分支的表)不同, 旧核心 NoPatchItem.cpp 里的 SELECT 是
-- **硬编码英文表名 / 英文列名** —— 该文件里没有任何 CONFIG_ZHCN_DB 分支(见 NoPatchItem.cpp
-- 的 Load()/LoadMap(), 26-353 行)。所以线上旧表必然是英文名 + 英文列, 15 张表全部要迁。
--
-- 每张表两段: (a) RENAME TABLE, (b) CHANGE COLUMN。分开写是因为二者守卫条件不同 ——
-- 若把列改名塞进 RENAME 里, 已经改过表名但列还是英文的库就永远改不过来(同第 9 节理由)。
-- 全新库 / 已迁移库两段都判为"不满足" ⇒ 整段等价于 DO 0, 幂等可重复执行。
--
-- !! 本段必须位于下方 CREATE TABLE 之前 !!
-- --------------------------------------------------------------------------------------------------

-- 12.1 _itemmod_nopatch -> _物品_无补丁主表
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁主表');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch` TO `_物品_无补丁主表`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁主表' AND COLUMN_NAME = 'Entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁主表` '
              'CHANGE COLUMN `Entry`        `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 entry'', '
              'CHANGE COLUMN `StatCount`    `属性数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''随机属性条数(上限 MAX_ITEM_PROTO_STATS)'', '
              'CHANGE COLUMN `SpellCount`   `技能数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''随机技能条数(上限 MAX_ITEM_PROTO_SPELLS)'', '
              'CHANGE COLUMN `MinDamageMin` `最小伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最小伤害下限'', '
              'CHANGE COLUMN `MinDamageMax` `最小伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最小伤害上限'', '
              'CHANGE COLUMN `MaxDamageMin` `最大伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最大伤害下限'', '
              'CHANGE COLUMN `MaxDamageMax` `最大伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最大伤害上限'', '
              'CHANGE COLUMN `MinDelay`     `最小攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''武器速度下限(毫秒)'', '
              'CHANGE COLUMN `MaxDelay`     `最大攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''武器速度上限(毫秒)'', '
              'CHANGE COLUMN `SrcIndex`     `源组索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的源物品组(0=用本行 物品ID 自身作源)'', '
              'CHANGE COLUMN `SpellIndex`   `技能组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的技能组'', '
              'CHANGE COLUMN `StatIndex`    `属性组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的属性组'', '
              'CHANGE COLUMN `LevelIndex`   `等级索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的等级成长组'', '
              'CHANGE COLUMN `Quality`      `品质`         INT NOT NULL DEFAULT 0 COMMENT ''生成品质; **负值=以本物品为模板改造, 非负=以源物品为模板**, 见 Create()'', '
              'CHANGE COLUMN `ItemLevel`    `物品等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''生成物品等级'', '
              'CHANGE COLUMN `Suffix`       `后缀`         VARCHAR(128) NOT NULL DEFAULT '''' COMMENT ''追加在物品名后的后缀''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.2 _itemmod_nopatch_src -> _物品_无补丁源物品
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_src');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁源物品');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch_src` TO `_物品_无补丁源物品`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁源物品' AND COLUMN_NAME = 'SrcIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁源物品` '
              'CHANGE COLUMN `SrcIndex`  `源组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''源物品组 ID'', '
              'CHANGE COLUMN `SrcEntry`  `源物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''候选源物品 entry(提供模型/图标/部位)'', '
              'CHANGE COLUMN `SrcChance` `概率`       FLOAT NOT NULL DEFAULT 0 COMMENT ''组内抽取权重''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.3 _itemmod_nopatch_spell -> _物品_无补丁技能
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_spell');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁技能');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch_spell` TO `_物品_无补丁技能`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁技能' AND COLUMN_NAME = 'SpellIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁技能` '
              'CHANGE COLUMN `SpellIndex`            `技能组索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''技能组 ID'', '
              'CHANGE COLUMN `SpellId`               `技能ID`         INT NOT NULL DEFAULT 0 COMMENT ''Spell.dbc 技能 ID'', '
              'CHANGE COLUMN `SpellTrigger`          `触发类型`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''ItemSpelltriggerType'', '
              'CHANGE COLUMN `SpellCharges`          `充能次数`       INT NOT NULL DEFAULT 0 COMMENT ''充能次数'', '
              'CHANGE COLUMN `SpellPPMRate`          `每分钟触发率`   FLOAT NOT NULL DEFAULT 0 COMMENT ''PPM(每分钟触发次数)'', '
              'CHANGE COLUMN `SpellCooldown`         `冷却`           INT NOT NULL DEFAULT 0 COMMENT ''自身冷却(毫秒), 可负'', '
              'CHANGE COLUMN `SpellCategory`         `技能类别`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''SpellCategory.dbc ID'', '
              'CHANGE COLUMN `SpellCategoryCooldown` `类别冷却`       INT NOT NULL DEFAULT 0 COMMENT ''类别共享冷却(毫秒), 可负'', '
              'CHANGE COLUMN `SpellChance`           `概率`           FLOAT NOT NULL DEFAULT 0 COMMENT ''组内抽取权重''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.4 _itemmod_nopatch_stat -> _物品_无补丁属性
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_stat');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁属性');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch_stat` TO `_物品_无补丁属性`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁属性' AND COLUMN_NAME = 'StatIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁属性` '
              'CHANGE COLUMN `StatIndex`         `属性组索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''属性组 ID'', '
              'CHANGE COLUMN `ItemStatType`      `属性类型`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''ITEM_MOD_*'', '
              'CHANGE COLUMN `ItemStatMinValue`  `最小值`     INT NOT NULL DEFAULT 0 COMMENT ''随机区间下限, 可负'', '
              'CHANGE COLUMN `ItemStatMaxValue`  `最大值`     INT NOT NULL DEFAULT 0 COMMENT ''随机区间上限, 可负'', '
              'CHANGE COLUMN `StatChance`        `概率`       FLOAT NOT NULL DEFAULT 0 COMMENT ''组内抽取权重''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.5 _itemmod_nopatch_stat_prefix -> _物品_无补丁属性前缀
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_stat_prefix');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁属性前缀');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_nopatch_stat_prefix` TO `_物品_无补丁属性前缀`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁属性前缀' AND COLUMN_NAME = 'ItemStatType');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁属性前缀` '
              'CHANGE COLUMN `ItemStatType` `属性类型` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''ITEM_MOD_*'', '
              'CHANGE COLUMN `Prefix`       `前缀`     VARCHAR(128) NOT NULL DEFAULT '''' COMMENT ''命中该属性时加在物品名前的词''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.6 _itemmod_nopatch_level -> _物品_无补丁等级
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_level');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁等级');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch_level` TO `_物品_无补丁等级`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁等级' AND COLUMN_NAME = 'DamageLevelType');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁等级` '
              'CHANGE COLUMN `Level`             `等级`             TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''当前等级'', '
              'CHANGE COLUMN `ReqId`             `需求模板ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级到下一级消耗的需求模板 ID'', '
              'CHANGE COLUMN `Chance`            `概率`             FLOAT NOT NULL DEFAULT 0 COMMENT ''升级成功率'', '
              'CHANGE COLUMN `SpellIndex`        `技能组索引`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级时追加技能的组 ID'', '
              'CHANGE COLUMN `AddSpellCount`     `追加技能数`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级时追加的技能条数'', '
              'CHANGE COLUMN `StatIndex`         `属性组索引`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级时追加属性的组 ID'', '
              'CHANGE COLUMN `AddStatCount`      `追加属性数`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级时追加的属性条数'', '
              'CHANGE COLUMN `LevelStatModIndex` `等级属性修正索引` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的等级属性修正组'', '
              'CHANGE COLUMN `DamageLevelType`   `伤害计算方式`     VARCHAR(16) NOT NULL DEFAULT '''' COMMENT ''**中文列值**: `加值`=在基础伤害上叠加, 其他=按倍率乘算'', '
              'CHANGE COLUMN `DamageValue`       `伤害数值`         FLOAT NOT NULL DEFAULT 0 COMMENT ''叠加值或倍率, 由 伤害计算方式 决定'', '
              'CHANGE COLUMN `Suffix`            `后缀`             VARCHAR(128) NOT NULL DEFAULT '''' COMMENT ''升级后替换物品名后缀'', '
              'CHANGE COLUMN `ItemLevel`         `物品等级`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级后物品等级'', '
              'CHANGE COLUMN `Quality`           `品质`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级后品质'', '
              'CHANGE COLUMN `LevelIndex`        `等级索引`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''所属等级成长组'', '
              'CHANGE COLUMN `EnchantIndex`      `附魔索引`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级时施加的附魔组''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.7 _itemmod_nopatch_level_statmod -> _物品_无补丁等级属性修正
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_level_statmod');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁等级属性修正');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_nopatch_level_statmod` TO `_物品_无补丁等级属性修正`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁等级属性修正'
                      AND COLUMN_NAME = 'LevelStatModIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁等级属性修正` '
              'CHANGE COLUMN `LevelStatModIndex` `等级属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''修正组 ID'', '
              'CHANGE COLUMN `StatType`          `属性类型`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''ITEM_MOD_*'', '
              'CHANGE COLUMN `ModType`           `修正方式`         VARCHAR(16) NOT NULL DEFAULT '''' COMMENT ''**中文列值**: `加值`=加算, 其他=乘算'', '
              'CHANGE COLUMN `StatValue`         `数值`             FLOAT NOT NULL DEFAULT 0 COMMENT ''加算值或倍率, 由 修正方式 决定''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.8 _itemmod_nopatch_aura -> _物品_无补丁光环
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_aura');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁光环');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch_aura` TO `_物品_无补丁光环`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁光环' AND COLUMN_NAME = 'Aura1');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁光环` '
              'CHANGE COLUMN `LevelIndex` `等级索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''所属等级成长组'', '
              'CHANGE COLUMN `Level`      `等级`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''等级'', '
              'CHANGE COLUMN `Count`      `数量`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''需要数量'', '
              'CHANGE COLUMN `RewId`      `奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''达标后发放的奖励模板 ID'', '
              'CHANGE COLUMN `Aura1`      `光环1`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''条件光环 1'', '
              'CHANGE COLUMN `Aura2`      `光环2`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''条件光环 2'', '
              'CHANGE COLUMN `Aura3`      `光环3`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''条件光环 3'', '
              'CHANGE COLUMN `Aura4`      `光环4`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''条件光环 4'', '
              'CHANGE COLUMN `Aura5`      `光环5`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''条件光环 5''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.9 _itemmod_nopatch_tolevel -> _物品_无补丁升级等级
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_tolevel');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁升级等级');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_nopatch_tolevel` TO `_物品_无补丁升级等级`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁升级等级' AND COLUMN_NAME = 'Entry');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁升级等级` '
              'CHANGE COLUMN `Entry`   `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''物品 entry'', '
              'CHANGE COLUMN `Level`   `目标等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''升级后达到的等级'', '
              'CHANGE COLUMN `Chance`  `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT ''掷中该目标等级的权重''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.10 _itemmod_nopatch_compound -> _物品_无补丁合成
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_compound');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁合成');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch_compound` TO `_物品_无补丁合成`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁合成' AND COLUMN_NAME = 'SrcTempIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁合成` '
              'CHANGE COLUMN `SrcTempIndex`    `源模板索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''源物品等级索引'', '
              'CHANGE COLUMN `TargetTempIndex` `目标模板索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''合成后达到的等级索引'', '
              'CHANGE COLUMN `MeetLevel`       `需求等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''触发合成所需的等级'', '
              'CHANGE COLUMN `RewId`           `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''合成后发放的奖励模板 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.11 _itemmod_nopatch_map -> _物品_无补丁地图
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_map');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图');
SET @sql = IF(@has_old = 1 AND @has_new = 0, 'RENAME TABLE `_itemmod_nopatch_map` TO `_物品_无补丁地图`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图' AND COLUMN_NAME = 'MapId');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁地图` '
              'CHANGE COLUMN `MapId`       `地图ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''地图 ID'', '
              'CHANGE COLUMN `Diff`        `难度`     TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''Difficulty 枚举'', '
              'CHANGE COLUMN `ChallengeLv` `挑战等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''挑战层数, 由 sCF->GetMapChallengeLevel(map) 提供'', '
              'CHANGE COLUMN `TempIndex`   `模板索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''掷中后使用的模板索引'', '
              'CHANGE COLUMN `TempChance`  `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT ''组内抽取权重''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.12 _itemmod_nopatch_map_temp -> _物品_无补丁地图模板
--       ⚠️ 旧列名是 `LeveIndex`(缺一个 t), 属旧核心笔误; 这里随列改名一并修掉, 代码侧只认 `等级索引`。
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_map_temp');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图模板');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_nopatch_map_temp` TO `_物品_无补丁地图模板`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图模板' AND COLUMN_NAME = 'TempIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁地图模板` '
              'CHANGE COLUMN `TempIndex`    `模板索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''模板 ID'', '
              'CHANGE COLUMN `Quality`      `品质`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''生成品质'', '
              'CHANGE COLUMN `ItemLevel`    `物品等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''生成物品等级'', '
              'CHANGE COLUMN `EnchantIndex` `附魔索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的地图附魔组'', '
              'CHANGE COLUMN `Suffix`       `后缀`         VARCHAR(128) NOT NULL DEFAULT '''' COMMENT ''物品名后缀'', '
              'CHANGE COLUMN `LeveIndex`    `等级索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的等级成长组'', '
              'CHANGE COLUMN `StatModIndex` `属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的属性修正组'', '
              'CHANGE COLUMN `StatAddData`  `属性追加数据` TEXT DEFAULT NULL COMMENT ''格式 `类型,值#类型,值`, 在原有属性上叠加'', '
              'CHANGE COLUMN `StatOverData` `属性覆盖数据` TEXT DEFAULT NULL COMMENT ''格式 `类型,值#类型,值`, 覆盖同类型属性'', '
              'CHANGE COLUMN `SpellIndex`   `技能组索引`   INT NOT NULL DEFAULT 0 COMMENT ''引用的技能组, 可负'', '
              'CHANGE COLUMN `SpellCount`   `技能数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''随机技能条数'', '
              'CHANGE COLUMN `WeaponIndex`  `武器索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的地图武器参数组'', '
              'CHANGE COLUMN `SellRewId`    `出售奖励ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''出售该物品时发放的奖励模板 ID'', '
              'CHANGE COLUMN `Prefix`       `前缀`         VARCHAR(128) NOT NULL DEFAULT '''' COMMENT ''物品名前缀''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.13 _itemmod_nopatch_map_statmod -> _物品_无补丁地图属性修正
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_map_statmod');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图属性修正');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_nopatch_map_statmod` TO `_物品_无补丁地图属性修正`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图属性修正'
                      AND COLUMN_NAME = 'StatModIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁地图属性修正` '
              'CHANGE COLUMN `StatModIndex` `属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''修正组 ID'', '
              'CHANGE COLUMN `StatType`     `属性类型`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''ITEM_MOD_*'', '
              'CHANGE COLUMN `ModStatMin`   `最小值`       FLOAT NOT NULL DEFAULT 0 COMMENT ''倍率区间下限'', '
              'CHANGE COLUMN `ModStatMax`   `最大值`       FLOAT NOT NULL DEFAULT 0 COMMENT ''倍率区间上限''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.14 _itemmod_nopatch_map_enchant -> _物品_无补丁地图附魔
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_map_enchant');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图附魔');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_nopatch_map_enchant` TO `_物品_无补丁地图附魔`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图附魔' AND COLUMN_NAME = 'EnchantIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁地图附魔` '
              'CHANGE COLUMN `EnchantIndex`   `附魔索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''附魔组 ID'', '
              'CHANGE COLUMN `Slot`           `槽位`         TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''目标附魔槽位'', '
              'CHANGE COLUMN `EnchantGroupId` `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''引用的 `_模板_附魔组` 模板 ID''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- 12.15 _itemmod_nopatch_map_weapon -> _物品_无补丁地图武器
SET @has_old = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_itemmod_nopatch_map_weapon');
SET @has_new = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图武器');
SET @sql = IF(@has_old = 1 AND @has_new = 0,
              'RENAME TABLE `_itemmod_nopatch_map_weapon` TO `_物品_无补丁地图武器`', 'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_物品_无补丁地图武器' AND COLUMN_NAME = 'WeaponIndex');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `_物品_无补丁地图武器` '
              'CHANGE COLUMN `WeaponIndex`  `武器索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''武器参数组 ID'', '
              'CHANGE COLUMN `SubClass`     `子类别`       TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''ItemSubClass, 按武器类别匹配'', '
              'CHANGE COLUMN `MinDamageMod` `最小伤害倍率` FLOAT NOT NULL DEFAULT 0 COMMENT ''最小伤害倍率'', '
              'CHANGE COLUMN `MaxDamageMod` `最大伤害倍率` FLOAT NOT NULL DEFAULT 0 COMMENT ''最大伤害倍率'', '
              'CHANGE COLUMN `MinDamageMin` `最小伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最小伤害下限'', '
              'CHANGE COLUMN `MinDamageMax` `最小伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最小伤害上限'', '
              'CHANGE COLUMN `MaxDamageMin` `最大伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最大伤害下限'', '
              'CHANGE COLUMN `MaxDamageMax` `最大伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''单手最大伤害上限'', '
              'CHANGE COLUMN `MinDelay`     `最小攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''武器速度下限(毫秒)'', '
              'CHANGE COLUMN `MaxDelay`     `最大攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT ''武器速度上限(毫秒)''',
              'DO 0');
PREPARE zh_migrate FROM @sql; EXECUTE zh_migrate; DEALLOCATE PREPARE zh_migrate;

-- ==================================================================================================
-- 建表 (只保证结构存在, 数据由线上 mysqldump 导入; 均为存量表, 不加 DROP)
-- ==================================================================================================

-- 双甲: 全局倍率配置, 代码只取第一行 (ExtraEquipment.cpp::Load)
CREATE TABLE IF NOT EXISTS `_物品_双甲` (
    `属性倍率`     FLOAT NOT NULL DEFAULT 1.0 COMMENT '双甲基础属性倍率',
    `附魔属性倍率` FLOAT NOT NULL DEFAULT 1.0 COMMENT '双甲附魔属性倍率',
    `是否可以取回` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=允许取回原物品'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '双甲全局配置(ExtraEquipment)';

-- 双甲: 可吸收物品白名单。表为空 ⇒ 不限制; 表非空 ⇒ 仅白名单内物品可吸收
CREATE TABLE IF NOT EXISTS `_物品_双甲列表` (
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '可被双甲吸收的物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '双甲可吸收物品白名单(ExtraEquipment)';

-- 装备评分: 旧核心该表从未启用(GS.cpp::Load 内整段注释), 此处仅保证结构存在
CREATE TABLE IF NOT EXISTS `_装备_评分` (
    `编号` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '载体 ID: 物品/技能 ID 或隐藏物品 ID',
    `类型` VARCHAR(16) NOT NULL DEFAULT '' COMMENT '装备 / 技能 / 隐藏物品',
    `评分` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '评分值',
    PRIMARY KEY (`编号`, `类型`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '装备评分(GlobalScore)';

-- 装备套装: 旧核心 Load() 首行 return, 功能未启用, 此处仅保证结构存在
CREATE TABLE IF NOT EXISTS `_装备_套装` (
    `套装ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '套装 ID',
    `需求件数` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发该条说明所需件数',
    `技能1`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '件数达标时附加的技能',
    `技能2`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '件数达标时附加的技能',
    `技能3`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '件数达标时附加的技能',
    `说明`     TEXT DEFAULT NULL COMMENT '套装说明文本',
    KEY `idx_套装ID` (`套装ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '装备套装说明(ItemSet)';

-- 装备套装部件: 物品 -> 套装 ID 的映射
CREATE TABLE IF NOT EXISTS `_装备_套装部件` (
    `套装ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属套装 ID',
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '部件物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '装备套装部件映射(ItemSet)';

-- 附魔提取与覆盖: 某物品能否被提取附魔 / 能否被覆盖附魔 (RandomEnchant.cpp::Load)
CREATE TABLE IF NOT EXISTS `_物品_附魔提取与覆盖` (
    `物品ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `是否可以提取附魔` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=可被提取附魔',
    `是否可以覆盖附魔` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=可被覆盖附魔',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔提取与覆盖白名单(RandomEnchant)';

-- 自带附魔: 物品 -> 附魔组 + 槽位 + 几率 (ItemMod.cpp::Load / GenerateEnchantId)
CREATE TABLE IF NOT EXISTS `_物品_自带附魔` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的附魔组模板 ID',
    `附魔位置`     TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '附魔槽位',
    `自带附魔几率` FLOAT NOT NULL DEFAULT 0 COMMENT '掷中该附魔位的几率(%)',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '自带附魔配置(ItemMod)';

-- 附魔组: 组内候选附魔及抽取权重 (ItemMod.cpp::Load / GenerateEnchantId)
CREATE TABLE IF NOT EXISTS `_模板_附魔组` (
    `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '附魔组模板 ID',
    `附魔ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '候选附魔 ID',
    `抽取几率`     FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_附魔组模板ID` (`附魔组模板ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔组候选表(ItemMod)';

-- ==================================================================================================
-- 序位 20 ItemMod: 物品改造配置表
-- 列名严格对应 ItemMod.cpp::Load() / LoadBuyEquipSaleUse() 里的 SELECT 列名(全部中文)。
-- 全部是存量线上表(数据随 dump 导入), 一律只 CREATE IF NOT EXISTS, 不加 DROP。
-- ==================================================================================================

-- 当购买时: 购买该物品所需的需求模板 (ItemMod.cpp::GetBuyReqId 的兜底表)
CREATE TABLE IF NOT EXISTS `_物品_当购买时` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买所需的需求模板 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品购买需求(ItemMod)';

-- 当装备时: 装备该物品所需的需求模板
CREATE TABLE IF NOT EXISTS `_物品_当装备时` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '装备所需的需求模板 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品装备需求(ItemMod)';

-- 当售卖时: 卖出后发放奖励 / 执行命令组
CREATE TABLE IF NOT EXISTS `_物品_当售卖时` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '卖出后发放的奖励模板 ID',
    `获得奖励几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '发放奖励的几率(1-100)',
    `GM命令组`     TEXT DEFAULT NULL COMMENT '卖出后执行的命令组',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品售卖效果(ItemMod)';

-- 当使用时: 需求 + 触发技能 + 奖励 + 命令组
CREATE TABLE IF NOT EXISTS `_物品_当使用时` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用所需的需求模板 ID',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后发放的奖励模板 ID',
    `获得奖励几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '发放奖励的几率(1-100)',
    `GM命令组`     TEXT DEFAULT NULL COMMENT '使用后执行的命令组',
    `触发技能ID1`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后触发的技能 1',
    `触发技能ID2`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后触发的技能 2',
    `触发技能ID3`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后触发的技能 3',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品使用效果(ItemMod)';

-- 额外描述: 追加在物品说明末尾的文本
CREATE TABLE IF NOT EXISTS `_物品_额外描述` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `额外描述`     TEXT DEFAULT NULL COMMENT '普通难度下追加的物品描述',
    `英雄模式文本` TEXT DEFAULT NULL COMMENT '英雄模式下追加的物品描述',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品额外描述(ItemMod)';

-- 几率宝石: 携带时提高各类改造的成功率
CREATE TABLE IF NOT EXISTS `_物品_几率宝石` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '宝石物品 ID',
    `类型`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '作用类型, 见 RateStoneTypes',
    `提高成功几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '持有时提高的成功几率(%)',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '几率宝石配置(ItemMod)';

-- 解除绑定: 解绑消耗
CREATE TABLE IF NOT EXISTS `_物品_解除绑定` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '解绑消耗的需求模板 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品解绑消耗(ItemMod)';

-- 移除宝石: 摘除指定宝石的消耗与成功率
CREATE TABLE IF NOT EXISTS `_物品_移除宝石` (
    `宝石物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '要摘除的宝石物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '摘除消耗的需求模板 ID',
    `成功几率`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '摘除成功几率(%)',
    KEY `idx_宝石物品ID` (`宝石物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '宝石摘除配置(ItemMod)';

-- 升级 / 强化: `升级方式` 列区分 0=升级 1=强化
CREATE TABLE IF NOT EXISTS `_物品_升级` (
    `物品ID`                 INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '原物品 ID',
    `升级后物品ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '成功后获得的物品 ID',
    `需求模板ID`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级消耗的需求模板 ID',
    `成功几率`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级成功几率(%)',
    `升级方式`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0=升级 1=强化',
    `失败时奖励模板ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '失败时发放的奖励模板 ID',
    `失败时是否摧毁原物品`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=失败时摧毁原物品',
    `升级后是否保留附魔效果` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=升级后保留原有附魔',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品升级与强化(ItemMod)';

-- 强化: 附魔链(上级附魔 -> 本条附魔)及适用掩码
CREATE TABLE IF NOT EXISTS `_物品_强化` (
    `附魔ID`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '本条附魔 ID',
    `上级附魔ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '前置附魔 ID(0=无前置)',
    `需求模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '强化消耗的需求模板 ID',
    `移除时附魔奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '移除该附魔时返还的奖励模板 ID',
    `菜单文本`             TEXT DEFAULT NULL COMMENT '菜单中显示的附魔名',
    `成功几率`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '强化成功几率(%)',
    `物品类型掩码`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '可强化物品类型掩码, 见 ITEM_MASK',
    `分组掩码`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '分组掩码',
    `职业掩码`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '可强化的职业掩码',
    KEY `idx_附魔ID` (`附魔ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔强化链(ItemMod)';

-- 宝石上限: 某宝石全身最多可镶嵌数量
CREATE TABLE IF NOT EXISTS `_物品_宝石上限` (
    `宝石物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '宝石物品 ID',
    `数量上限`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '全身最多可镶嵌的数量',
    KEY `idx_宝石物品ID` (`宝石物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '宝石镶嵌上限(ItemMod)';

-- 刷新附魔(鉴定): 按附魔组重掷某槽位的附魔
CREATE TABLE IF NOT EXISTS `_物品_刷新附魔` (
    `物品ID`                   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `附魔组模板ID`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '刷新时抽取的附魔组模板 ID',
    `需求模板ID`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '刷新消耗的需求模板 ID',
    `附魔位置`                 TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '目标附魔槽位',
    `菜单文本`                 TEXT DEFAULT NULL COMMENT '鉴定菜单说明文本',
    `是否需要当前位置有附魔`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=仅当该槽位已有附魔时才允许刷新',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔刷新(鉴定)配置(ItemMod)';

-- 背包中获得属性: 只要放在背包/银行即生效的物品(属性施加依赖 NoPatchItem, 未迁移, 见 ItemMod.h)
CREATE TABLE IF NOT EXISTS `_物品_背包中获得属性` (
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '放在背包/银行中即生效的物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '背包内生效物品(GS 计分用)';

-- 徽章掉落方式: 按"徽章类"处理掉落逻辑的物品
CREATE TABLE IF NOT EXISTS `_物品_徽章掉落方式` (
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '按"徽章类"处理的物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '徽章类物品清单(ItemMod)';

-- 每日上限: 每角色每日最多可获得数量
CREATE TABLE IF NOT EXISTS `_物品_每日上限` (
    `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `每日上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每角色每日最多可获得数量',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品每日获得上限(ItemMod)';

-- ==================================================================================================
-- 序位 20 ItemMod / NoPatchItem(无补丁物品): 15 张配置表
--
-- 列名严格对应 NoPatchItem.cpp::Load() / LoadMap() 里的 SELECT 列名(全部中文)。
-- 全部是存量线上表(数据随 dump 导入), 一律只 CREATE IF NOT EXISTS, 不加 DROP。
--
-- 关于主键: 旧核心从未提供这 15 张表的 DDL(全仓 `grep -i nopatch *.sql` 零命中),
--   线上表结构由运营手工创建 ⇒ 按 CONVENTIONS.md §2.5「不要凭空发明主键」, 一律只写 KEY。
--   本子系统全部是只读 SELECT, 没有 ON DUPLICATE KEY UPDATE, 因此不需要唯一键。
--
-- 关于两处与旧核心读取方式不一致的地方(属修旧核心缺陷, 详见 features.txt 序位 20 留痕):
--   * `_物品_无补丁属性`.`概率` —— 旧代码 `fields[4].GetUInt32()` 读进 float 字段(概率被截成整数),
--     这里列类型取 FLOAT、代码改用 GetFloat()。对线上已有的整数值完全等价, 只是不再截断小数。
--   * `_物品_无补丁属性`.`最小值/最大值` —— 旧代码 GetUInt32() 读进 int32 字段(负数会溢出),
--     这里列类型取 INT(有符号)、代码改用 GetInt32()。
-- ==================================================================================================

-- 无补丁主表: entry -> 生成规则(源物品组/技能组/属性组/等级组/伤害/攻速/品质/后缀)
CREATE TABLE IF NOT EXISTS `_物品_无补丁主表` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 entry',
    `属性数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '随机属性条数(上限 MAX_ITEM_PROTO_STATS)',
    `技能数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '随机技能条数(上限 MAX_ITEM_PROTO_SPELLS)',
    `最小伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害下限',
    `最小伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害上限',
    `最大伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害下限',
    `最大伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害上限',
    `最小攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度下限(毫秒)',
    `最大攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度上限(毫秒)',
    `源组索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的源物品组(0=用本行 物品ID 自身作源)',
    `技能组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的技能组',
    `属性组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的属性组',
    `等级索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的等级成长组',
    `品质`         INT NOT NULL DEFAULT 0 COMMENT '生成品质; 负值=以本物品为模板改造, 非负=以源物品为模板',
    `物品等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '生成物品等级',
    `后缀`         VARCHAR(128) NOT NULL DEFAULT '' COMMENT '追加在物品名后的后缀',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品生成规则(NoPatchItem)';

-- 无补丁源物品: 源组 -> 候选源物品(提供模型/图标/部位)及权重
CREATE TABLE IF NOT EXISTS `_物品_无补丁源物品` (
    `源组索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '源物品组 ID',
    `源物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '候选源物品 entry(提供模型/图标/部位)',
    `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_源组索引` (`源组索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品源物品池(NoPatchItem)';

-- 无补丁技能: 技能组 -> 候选随机技能及权重
CREATE TABLE IF NOT EXISTS `_物品_无补丁技能` (
    `技能组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '技能组 ID',
    `技能ID`       INT NOT NULL DEFAULT 0 COMMENT 'Spell.dbc 技能 ID',
    `触发类型`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ItemSpelltriggerType',
    `充能次数`     INT NOT NULL DEFAULT 0 COMMENT '充能次数',
    `每分钟触发率` FLOAT NOT NULL DEFAULT 0 COMMENT 'PPM(每分钟触发次数)',
    `冷却`         INT NOT NULL DEFAULT 0 COMMENT '自身冷却(毫秒), 可负',
    `技能类别`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'SpellCategory.dbc ID',
    `类别冷却`     INT NOT NULL DEFAULT 0 COMMENT '类别共享冷却(毫秒), 可负',
    `概率`         FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_技能组索引` (`技能组索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品技能池(NoPatchItem)';

-- 无补丁属性: 属性组 -> 候选随机属性及权重
CREATE TABLE IF NOT EXISTS `_物品_无补丁属性` (
    `属性组索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '属性组 ID',
    `属性类型`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `最小值`     INT NOT NULL DEFAULT 0 COMMENT '随机区间下限, 可负',
    `最大值`     INT NOT NULL DEFAULT 0 COMMENT '随机区间上限, 可负',
    `概率`       FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_属性组索引` (`属性组索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品属性池(NoPatchItem)';

-- 无补丁属性前缀: 属性类型 -> 加在物品名前的词
CREATE TABLE IF NOT EXISTS `_物品_无补丁属性前缀` (
    `属性类型` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `前缀`     VARCHAR(128) NOT NULL DEFAULT '' COMMENT '命中该属性时加在物品名前的词',
    KEY `idx_属性类型` (`属性类型`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品属性前缀(NoPatchItem)';

-- 无补丁等级: 等级成长组 -> 每一级的升级消耗/成功率/追加属性技能/伤害/品质
CREATE TABLE IF NOT EXISTS `_物品_无补丁等级` (
    `等级`             TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '当前等级',
    `需求模板ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级到下一级消耗的需求模板 ID',
    `概率`             FLOAT NOT NULL DEFAULT 0 COMMENT '升级成功率',
    `技能组索引`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加技能的组 ID',
    `追加技能数`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加的技能条数',
    `属性组索引`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加属性的组 ID',
    `追加属性数`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加的属性条数',
    `等级属性修正索引` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的等级属性修正组',
    `伤害计算方式`     VARCHAR(16) NOT NULL DEFAULT '' COMMENT '中文列值: 加值=在基础伤害上叠加, 其他=按倍率乘算',
    `伤害数值`         FLOAT NOT NULL DEFAULT 0 COMMENT '叠加值或倍率, 由 伤害计算方式 决定',
    `后缀`             VARCHAR(128) NOT NULL DEFAULT '' COMMENT '升级后替换物品名后缀',
    `物品等级`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级后物品等级',
    `品质`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级后品质',
    `等级索引`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属等级成长组',
    `附魔索引`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时施加的附魔组',
    KEY `idx_等级索引` (`等级索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品等级成长(NoPatchItem)';

-- 无补丁等级属性修正: 修正组 -> 逐属性的加算/乘算修正
CREATE TABLE IF NOT EXISTS `_物品_无补丁等级属性修正` (
    `等级属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '修正组 ID',
    `属性类型`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `修正方式`         VARCHAR(16) NOT NULL DEFAULT '' COMMENT '中文列值: 加值=加算, 其他=乘算',
    `数值`             FLOAT NOT NULL DEFAULT 0 COMMENT '加算值或倍率, 由 修正方式 决定',
    KEY `idx_等级属性修正索引` (`等级属性修正索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品等级属性修正(NoPatchItem)';

-- 无补丁光环: 等级成长组 -> 达标后发放的奖励(条件光环仅作展示/条件)
CREATE TABLE IF NOT EXISTS `_物品_无补丁光环` (
    `等级索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属等级成长组',
    `等级`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '等级',
    `数量`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要数量',
    `奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '达标后发放的奖励模板 ID',
    `光环1`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 1',
    `光环2`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 2',
    `光环3`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 3',
    `光环4`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 4',
    `光环5`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 5',
    KEY `idx_等级索引` (`等级索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品等级光环(NoPatchItem)';

-- 无补丁升级等级: entry -> 可升到的目标等级及权重
CREATE TABLE IF NOT EXISTS `_物品_无补丁升级等级` (
    `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 entry',
    `目标等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级后达到的等级',
    `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT '掷中该目标等级的权重',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品升级目标等级(NoPatchItem)';

-- 无补丁合成: 源等级索引 -> 合成后的目标等级索引
CREATE TABLE IF NOT EXISTS `_物品_无补丁合成` (
    `源模板索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '源物品等级索引',
    `目标模板索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '合成后达到的等级索引',
    `需求等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发合成所需的等级',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '合成后发放的奖励模板 ID',
    KEY `idx_源模板索引` (`源模板索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品合成规则(NoPatchItem)';

-- 无补丁地图: (地图, 难度, 挑战等级) -> 模板及权重
CREATE TABLE IF NOT EXISTS `_物品_无补丁地图` (
    `地图ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '地图 ID',
    `难度`     TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'Difficulty 枚举',
    `挑战等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '挑战层数, 由 sCF->GetMapChallengeLevel(map) 提供',
    `模板索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '掷中后使用的模板索引',
    `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_地图_难度` (`地图ID`, `难度`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图掉落规则(NoPatchItem)';

-- 无补丁地图模板: 模板索引 -> 生成参数(品质/等级/附魔/前缀后缀/属性修正/武器)
CREATE TABLE IF NOT EXISTS `_物品_无补丁地图模板` (
    `模板索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '模板 ID',
    `品质`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '生成品质',
    `物品等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '生成物品等级',
    `附魔索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的地图附魔组',
    `后缀`         VARCHAR(128) NOT NULL DEFAULT '' COMMENT '物品名后缀',
    `等级索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的等级成长组',
    `属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的属性修正组',
    `属性追加数据` TEXT DEFAULT NULL COMMENT '格式 类型,值#类型,值; 在原有属性上叠加',
    `属性覆盖数据` TEXT DEFAULT NULL COMMENT '格式 类型,值#类型,值; 覆盖同类型属性',
    `技能组索引`   INT NOT NULL DEFAULT 0 COMMENT '引用的技能组, 可负',
    `技能数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '随机技能条数',
    `武器索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的地图武器参数组',
    `出售奖励ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '出售该物品时发放的奖励模板 ID',
    `前缀`         VARCHAR(128) NOT NULL DEFAULT '' COMMENT '物品名前缀',
    KEY `idx_模板索引` (`模板索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图模板(NoPatchItem)';

-- 无补丁地图属性修正: 修正组 -> 属性类型 + 倍率区间
CREATE TABLE IF NOT EXISTS `_物品_无补丁地图属性修正` (
    `属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '修正组 ID',
    `属性类型`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `最小值`       FLOAT NOT NULL DEFAULT 0 COMMENT '倍率区间下限',
    `最大值`       FLOAT NOT NULL DEFAULT 0 COMMENT '倍率区间上限',
    KEY `idx_属性修正索引` (`属性修正索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图属性修正(NoPatchItem)';

-- 无补丁地图附魔: 附魔组 -> (槽位, 附魔组模板)
CREATE TABLE IF NOT EXISTS `_物品_无补丁地图附魔` (
    `附魔索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '附魔组 ID',
    `槽位`         TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '目标附魔槽位',
    `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的 _模板_附魔组 模板 ID',
    KEY `idx_附魔索引` (`附魔索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图附魔(NoPatchItem)';

-- 无补丁地图武器: 武器参数组 -> 按子类别匹配的伤害/攻速参数
CREATE TABLE IF NOT EXISTS `_物品_无补丁地图武器` (
    `武器索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器参数组 ID',
    `子类别`       TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ItemSubClass, 按武器类别匹配',
    `最小伤害倍率` FLOAT NOT NULL DEFAULT 0 COMMENT '最小伤害倍率',
    `最大伤害倍率` FLOAT NOT NULL DEFAULT 0 COMMENT '最大伤害倍率',
    `最小伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害下限',
    `最小伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害上限',
    `最大伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害下限',
    `最大伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害上限',
    `最小攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度下限(毫秒)',
    `最大攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度上限(毫秒)',
    KEY `idx_武器索引` (`武器索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图武器参数(NoPatchItem)';

-- --------------------------------------------------------------------------------------------------
-- 本文件不涉及、但本批功能依赖的世界库对象 (随线上 dump 导入):
--   creature_template.ScriptName = 'NPCExtraEquipment'  -> 双甲 NPC
--   npc_text / acore_string 相关行号见各功能 SQL 文件头部说明
-- --------------------------------------------------------------------------------------------------
