-- mod-zh-framework / 序位 13: MainFunc 主功能菜单配置表
-- 数据来源: 旧核心 `Custom/MainFunc/MainFunc.cpp:44-48` 的 **CONFIG_ZHCN_DB 中文分支**
--           ⇒ `__主功能配置` 与下列 15 个列名就是**线上库的真实表名/列名**, 沿用、零迁移、不 DROP。
--           英文侧 `_function` 不迁移(线上未使用)。
-- 由 MainFunc.cpp 单一 SELECT 一次性拉取列序, 请勿调整列顺序。
-- 注意: 列 `类型` 取值 Item/NPC/GameObject(空则按全息判定), `阵营` 取 联盟/部落(空为通用),
--       `功能选择` 取值见 MainFunc.h MFTypes 说明, 未识别的字符串按"无功能"处理。
--
-- ⚠️ 存量表绝不 DROP(CONVENTIONS.md §3): 本文件原有的 1 处 `DROP TABLE IF EXISTS` 已于 2026-09-18
--    移除 —— 这些表在线上库**已存在且有运营数据**(旧核心中文表名 = 线上真实表名), 运维若按
--    "先导 dump、后跑模块 SQL" 的顺序执行, DROP 会把配置整表抹掉。仅保留 `CREATE TABLE IF NOT EXISTS`
--    (线上已存在时是空操作), 两种导入顺序都安全。
--
-- ★ 2026-09-18 修正 5 处**列名与线上不一致**(见 features.txt 修复 (b)):
--     旧(线上真实列名)          →  本文件曾误写为
--     `生物物品或物体ID`             `载体ID`
--     `GM命令组`                     `命令组`
--     `小图标ID`                     `小图标`
--     `联盟传送坐标ID`               `联盟坐标ID`
--     `部落传送坐标ID`               `部落坐标ID`
--   后果: 线上表已存在 ⇒ `CREATE TABLE IF NOT EXISTS` 是空操作、**不会**改列名,
--         而 MainFunc.cpp 按误写的列名 SELECT ⇒ 开服即 `Unknown column '载体ID' in 'field list'`,
--         **整个主功能菜单体系(所有玩法入口)加载失败**。属"猜列名"类错误(CONVENTIONS §4.0)。
--   修法: 代码与建表统一回到旧核心中文分支的**原列名**, 零迁移。
--         (C++ 侧成员名 `Entry`/`Command`/`SmallIcon`/`PosA`/`PosH` 保持不变, 只改 SQL 里的列名。)

CREATE TABLE IF NOT EXISTS `__主功能配置` (
    `生物物品或物体ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品/NPC/物体 Entry(按 `类型` 解释)',
    `菜单ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '本级菜单编号 (输出顺序)',
    `上级菜单ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '上级菜单编号, 0=顶层',
    `GM命令组` TEXT COMMENT '进入该菜单时执行的命令组(# 分隔, 可选)',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '对应 _模板_需求, 0=无需求',
    `奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '对应 _模板_奖励, 0=无奖励',
    `小图标ID` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '客户端小图标编号',
    `大图标` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '客户端菜单大图标(字符串 key)',
    `菜单文本` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '菜单显示文字',
    `联盟传送坐标ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '联盟侧传送点(_模板_坐标.坐标ID)',
    `部落传送坐标ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '部落侧传送点(_模板_坐标.坐标ID)',
    `类型` VARCHAR(12) NOT NULL DEFAULT '' COMMENT '载体类型: Item / NPC / GameObject, 空=自动判定',
    `阵营` VARCHAR(12) NOT NULL DEFAULT '' COMMENT '归属阵营: 联盟 / 部落, 空=阵营不限',
    `功能选择` VARCHAR(64) NOT NULL DEFAULT '' COMMENT '入口功能标识(见 MFTypes), 对应 MainFunc 内建功能',
    `弹窗文本` VARCHAR(5000) NOT NULL DEFAULT '' COMMENT '打开该菜单时弹窗文本 (空=不弹)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '主功能菜单配置表';

-- 示例(可选): 物品 90000 -> 主菜单
-- INSERT INTO `__主功能配置` (`生物物品或物体ID`,`菜单ID`,`上级菜单ID`,`功能选择`,`弹窗文本`)
-- VALUES (90000, 0, 0, '主菜单', '欢迎使用');
