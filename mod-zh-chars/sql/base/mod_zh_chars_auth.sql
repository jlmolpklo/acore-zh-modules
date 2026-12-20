-- mod-zh-chars / B4 玩家养成 —— 登录库建表 + 存量数据迁移
-- 本文件目标库: **登录库 acore_auth**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_auth < mod_zh_chars_auth.sql
--
-- ⚠️ **必须带库名**: 迁移块用 DATABASE() 判定默认库, 若连接未指定默认库, DATABASE() 返回 NULL,
--    迁移会被**静默跳过**(表能建出来, 存量数据却迁不过来)。世界库/角色库侧的对象见
--    mod_zh_chars_world.sql / mod_zh_chars_characters.sql。
--
-- ⚠️ 登录库的表**不都是内核自带的** —— 教训见 CONVENTIONS.md §6(事故记录): 旧核心的
--    `account_spells` 曾被误判成"上游内核表", 导致开服报 `[1146] Table 'acore_auth.account_spells'
--    doesn't exist`。新增 `mod_zh_combat_auth.sql` 时才补上。本文件是登录库的**第二份**模块 SQL。
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:

-- ==================================================================================================
-- 序位 39 HonorRank —— 军衔(账号级军衔等级)
--
-- 旧核心把"账号的军衔等级"写在**内核表 `account` 的自定义列 `hrLevel`** 上:
--     CommonFunc.cpp:822  UPDATE account SET hrLevel = '%u' WHERE id = '%u'
--     CommonFunc.cpp:846  SELECT hrLevel FROM account WHERE id = '%u'
-- 那是核心改动, 与本轮"核心零改动"硬目标冲突; CONVENTIONS.md §4.7 也把 `account` 明确列入
-- "内核自有表(模块不建、不要碰)"。
--
-- ⇒ 改存登录库**模块自管表** `_军衔_账号`, 并配一段"从内核表搬列"的迁移块(见本文件末尾)。
--   旧的 `account.hrLevel` 列**保留不 DROP** —— 若将来要回滚到旧核心, 可反向搬一次。
--
-- --------------------------------------------------------------------------------------------------
-- ★ 表名为什么是 `_军衔_账号`(登录库命名的第一条先例)
-- --------------------------------------------------------------------------------------------------
--   CONVENTIONS.md §1.1 里登录库那一栏只写了"沿用旧核心名字", 说的是**已存在的**旧表
--   (`account_spells` / `account_rank`)。本表是我们**新建**的, 没有旧名可沿用,
--   于是按世界库的业务级规则 `_类别_名称` 取名 —— 与 `_物品_每日上限`(mod-zh-items)、
--   `_技能_光环触发`(mod-zh-combat) 同一套构词法。
--   ⚠️ 更正一处旧记录: `account_rank`(account -> level, value) 是**序位 40 Rank(自定义等级)**
--   的表(旧 Rank.cpp:163 / LoginDatabase.cpp 的 LOGIN_UPD_RANKVALUE), **不是**序位 39 的。
--   CONVENTIONS.md §4.3 / §4.7 与 MIGRATION_PROGRESS.md 此前都把它记在 39 名下, 已一并更正。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_军衔_账号` (
    `账号ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '账号 ID (acore_auth.account.id)',
    `军衔等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '该账号已达到的最高军衔等级(1-14; 0 = 无军衔)',
    PRIMARY KEY (`账号ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 39: 账号级军衔等级(旧核心 account.hrLevel 列)';

-- [迁移 1] account.hrLevel 列 -> `_军衔_账号`.`军衔等级`
-- 类型: **从别处搬数据型** ⇒ 按 CONVENTIONS.md §2.4, 守卫是"源在 + 目标表**为空**",
-- 位置必须在 `CREATE TABLE` **之后**(放前面会因目标表不存在而直接报错)。
-- 守卫比常规多一条: 源是**内核表的列**而不是表 ⇒ 要先查 information_schema.COLUMNS。
--   全新安装(新核心的 account 表没有 hrLevel 列) ⇒ 守卫不成立, 跳过;
--   线上库(列存在)且目标表为空 ⇒ 搬一次; 已搬过(目标表非空)⇒ 跳过, 可重复执行。
-- ⚠️ 只搬 > 0 的行: 0 等价于"表里没有这一行"(旧 `getAccountHrTitleLevel` 查不到行就返回 0)。
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'account'
                  AND COLUMN_NAME = 'hrLevel');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_军衔_账号');
SET @dst_rows = (SELECT COUNT(*) FROM `_军衔_账号`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_军衔_账号` (`账号ID`, `军衔等级`) SELECT `id`, `hrLevel` FROM `account` WHERE `hrLevel` > 0',
              'DO 0');
PREPARE zh_mig_honorrank FROM @sql;
EXECUTE zh_mig_honorrank;
DEALLOCATE PREPARE zh_mig_honorrank;

-- ==================================================================================================
-- 序位 41 VIP —— 会员等级(账号级)
--
-- 旧核心把"账号的会员等级"写在**内核表 `account` 的自定义列 `vipLevel`** 上:
--     VIP.cpp:255   SELECT vipLevel FROM account WHERE id = '%u'        (登录装载)
--     VIP.cpp:152   UPDATE account SET viplevel = viplevel + 1 WHERE id = '%u'   (升级)
--     CustomCommand.cpp:2025  UPDATE account SET viplevel = '%u' WHERE id = '%u' (GM 命令, 待办)
-- 那是核心改动, 与本轮"零核心改动"硬目标冲突; CONVENTIONS.md §4.7 也把 `account` 明确列入
-- "内核自有表(模块不建、不要碰)"。
--   ⇒ 与序位 39 军衔(account.hrLevel -> `_军衔_账号`)完全同类, 改存登录库**模块自管表**
--     `_会员_账号`, 并配一段"从内核表搬列"的迁移块(见本文件末尾)。
--     旧的 `account.vipLevel` 列**保留不 DROP** —— 若将来要回滚到旧核心, 可反向搬一次。
--
-- ★ 表名: 沿用序位 39 立的登录库命名先例(`_类别_名称`, 见上一条的"★ 表名为什么是 `_军衔_账号`")。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_会员_账号` (
    `账号ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '账号 ID (acore_auth.account.id)',
    `会员等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '该账号当前的会员等级(0 = 非会员)',
    PRIMARY KEY (`账号ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 41: 账号级会员等级(旧核心 account.vipLevel 列)';

-- [迁移 2] account.vipLevel 列 -> `_会员_账号`.`会员等级`
-- 类型/守卫/位置与上一条 [迁移 1] 完全同类(守卫 = 源列在 + 目标表为空; 放在 CREATE 之后)。
-- ⚠️ 只搬 > 0 的行: 0 等价于"表里没有这一行"(旧 `VIPLogin::OnLogin` 查不到行就置 0,
--    而 `GetVIPTitle`/`GetRate` 对 0 级都不会命中任何一行 ⇒ 与"没有这一行"同效)。
-- ⚠️ 列名大小写: 旧核心自己就写混用(`viplevel` / `vipLevel`), MySQL 的 information_schema
--    COLUMN_NAME 比较是大小写不敏感的, 这里按代码里的驼峰写法比对即可。
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'account'
                  AND COLUMN_NAME = 'vipLevel');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_会员_账号');
SET @dst_rows = (SELECT COUNT(*) FROM `_会员_账号`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_会员_账号` (`账号ID`, `会员等级`) SELECT `id`, `vipLevel` FROM `account` WHERE `vipLevel` > 0',
              'DO 0');
PREPARE zh_mig_vip FROM @sql;
EXECUTE zh_mig_vip;
DEALLOCATE PREPARE zh_mig_vip;

-- ==================================================================================================
-- ★★ 旧核心遗留「存量表」段（1 张）—— 英文表名/列名，是命名约定的例外段
-- ==================================================================================================
-- 说明与风险（**列名 100% 由代码反推、类型由 C++ 类型强推、主键为推测**）见
-- mod_zh_chars_characters.sql 的同名段落 —— 本文件与它同属 mod-zh-chars 的存量表，
-- 只是目标库不同（登录库 vs 角色库）。**线上环境请优先从旧核心库 dump 这张表。**
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 序位 40 Rank（modules/mod-zh-chars/src/Rank/Rank.cpp）—— 登录库侧
-- --------------------------------------------------------------------------------------------------
-- [列名依据] 3 列（Rank.cpp:260 / :283）:
--     REPLACE INTO `account_rank` (`account`, `level`, `value`) VALUES (?, ?, ?)
--     SELECT `level`, `value` FROM `account_rank` WHERE `account` = ?
-- [主键依据] `REPLACE INTO` **要求唯一键**, 否则每次登出都会堆一行;
--   `account` 是唯一候选 ⇒ PRIMARY KEY (`account`)。**推测, 但语义上必须**。
-- [类型依据] `account` 来自 `GetSession()->GetAccountId()`（uint32）;
--   `level` / `value` 均由 `Get<uint32>()` 读出 ⇒ 三列皆 INT UNSIGNED。
-- [使用条件] 只有 `Rank::AccountBind()` 为真（账号绑定模式）时才读写本表; 否则走角色库
--   `character_rank`（见 mod_zh_chars_characters.sql）。
-- ⚠️ 本表只在**登录 / 登出**时读写, 不参与开服装载 —— 但表不存在会在每次登录刷 [1146]。
CREATE TABLE IF NOT EXISTS `account_rank` (
    `account` INT UNSIGNED NOT NULL DEFAULT 0,
    `level`   INT UNSIGNED NOT NULL DEFAULT 0,
    `value`   INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`account`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '旧核心存量表: mod-zh-chars 序位 40 账号修炼进度';
