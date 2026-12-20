-- mod-zh-pvp / B7 PVP 域 —— 角色库建表 + 存量数据迁移
-- 本文件目标库: **角色库 acore_characters**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_characters < mod_zh_pvp_characters.sql
--
-- ⚠️ **必须带库名**: 迁移块用 DATABASE() 判定默认库, 若连接未指定默认库, DATABASE() 返回 NULL,
--    迁移会被**静默跳过**(表能建出来, 存量数据却迁不过来)。世界库侧的对象见 mod_zh_pvp_world.sql。
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   角色库表名一律以单个 `_` 开头(单概念状态表用 `_名称`), 列名一并中文。
--   旧核心把玩家数据直接加在核心表 `characters` 上, 零核心改动 ⇒ 一律改为模块自管表。
--
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   本文件的表装着**玩家数据**(每个人的门派归属), 统一只写 `CREATE TABLE IF NOT EXISTS`,
--   **刻意不加 DROP TABLE**。
--
-- 关于迁移块的**位置**:
--   本文件的迁移是"从别处搬数据进来"(源是 characters 的列), 守卫 = "源列存在 + 目标表为空",
--   因此**必须放在 CREATE TABLE 之后** —— 若放在建表之前, 目标表还不存在,
--   `SELECT COUNT(*) FROM 目标表` 会直接报错。(见 CONVENTIONS.md §2.4。)
--
-- 关于旧核心留下的 characters 列:
--   `faction` 这一列是旧核心加到核心表 characters 上的。新核心没有它, 本模块也**不碰核心表**
--   ⇒ 只"读出来搬走", 不 DROP COLUMN。留在线上表里的后果仅仅是新核心写 characters 时不再列出
--   这一列, 旧值静默保留, 无副作用(与 mod-zh-chars 的 `_灵力` / `_转生` / `_泡点` 同款)。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- 序位 61 Faction —— 自定义阵营(门派)归属
--
-- 旧核心: `Player.h:1411` 的 `uint32 faction`(构造函数置 0, `Player.cpp:807`)
--         + `characters` 表的 1 列 `faction`(登录读、加入/退出写)。
-- 新核心: Player 字段 -> 本模块内 `m_factions`(按 ObjectGuid 索引, 登出 erase);
--         characters 列 -> 本表。
--
-- 列名必须与 Faction.cpp 的 SELECT / REPLACE 一致(校验脚本第 [6] 项核对列序), 不要随意改名。
--
-- ⚠️ 关于"查不到行"的取值: 旧核心的读路径是
--        `SELECT faction FROM characters WHERE guid = %u` -> 查到就覆盖 `player->faction`
--    (角色在 characters 里必然有一行 ⇒ 线上"查不到"不可达);
--    迁移到模块自管表后, "查不到行"变成**可达状态**(迁移之后新建的角色 / 从未加入门派的角色)
--    ⇒ 本模块取 **0**(即旧核心那列的默认值 / 构造值), 语义 = "未加入任何门派"。
--    为此迁移块只搬 `faction > 0` 的行: 0 与"表里没有这一行"完全等价, 不搬反而更干净。
--    (与序位 41 `_泡点` 只搬 `onlineRewardedCount > 0` 同款做法。)
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_阵营` (
    `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `阵营ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '当前门派 ID(旧 characters.faction); 0 = 未加入',
    PRIMARY KEY (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-pvp 序位 61: 玩家自定义阵营(门派)归属';

-- [迁移 1] characters.faction 列 -> `_阵营`.`阵营ID`
-- 旧列留在线上表里不 DROP(见本文件头"关于旧核心留下的 characters 列")。
-- 只搬 > 0 的行: 0 等价于"表里没有这一行"(见上面的说明 —— 本模块对"查不到行"取 0)。
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters'
                  AND COLUMN_NAME = 'faction');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_阵营');
SET @dst_rows = (SELECT COUNT(*) FROM `_阵营`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_阵营` (`角色GUID`, `阵营ID`) SELECT `guid`, `faction` FROM `characters` WHERE `faction` > 0',
              'DO 0');
PREPARE zh_mig_faction FROM @sql;
EXECUTE zh_mig_faction;
DEALLOCATE PREPARE zh_mig_faction;

-- ⚠️ 导入后请核对一次搬过来的行数(与线上 `SELECT COUNT(*) FROM characters WHERE faction > 0` 对齐):
--     SELECT COUNT(*) FROM `_阵营`;

-- ==================================================================================================
-- ★★ 旧核心遗留「存量表」段（2 张）—— 与上文模块自管表**命名约定不同**，务必先读这段
-- ==================================================================================================
-- 本段 2 张表**故意保持英文表名 + 英文列名**，与本模块上文「角色库表名一律以单个 `_` 开头、
-- 列名一并中文」的约定**相反** —— 这是 CONVENTIONS.md 铁律 8 的例外段（§4.7「全英文名 + 无 DDL」类）：
--   · 旧核心对这些表的读写**不分** `CONFIG_ZHCN_DB` 中英分支（源码里直写英文表名）；
--   · 全仓（含旧核心 `data/sql` 与 3.3 MB commit 转储）**搜不到它们的任何 DDL**；
--   ⇒ 硬改中文名会建出一张空表、线上"谁占了这座城 / 名次称号"读不到**且不报错**。
--
-- ⚠️⚠️ 本段的 DDL **不是权威结构** ⚠️⚠️（依据与风险说明见
--   modules/mod-zh-chars/sql/base/mod_zh_chars_characters.sql 的同名段落）
--   · **列名 = 100% 由模块代码的 SQL 语句反推**（`文件:行号` 证据写在每张表上方）；
--   · **类型 = 由 C++ 侧类型强推**；**主键 = 推测**，但 `REPLACE INTO` 语义要求唯一键。
--   ⇒ **线上环境请优先从旧核心库 dump 这 2 张表**；本段只在拿不到 dump 时用于**全新安装**。
--     线上已存在时 `CREATE TABLE IF NOT EXISTS` 是**空操作**，不会碰已有数据。
--
-- 起因: 2026-09-21 序位 37 功能测试时开服即报 `[1146] Table '...character_recruit' doesn't exist`
--       —— 这批旧核心遗留表原先按「只读写不建表」登记在 verify_exempt.txt，全新安装必然踩；
--       现按用户决定**并入模块 SQL**，一条命令建全。verify_exempt.txt 里这两条的登记已移除。
-- 配套: apps/import_module_sql.sh 头部的「存量表」段说明了全部 8 张的现状。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 序位 62 GvgSys（modules/mod-zh-pvp/src/GvgSys/GvgSys.cpp）
-- --------------------------------------------------------------------------------------------------
-- [列名依据] 4 列（GvgSys.cpp:175 / :313 / :317, 以及 :184 注释里旧核心的 INSERT）:
--     SELECT `guild1`,`guild2`,`data` FROM `GuildvsGuild` WHERE `guid` = 1
--     UPDATE `GuildvsGuild` SET `guild1` = ?, `guild2` = ?[, `data` = ?] WHERE `guid` = 1
--     旧核心: INSERT INTO GuildvsGuild (guid) VALUES ('1')
-- [主键依据] 旧核心语义是"整张表只有 `guid = 1` 这一行"的单行配置表（所有语句都写 `WHERE guid = 1`）
--   ⇒ PRIMARY KEY (`guid`)。
-- ⚠️ 模块**不插这行**（GvgSys.cpp:184-188 注释: "不插的观测效果完全相同 —— 查不到行 ⇔ 三个值都是 0
--   ⇔ 那行存在但三列全是默认值 0"）⇒ 建表后表是**空的**, 功能按全 0 运行, 与旧核心等价。
--   如需与旧核心完全一致的物理状态, 可手工补一行 `INSERT IGNORE INTO GuildvsGuild (guid) VALUES (1);`
--   （不补也不影响任何可观测行为）。
CREATE TABLE IF NOT EXISTS `GuildvsGuild` (
    `guid`   INT UNSIGNED NOT NULL DEFAULT 0,
    `guild1` INT UNSIGNED NOT NULL DEFAULT 0,
    `guild2` INT UNSIGNED NOT NULL DEFAULT 0,
    `data`   INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`guid`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '旧核心存量表: mod-zh-pvp 序位 62 公会战占领方(单行 guid=1)';

-- --------------------------------------------------------------------------------------------------
-- 序位 63 CharPvpTop（modules/mod-zh-pvp/src/CharPvpTop/CharPvpTop.cpp）
-- --------------------------------------------------------------------------------------------------
-- [列名依据] **6 列**（CharPvpTop.cpp:217 / :348 / :361 / :1325 / :1331）:
--     SELECT `guid`, `toptitle`, `lasttop` FROM `_xlchar` GROUP BY `guid`
--     SELECT `top`,`toptitle`,`lasttop`,`inguildtime`,`lqguildtime` FROM `_xlchar` WHERE `guid` = ?
--     INSERT INTO `_xlchar` (`guid`) VALUES (?)
--     UPDATE `_xlchar` SET `top` = ?[, `lasttop` = ?] WHERE `guid` = ?
--   ⇒ {guid, top, toptitle, lasttop, inguildtime, lqguildtime}
--   （注意是 **6 列** —— 文档里常被简写成"名次/称号/上一届名次"的 3 列, 那是只看了第一条 SELECT。）
-- [主键依据] `INSERT INTO _xlchar (guid) VALUES (?)` 只在 `SELECT ... WHERE guid = ?` **查不到行**时
--   才执行（CharPvpTop.cpp:359-362 的 else 分支）⇒ 语义要求 `guid` 唯一, 否则重复 INSERT 会堆行
--   ⇒ PRIMARY KEY (`guid`)。
-- ★ 顺带: 因为 `guid` 是 PK, `:217` 那句 `GROUP BY guid` 在功能上是 no-op —— 与代码注释一致
--   （代码照留它是为了"取到的行集与旧核心完全相同"）。
-- [toptitle 长度] 推测 VARCHAR(64)。旧核心把它喂给 `GlobalPlayerData.topname`, 该结构随迁移一起去掉;
--   本模块**照读但不使用**（CharPvpTop.cpp:206-210）⇒ 长度不影响任何行为。
-- [跨序位共享] `inguildtime` / `lqguildtime` 两列由序位 63 的**统一装载口**读出后
--   **推**给序位 62 GvgSys（`sGvgSys->SetGuildTimes`, push 而非 pull）⇒ 序位 62 不再直接查本表。
CREATE TABLE IF NOT EXISTS `_xlchar` (
    `guid`        INT UNSIGNED NOT NULL DEFAULT 0,
    `top`         INT UNSIGNED NOT NULL DEFAULT 0,
    `toptitle`    VARCHAR(64)  NOT NULL DEFAULT '',
    `lasttop`     INT UNSIGNED NOT NULL DEFAULT 0,
    `inguildtime` INT UNSIGNED NOT NULL DEFAULT 0,
    `lqguildtime` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`guid`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '旧核心存量表: mod-zh-pvp 序位 63 比武大会名次/称号';
