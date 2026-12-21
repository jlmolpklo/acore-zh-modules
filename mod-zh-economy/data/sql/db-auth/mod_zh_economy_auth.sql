-- mod-zh-economy / B6 经济域 —— 登录库建表 + 存量数据迁移
-- 本文件目标库: **登录库 acore_auth**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_auth < mod_zh_economy_auth.sql
--
-- ⚠️ **必须带库名**: 迁移块用 DATABASE() 判定默认库, 若连接未指定默认库, DATABASE() 返回 NULL,
--    迁移会被**静默跳过**(表能建出来, 存量数据却迁不过来)。见 CONVENTIONS.md §2.3。
-- ⚠️ 本仓的登录库模块 SQL 已有两份(mod-zh-chars / mod-zh-combat), 这是**第三份**, 导入时别漏。
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   §1.1 登录库**新建**表按世界库的业务级规则 `_类别_名称`(首例 = 序位 39 的 `_军衔_账号`)。

-- ==================================================================================================
-- 积分(Token)基础设施 —— 账号级积分
--
-- 旧核心把积分写在**内核表 `account` 的两个自定义列**上:
--     CommonFunc.cpp:57   SELECT tokenAmount      FROM account WHERE id = '%u'   (读)
--     CommonFunc.cpp:68   SELECT totalTokenAmount FROM account WHERE id = '%u'   (读, 累计)
--     CommonFunc.cpp:80   UPDATE account SET tokenAmount = tokenAmount + '%u'    (增)
--     CommonFunc.cpp:82   UPDATE account SET tokenAmount = tokenAmount - '%u'    (扣)
-- 那是核心改动, 与本轮"核心零改动"硬目标冲突; CONVENTIONS.md §4.7 也把 `account` 明确列入
-- "内核自有表(模块不建、不要碰)"。
--
-- ⇒ 与序位 39(军衔 `account.hrLevel` → `_军衔_账号`)、序位 41(VIP `account.vipLevel` →
--   `_会员_账号`)**完全同类**: 改存登录库**模块自管表** `_积分_账号`, 并配一段
--   "从内核表搬列"的迁移块(见本文件末尾)。
--   旧的 `account.tokenAmount` / `account.totalTokenAmount` 两列**保留不 DROP** ——
--   若将来要回滚到旧核心, 可反向搬一次; 也兼容外部网页/商城仍按旧列读写。
--
-- ★ 为什么是 3 列(比 B4 那两张表多一列)
--   `累计积分`(旧 `totalTokenAmount`)是**只读**列: 旧核心对 **DB 列** `account.totalTokenAmount`
--   只有 `CommonFunc.cpp:68` 一处**读**、**零写入方** ⇒ 它很可能由**外部网页/商城**维护。
--   (⚠️ 旧核心另有一个**同名但不同物**的 Player 内存字段 `Player.h:1476`, 全库唯一写点是
--    构造函数 `Player.cpp:844` 置 0 ⇒ 恒为 0; 那 5 处 `totalTokenAmount` 的逐处判据
--    见 `src/Token/Token.h` 的 [已知差异] (b)。)
--   本模块**不发明写入行为**, 原样只读(详见 `src/Token/Token.h` 的 [已知差异] (b))。
--   ⚠️ 正因如此, `Token::SaveToDb` **不能用 `REPLACE INTO`**(那会把 `累计积分` 重置为 0),
--      必须用 `INSERT ... ON DUPLICATE KEY UPDATE` 只更新 `积分` 列。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_积分_账号` (
    `账号ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '账号 ID (acore_auth.account.id)',
    `积分`     BIGINT       NOT NULL DEFAULT 0 COMMENT '当前可用积分(旧核心 account.tokenAmount 列; 有符号, 可为负的历史值一律视为 0)',
    `累计积分` BIGINT       NOT NULL DEFAULT 0 COMMENT '累计积分(旧核心 account.totalTokenAmount 列; 由外部网页/商城维护, 游戏侧只读不写)',
    PRIMARY KEY (`账号ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-economy: 账号级积分(旧核心 account.tokenAmount / totalTokenAmount 两列)';

-- [迁移 1] account.tokenAmount / account.totalTokenAmount 两列 -> `_积分_账号`
-- 类型: **从别处搬数据型**(源是内核表的**列**而不是表) ⇒ 按 CONVENTIONS.md §2.4, 守卫是
--   "源在 + 目标表**为空**", 位置必须在 `CREATE TABLE` **之后**(放前面会因目标表不存在而报错)。
-- 守卫比常规多一条: 源是列 ⇒ 要先查 information_schema.COLUMNS。
--   全新安装(新核心的 account 表没有这两列) ⇒ 守卫不成立, 跳过;
--   线上库(两列都在)且目标表为空 ⇒ 搬一次; 已搬过(目标表非空)⇒ 跳过, 可重复执行。
-- ⚠️ 要求**两列都在**才搬: 旧核心的这两列是同一批 fork 改动一起加的
--    (`CommonFunc.cpp:57/68/80/82` 四处成对出现)。只存在一列说明库被人手工改过,
--    此时**宁可整段跳过**也不要搬半份数据 —— 目标表为空时, 手工补一次即可。
-- ⚠️ 只搬"两列至少有一个非 0"的行: 0 等价于"表里没有这一行"
--    (旧 `GetTokenAmount` / `GetTotalTokenAmount` 查不到行都返回 0), 少搬不会改变行为。
SET @has_src_1 = (SELECT COUNT(*) FROM information_schema.COLUMNS
                  WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'account'
                    AND COLUMN_NAME = 'tokenAmount');
SET @has_src_2 = (SELECT COUNT(*) FROM information_schema.COLUMNS
                  WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'account'
                    AND COLUMN_NAME = 'totalTokenAmount');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_积分_账号');
SET @dst_rows = (SELECT COUNT(*) FROM `_积分_账号`);
SET @sql = IF(@has_src_1 = 1 AND @has_src_2 = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_积分_账号` (`账号ID`, `积分`, `累计积分`) SELECT `id`, `tokenAmount`, `totalTokenAmount` FROM `account` WHERE `tokenAmount` <> 0 OR `totalTokenAmount` <> 0',
              'DO 0');
PREPARE zh_mig_token FROM @sql;
EXECUTE zh_mig_token;
DEALLOCATE PREPARE zh_mig_token;
