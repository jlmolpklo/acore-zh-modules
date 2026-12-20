-- mod-zh-framework / 序位 11: Command 表驱动命令引擎
-- 表 `__命令` 的**源表**是旧核心的 `_command`(世界库)。
--
-- ⚠️ 判据(CONVENTIONS.md §4.0): 旧核心 `Custom/Command/CustomCommand.cpp:46` 写的是
--       WorldDatabase.PQuery("SELECT ID,command FROM _command");
--    **没有** `CONFIG_ZHCN_DB` 双分支 ⇒ `_command` 是"**只有英文名**"的表(线上真实表名 = 英文)。
--   本模块按 §4.0 决策流程的"存量表 + 可安全改名"路径处理: 自定框架级中文名 `__命令`
--   (`__` = 框架级, 见 CONVENTIONS §1.1) + **在 CREATE 之前**写幂等迁移块(§2.4 改名型)。
--
-- ★ 2026-09-18 补齐: 迁移块此前**缺失** ⇒ 线上 `_command` 的数据永远迁不过来,
--   而 `__命令` 会被建成空表 ⇒ 表驱动命令引擎静默读到 0 条(只有一行 LOG_INFO, 不报错、不崩服)。
--   同类的既有事故见 CONVENTIONS §6 第 4 条。详见 features.txt 修复 (c)。
--
-- ⚠️ 存量表绝不 DROP(CONVENTIONS.md §3): 本文件原有的 1 处 `DROP TABLE IF EXISTS` 已于 2026-09-18
--    移除 —— 这些表在线上库**已存在且有运营数据**, 运维若按"先导 dump、后跑模块 SQL"的顺序执行,
--    DROP 会把配置整表抹掉。仅保留 `CREATE TABLE IF NOT EXISTS`(线上已存在时是空操作)。
--
-- ⚠️ 列名必须与 Command.cpp 中 SELECT 顺序一致, 不要调整列顺序。

-- ---- 迁移块(改名型: 必须放在 CREATE 之前, 见 CONVENTIONS §2.4) --------------------------------
-- 守卫 = "源表 `_command` 存在 + 目标表 `__命令` 不存在" ⇒ 可重复执行。
SET @has_src = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_command');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '__命令');
SET @sql = IF(@has_src = 1 AND @has_dst = 0,
              'RENAME TABLE `_command` TO `__命令`', 'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

-- 列名对齐: 旧表列是 `ID` / `command`, 本模块用 `id` / `命令内容`。
-- 守卫 = "`__命令` 表存在 + 仍是旧列名 `command`" ⇒ 只跑一次; 已是新列名时自动跳过。
SET @has_old_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                    WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '__命令'
                      AND COLUMN_NAME = 'command');
SET @sql = IF(@has_old_col = 1,
              'ALTER TABLE `__命令` CHANGE COLUMN `ID` `id` INT UNSIGNED NOT NULL DEFAULT 0, CHANGE COLUMN `command` `命令内容` TEXT',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;

CREATE TABLE IF NOT EXISTS `__命令` (
    `id` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '命令编号 (DoCommandByID 依据), 0 预留',
    `命令内容` TEXT COMMENT '命令串; 多个命令用 # 分隔, 后可接 & 参数'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '表驱动自定义命令表';

-- 示例(可选):
-- INSERT INTO `__命令` (`id`, `命令内容`) VALUES (1, 'MODIFY MONEY 100#AddItem 12345 1');
