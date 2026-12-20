-- mod-zh-framework / 序位 12: Scripts 表驱动事件脚本引擎
-- 表结构参照旧核心线上库 (世界库 acore_world)。
-- 数据由线上 mysqldump 导出导入, 此处仅保证表存在。
-- 注意: 列名必须与 Scripts.cpp 中 SELECT 顺序一致, 不要调整列顺序。
--
-- ⚠️ 存量表绝不 DROP(CONVENTIONS.md §3): 本文件原有的 3 处 `DROP TABLE IF EXISTS` 已于 2026-09-18
--    移除 —— 这些表在线上库**已存在且有运营数据**(旧核心中文表名 = 线上真实表名), 运维若按
--    "先导 dump、后跑模块 SQL" 的顺序执行, DROP 会把配置整表抹掉。仅保留 `CREATE TABLE IF NOT EXISTS`
--    (线上已存在时是空操作), 两种导入顺序都安全。

CREATE TABLE IF NOT EXISTS `_自定义AI_物体` (
    `物体ID` INT NOT NULL DEFAULT 0 COMMENT '物体 Entry; 负数表示按 GUID 匹配(取绝对值)',
    `动作类型` VARCHAR(32) NOT NULL DEFAULT '' COMMENT '传送玩家/激活或使失活/释放技能/说话/召唤',
    `动作参数1` VARCHAR(255) NOT NULL DEFAULT '' COMMENT 'AuraID/坐标ID/文本/Entry',
    `动作参数2` INT NOT NULL DEFAULT 0 COMMENT 'AuraID2/坐标限/说话类型/持续分钟',
    PRIMARY KEY (`物体ID`, `动作类型`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '自定义AI物体动作表';

CREATE TABLE IF NOT EXISTS `_自定义AI_生物` (
    `生物ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '生物 Entry',
    `事件类型` VARCHAR(32) NOT NULL DEFAULT '' COMMENT '进入战斗/杀死玩家/怪物死亡/血量低于90%等',
    `事件阶段ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '阶段筛选, 0=所有阶段',
    `最小重复时间` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '秒',
    `最大重复时间` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '秒',
    `动作类型` VARCHAR(32) NOT NULL DEFAULT '' COMMENT '释放技能/说话/召唤/设定阶段/转换/移动范围等',
    `动作参数1` VARCHAR(255) NOT NULL DEFAULT '',
    `动作参数2` INT NOT NULL DEFAULT 0,
    `延迟时间` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '秒',
    `动作参数3` INT NOT NULL DEFAULT 0,
    KEY `idx_生物ID` (`生物ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '自定义生物事件脚本表';

CREATE TABLE IF NOT EXISTS `_模板_坐标` (
    `坐标ID` INT UNSIGNED NOT NULL COMMENT '被 传送/召唤 动作引用的编号',
    `地图ID` INT UNSIGNED NOT NULL DEFAULT 0,
    `X坐标` FLOAT NOT NULL DEFAULT 0,
    `Y坐标` FLOAT NOT NULL DEFAULT 0,
    `Z坐标` FLOAT NOT NULL DEFAULT 0,
    `O坐标` FLOAT NOT NULL DEFAULT 0,
    `备注` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '运营备注; 仅 GM 命令 ._add pos 写入, 代码不读',
    PRIMARY KEY (`坐标ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '共享传送点位表';

-- ---- 补列块(必须放在 CREATE 之后: 守卫要求表已存在) ----------------------------------------------
-- ★ 2026-09-26 补齐 `备注` 列 —— 它**不是新增字段**, 而是本文件当初建表时**漏掉**的一列:
--     旧核心 `CustomCommand.cpp:941-943 HandleAddPosCommand` 的 INSERT 写的是
--         `INSERT INTO _模板_坐标(备注,坐标ID,地图ID,X坐标,Y坐标,Z坐标,O坐标) VALUES ('%s','%u',…)`
--     (7 列, 含 `备注`), 而装载 SELECT(`Event.cpp:467-471`)只取 6 列 ⇒ 建表时按 SELECT 列抄,
--     把 `备注` 漏掉了。**线上库必然有这一列**(否则旧核心那条 INSERT 会报 `Unknown column`)。
--     ⇒ 全新安装会缺列, 而 `._add pos` 一旦补回就会撞 `[1054] Unknown column` —— 而 `[1054]`
--       是**致命错误**: `MySQLConnection.cpp:628-635` 对 `ER_BAD_FIELD_ERROR` 执行
--       `LOG_FATAL` + sleep + `ABORT()`(见技能"测试期两条定案")⇒ 直接打挂 worldserver。
--     ⇒ 这里补一列 + 一段幂等 ALTER(守卫 = "表存在 + 列不存在"), 两种导入顺序都安全。
--     列名保持旧核心原名(存量表不改名, CONVENTIONS §3); 位置放在**末尾** ⇒ 前 6 列的列序不变,
--     `Scripts.cpp:179` 那条按名取 6 列的 SELECT 不受影响。
SET @has_col = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_模板_坐标'
                  AND COLUMN_NAME = '备注');
SET @sql = IF(@has_col = 0,
              'ALTER TABLE `_模板_坐标` ADD COLUMN `备注` VARCHAR(255) NOT NULL DEFAULT '''' COMMENT ''运营备注; 仅 GM 命令 ._add pos 写入, 代码不读'' AFTER `O坐标`',
              'DO 0');
PREPARE zh_migrate FROM @sql;
EXECUTE zh_migrate;
DEALLOCATE PREPARE zh_migrate;
