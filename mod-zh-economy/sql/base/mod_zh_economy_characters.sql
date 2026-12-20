-- mod-zh-economy / B6 经济域 —— 角色库建表
-- 本文件目标库: **角色库 acore_characters**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_characters < mod_zh_economy_characters.sql
--
-- ⚠️ 必须带库名(见 CONVENTIONS.md §2.3)。
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md §1.1: 角色库表名一律以单个 `_` 开头,
-- 记录型表用 `_类别_名称`(例: `_天赋_天赋加点记录`)。
--
-- ==================================================================================================
-- 表名说明: **故意沿用旧核心的历史拼写** `chatacters_token_monitor`(少一个 r)
-- --------------------------------------------------------------------------------------------------
-- 这是旧核心 `CommonFunc::UpdateTokenAmount` 的"积分变动流水"目标表, 由核心的预编译语句写入:
--     CharacterDatabase.cpp:596
--     PrepareStatement(CHAR_INS_TOKEN,
--         "INSERT INTO chatacters_token_monitor (time, name, guid, account, action, amount) VALUES (?,?,?,?,?,?)",
--         CONNECTION_ASYNC);
-- 它是旧核心线上库里**真实存在**的内部日志表 ⇒ 一旦"顺手改正"成 `_积分_流水` 之类的新名,
-- 历史流水就全部读不到、新流水也会写进另一张空表(**不报错**)。
--
-- ⇒ 与 `mod-zh-combat/sql/base/mod_zh_combat_characters.sql:8-13` 的 `chatacters_anticheat`
--   **同款处理**: 逐字沿用旧表名与旧列名, 并以"不丢线上数据"优先 —— 与 CONVENTIONS §1 的
--   中文表名约定冲突时,**以本文件注释为准**。
--   (本表由本文件 `CREATE TABLE IF NOT EXISTS` 建出 ⇒ **不需要**登记 `verify_exempt.txt`
--     —— 那份清单只用于"模块故意不建表"的存量表。)
--
-- 只写 `CREATE TABLE IF NOT EXISTS`, **绝不 DROP** —— 里面是运营审计用的积分流水。
-- 列名/顺序必须与 `src/Token/Token.cpp::Token::InsertMonitor` 的 INSERT 一致。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `chatacters_token_monitor` (
    `time`    VARCHAR(64) NOT NULL DEFAULT '' COMMENT '发生时间(中文串, 由 Token.cpp::EconomyTimeString 生成)',
    `name`    VARCHAR(12) NOT NULL DEFAULT '' COMMENT '角色名',
    `guid`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID (characters.guid)',
    `account` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '账号 ID',
    `action`  VARCHAR(64) NOT NULL DEFAULT '' COMMENT '变动原因(旧核心各调用点传的中文串, 逐字保留)',
    `amount`  BIGINT NOT NULL DEFAULT 0 COMMENT '变动值(正=增加, 负=扣减)',
    KEY `idx_account` (`account`),
    KEY `idx_guid` (`guid`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-economy: 积分变动流水(沿用旧核心表名拼写 chatacters_)';

-- ==================================================================================================
-- 序位 50 Lottery —— 彩票压注记录
--
-- ⚠️ **表名/列名沿用英文原名, 不是笔误**:
--   旧核心 `Lottery.cpp:44/218/249` 全程写死 `character_lottery` / `guidLow,lotteryType,lotteryAmount`,
--   **没有** `CONFIG_ZHCN_DB` 双分支 ⇒ 线上库里本来就是英文名。按 CONVENTIONS §1.1 的例外
--   (与 `_ui_rune` / `character_custom_skill` / `character_recruit` / `_command` 同款),
--   **沿用英文原名、零迁移**; 硬改成 `_彩票_压注` 会建出一张空表 —— 线上在途压注读不到、
--   玩家压的注凭空消失, 而且**不报错**。
--   (本表由本文件 `CREATE TABLE IF NOT EXISTS` 建出 ⇒ 不需要登记 `verify_exempt.txt`。)
--
-- ⚠️ 只 `CREATE TABLE IF NOT EXISTS`, **绝不 DROP**: 里面是"本轮还没开奖"的玩家压注,
--   开奖时会被 `TRUNCATE`(Lottery.cpp::LotteryEnd) ⇒ 丢一次 = 玩家积分白扣。
--
-- ⚠️ **不要加主键 / 唯一键**: 旧核心每次压注 `INSERT` 一行(同一玩家可有多行),
--   `GetPlayerLotteryAmount` 按 `guidLow` 累加。加唯一键会让第二次压注直接失败。
--   同理不要改列顺序 —— 旧核心的 INSERT 是**不带列名列表**的 `VALUES('%u','%u','%u')`。
--   (本模块的 INSERT 已补上列名列表, 更稳; 但线上表的列顺序仍是 3 列这个顺序。)
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `character_lottery` (
    `guidLow`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '压注角色 GUID(characters.guid)',
    `lotteryType`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '压注类型(0=豹子 / 1=大 / 2=小)',
    `lotteryAmount` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '压注数量(1 注 = 1 积分)',
    KEY `idx_guidLow` (`guidLow`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '彩票压注记录(序位 50, 沿用旧核心英文表名 character_lottery)';
