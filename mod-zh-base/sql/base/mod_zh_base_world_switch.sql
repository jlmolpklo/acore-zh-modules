-- mod-zh-base / 序位 2: Switch 开关配置
-- 表结构参照旧核心线上库 (世界库 acore_world)。
-- 配置内容由线上 mysqldump 导出导入, 此处仅保证表存在。
--
-- ⚠️ 存量表绝不 DROP(CONVENTIONS.md §3): 本文件原有的 1 处 `DROP TABLE IF EXISTS` 已于 2026-09-18
--    移除 —— 这些表在线上库**已存在且有运营数据**(旧核心中文表名 = 线上真实表名), 运维若按
--    "先导 dump、后跑模块 SQL" 的顺序执行, DROP 会把配置整表抹掉。仅保留 `CREATE TABLE IF NOT EXISTS`
--    (线上已存在时是空操作), 两种导入顺序都安全。

CREATE TABLE IF NOT EXISTS `__通用配置` (
    `ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配置 ID, 对应 SwithTypes 枚举值',
    `参数` TEXT DEFAULT NULL COMMENT '参数, 支持 # 和 | 分隔',
    PRIMARY KEY (`ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '通用开关配置表(Switch)';