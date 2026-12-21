-- mod-zh-custom / CombatBalance(急速平衡)
-- 新增功能自管表(非迁移, 无旧核心出处)。表名按 modules/mod-zh-base/CONVENTIONS.md §1.1
-- 世界库业务级规则 `_类别_名称`; 列名一并中文(§1.2)。
-- 导入: mysql -u<user> -p --default-character-set=utf8mb4 acore_world < mod_zh_custom_world.sql
-- ⚠️ 一律 CREATE TABLE IF NOT EXISTS、绝不 DROP(CONVENTIONS.md §2.1 / §3)。
--
-- ★ 本文件的角色(2026-10-12 起): **权威 DDL 备份**。
--   常规部署无需手工跑本文件 —— worldserver 启动时 src/SqlBootstrap/ 会自检自建
--   (缺表才建、缺开关行才补, 绝不覆盖已调参数); 本文件的 DELETE+INSERT 语义是
--   "重跑即重置为默认值", 用于手工全量重置。两处 DDL 修改时必须同步。

-- ---- 1. 急速技能名单(白/黑名单兜底) ----
-- 白名单: 强制按物理补偿处理 —— 适用"吃攻击强度但 DmgClass 未标 MELEE/RANGED"的技能(部分流血等);
--         白名单技能按近战急速评级(CR_HASTE_MELEE)取过剩急速。
-- 黑名单: 明确排除 —— 特殊机制技能不做任何急速平衡调整。
CREATE TABLE IF NOT EXISTS `_平衡_急速技能名单` (
    `技能ID` INT UNSIGNED NOT NULL COMMENT '技能 ID',
    `名单类型` TINYINT UNSIGNED NOT NULL DEFAULT 1 COMMENT '1=白名单(强制物理补偿) 2=黑名单(排除)',
    `备注` VARCHAR(100) NOT NULL DEFAULT '' COMMENT '运营备注',
    PRIMARY KEY (`技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '急速平衡-技能名单(CombatBalance)';

-- ---- 2. 开关默认值(复用 mod-zh-base 的 __通用配置; 段位 400~404 归 mod-zh-custom) ----
-- ⚠️ DELETE+INSERT 保证可重复执行; 重复导入会重置为默认值, 运营调参后请勿重复执行本段。
-- 参数格式(与 SwithTypes 枚举注释一致, | 分隔):
--   400 总开关:          0=关(默认) 1=开
--   401 物理技能补偿:    阈值急速%|每1%过剩急速->伤害加成(千分比)|加成上限%
--                        默认 30|500|20 = 急速超过 30% 的部分, 每 1% 折算 +0.5% 物理技能伤害, 最高 +20%
--   402 法系急速软上限:  软上限急速%|超出部分保留%
--                        默认 30|50 = 急速超过 30% 的部分, DPS 收益只保留一半
--   403 DK符文急速:      0=关(默认) 1=开 (急速加速符文冷却/恢复, 1:1 标准转化)
--   404 DK符文急速参数:  阈值急速%|收益上限(百分点)|转化率(千分比)
--                        默认 0|100|1000 = 急速全额 1:1 转化, 恢复速度最高 ×2(快一倍)
DELETE FROM `__通用配置` WHERE `ID` IN (400, 401, 402, 403, 404);
INSERT INTO `__通用配置` (`ID`, `参数`)
VALUES (400, '0'),
       (401, '30|500|20'),
       (402, '30|50'),
       (403, '0'),
       (404, '0|100|1000');
