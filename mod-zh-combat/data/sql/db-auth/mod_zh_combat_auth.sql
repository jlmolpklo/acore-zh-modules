-- ==================================================================================================
-- mod-zh-combat 登录库建表脚本 (acore_auth)
--
-- 导入方式: mysql -h <host> -u <user> -p acore_auth < mod_zh_combat_auth.sql
-- 与世界库/角色库脚本**分开导入**, 本文件只包含 acore_auth 库的表。
-- 约定同世界库: 只用 CREATE TABLE IF NOT EXISTS, **绝不 DROP**(存的是账号级玩家数据)。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 序位 27 SpellMod: 账号共享法术
--
-- 用途: `_技能.是否账号绑定` = 1 的技能, 角色学会后写入本表; 账号下其它角色登录时
--   由 SpellMod::LearnAccountSpell 自动补学(启动全量载入 + 登录时查内存副本)。
--
-- ⚠️ 勘误(2026-09-17): 此前文档误判本表为"上游 AzerothCore 内核表、无需建表" ——
--   实际它是**旧核心的自定义表**(旧核心把 INSERT 写进了 fork 的 LoginDatabase.cpp 预编译语句,
--   线上当年是运维手工建的, 旧核心仓库里同样没有 DDL)。新核心完全没有它 ⇒ 必须由本模块建。
--
-- 列名/列序来源: 旧核心 LoginDatabase.cpp 的
--   LOGIN_INS_ACCOUNT_SPELL = "INSERT INTO account_spells (account, spell) VALUES (?, ?)"
--   与 SpellMod.cpp 的 "SELECT account, spell FROM account_spells"。**保持英文列名**, 不要中文化。
--
-- 主键说明: 加了 (account, spell) 复合主键 —— 老库该表大概率没有主键, 可能存在重复行;
--   新库建表后同一账号同一技能不会写重。若从老库 dump 导入前, 建议先去重:
--     CREATE TABLE tmp_as AS SELECT DISTINCT account, spell FROM account_spells;  -- 确认行数后替换
--   (新核心模块的 INSERT 是异步执行, 撞主键只会记一条错误日志, 不影响运行。)
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `account_spells` (
    `account` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '账号 ID (acore_auth.account.id)',
    `spell`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '账号已记录的技能 ID(账号共享)',
    PRIMARY KEY (`account`, `spell`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 账号共享法术(登录库)';

-- --------------------------------------------------------------------------------------------------
-- ★ B4 提前登记: 旧核心登录库还有一张 `account_rank`(账号 -> level,value),
--   由旧核心 LoginDatabase.cpp 的 LOGIN_UPD_RANKVALUE / LOGIN_SEL_ACCOUNT_ID_BY_NAME_BUG 使用,
--   属序位 39 HonorRank(军衔)。本文件**先不建** —— 等 B4 迁移序位 39 时按真实列型补齐, 避免
--   凭两次语句猜列型。
-- ==================================================================================================
