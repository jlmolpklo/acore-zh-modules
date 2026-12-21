-- mod-zh-framework / 序位 9: Requirement 需求模板
-- 表结构参照旧核心线上库 (世界库 acore_world)。
-- 数据由线上 mysqldump 导出导入, 此处仅保证表存在。
-- 注意: 列名必须与 Requirement.cpp 中 SELECT 顺序一致, 不要调整列顺序。
--
-- ⚠️ 存量表绝不 DROP(CONVENTIONS.md §3): 本文件原有的 1 处 `DROP TABLE IF EXISTS` 已于 2026-09-18
--    移除 —— 这些表在线上库**已存在且有运营数据**(旧核心中文表名 = 线上真实表名), 运维若按
--    "先导 dump、后跑模块 SQL" 的顺序执行, DROP 会把配置整表抹掉。仅保留 `CREATE TABLE IF NOT EXISTS`
--    (线上已存在时是空操作), 两种导入顺序都安全。

CREATE TABLE IF NOT EXISTS `_模板_需求` (
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需求模板 ID, 供各玩法引用',
    `会员等级` INT NOT NULL DEFAULT 0 COMMENT '需要会员等级: 正=大于等于, 负=必须等于',
    `军衔等级` INT NOT NULL DEFAULT 0 COMMENT '需要军衔等级: 正=大于等于, 负=必须等于',
    `成就点数` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要成就点数',
    `金币数量` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗金币数量(单位为金)',
    `积分数量` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗积分数量',
    `荣誉点数` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗荣誉点数',
    `竞技点数` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗竞技场点数',
    `物品ID1` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量1` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID2` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量2` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID3` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量3` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID4` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量4` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID5` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量5` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID6` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量6` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID7` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量7` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID8` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量8` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID9` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量9` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `物品ID10` MEDIUMINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品 ID',
    `物品数量10` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗物品数量',
    `经验数量` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗经验数量',
    `是否在副本` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=必须在副本内',
    `等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要人物等级',
    `自定义等级` INT NOT NULL DEFAULT 0 COMMENT '需要自定义等级: 正=大于等于, 负=必须等于',
    `自定义阵营ID` INT NOT NULL DEFAULT 0 COMMENT '需要自定义阵营(等于)',
    `GM命令组` TEXT DEFAULT NULL COMMENT '命令组 格式: 命令$图标$备注#命令$图标$备注',
    `灵力值` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '消耗灵力值',
    `转生等级` INT NOT NULL DEFAULT 0 COMMENT '需要转生等级: 正=大于等于, 负=必须等于',
    `地图组` TEXT DEFAULT NULL COMMENT '地图组 格式: 地图,区域,地区#地图,区域,地区',
    `技能或光环组` TEXT DEFAULT NULL COMMENT '技能组 正=技能 负=光环, # 分隔',
    `任务组` TEXT DEFAULT NULL COMMENT '任务组 正=未完成 负=已完成, # 分隔',
    `成就组` TEXT DEFAULT NULL COMMENT '成就组, # 分隔',
    PRIMARY KEY (`需求模板ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '需求模板表(Requirement)';