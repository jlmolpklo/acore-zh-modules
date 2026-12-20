-- mod-zh-instance / B5 副本与活动 —— 角色库建表
-- 本文件目标库: **角色库 acore_characters**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_characters < mod_zh_instance_characters.sql
--
-- ⚠️ **必须带库名**: 迁移块用 DATABASE() 判定默认库, 若连接未指定默认库, DATABASE() 返回 NULL,
--    迁移会被**静默跳过**(表能建出来, 存量数据却迁不过来)。世界库侧的对象见 mod_zh_instance_world.sql。
--
-- 本文件是 mod-zh-instance 的**第一份角色库 SQL** —— 此前本模块的表全在世界库
-- (mod_zh_instance_world.sql)。新增原因: 序位 47b-3 ArenaDuel 的存量表
-- `characters_arena_duel` 在角色库, 原先按「只读写不建表」登记在 verify_exempt.txt,
-- 全新安装开服即报 [1146]; 现按用户决定并入模块 SQL(2026-09-21)。
-- ⚠️ 新增本文件后**必须**回 apps/import_module_sql.sh 的「[2/3] 角色库」段补挂,
--    否则一键导入会**静默**漏掉它(该清单是手工维护的, 见脚本头部说明)。
--
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   本文件的表装着**玩家数据**(每个人的擂台赛报名状态), 统一只写 `CREATE TABLE IF NOT EXISTS`,
--   **刻意不加 DROP TABLE**(存量表绝不 DROP, 见 CONVENTIONS.md 与 apps/import_module_sql.sh 头部)。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- ★★ 旧核心遗留「存量表」段（1 张）—— 英文表名/列名，是命名约定的例外段
-- ==================================================================================================
-- 本表**故意保持英文表名 + 英文列名**，与本模块其他表的「中文表名」约定**相反** ——
-- 这是 CONVENTIONS.md 铁律 8 的例外段（§4.7「全英文名 + 无 DDL」类）:
--   · 旧核心对它的读写**不分** `CONFIG_ZHCN_DB` 中英分支（旧源码直写英文表名, 见下「判定依据」）；
--   · 全仓（含旧核心 `data/sql` 与 3.3 MB commit 转储）**搜不到它的任何 DDL**；
--   ⇒ 硬改中文名会建出一张空表、线上报名状态读不到**且不报错**（CONVENTIONS §4 的「猜表名」坑）。
--
-- ⚠️⚠️ 本段的 DDL **不是权威结构** ⚠️⚠️（依据与风险说明见
--   modules/mod-zh-chars/sql/base/mod_zh_chars_characters.sql 的同名段落）
--   · **列名 = 100% 由模块代码的 SQL 语句反推**（`文件:行号` 证据写在表上方）；
--   · **类型 = 由 C++ 侧类型强推**；**主键 = 推测**，但 `REPLACE INTO` 语义要求唯一键。
--   ⇒ **线上环境请优先从旧核心库 dump 这张表**；本段只在拿不到 dump 时用于**全新安装**。
--     线上已存在时 `CREATE TABLE IF NOT EXISTS` 是**空操作**，不会碰已有数据。
-- 配套: apps/import_module_sql.sh 头部的「存量表」段说明了全部 8 张的现状。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 序位 47b-3 ArenaDuel（modules/mod-zh-instance/src/ArenaDuel/ArenaDuel.cpp）
-- --------------------------------------------------------------------------------------------------
-- [判定依据] 旧核心里这张表**本来就是英文名**(不是"沿用英文名", 而是旧核心根本没有中文分支):
--     旧 `CharacterDatabase.cpp:598`  `CHAR_REP_ARENA_DUEL` = `REPLACE INTO characters_arena_duel
--                                       (guid, selected, winnum) VALUES (?, ?, ?)`
--     旧 `CharacterDatabase.cpp:599`  `CHAR_DEL_ARENA_DUEL` = `TRUNCATE TABLE characters_arena_duel`
--     旧 `ArenaDuel.cpp:53`           `SELECT guid,selected,winnum FROM characters_arena_duel`
-- [列名依据] 3 列（ArenaDuel.cpp:301 与 :336）:
--     SELECT guid, selected, winnum FROM characters_arena_duel
--     REPLACE INTO `characters_arena_duel` (`guid`, `selected`, `winnum`) VALUES (?, ?, ?)
-- [主键依据] `REPLACE INTO` **要求唯一键**, 否则退化成 INSERT、每次登录/登出堆一行;
--   `guid` 是唯一候选 ⇒ PRIMARY KEY (`guid`)。**推测, 但语义上必须**。
-- [类型依据] `selected` 由 `Get<bool>()` 读出、写入时显式转 `uint32(bool)` ⇒ TINYINT(1);
--   `winnum` 由 `Get<uint32>()` ⇒ INT UNSIGNED。
-- [新核心侧实现] 已无 `CHAR_REP_ARENA_DUEL` / `CHAR_DEL_ARENA_DUEL` 两个 PreparedStatement
--   枚举(grep 确认)⇒ ArenaDuel.cpp 改走裸 SQL(`CharacterDatabase.Query` / `.Execute`)。
CREATE TABLE IF NOT EXISTS `characters_arena_duel` (
    `guid`     INT UNSIGNED NOT NULL DEFAULT 0,
    `selected` TINYINT(1)   NOT NULL DEFAULT 0,
    `winnum`   INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`guid`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '旧核心存量表: mod-zh-instance 序位 47b-3 竞技场擂台赛报名';
