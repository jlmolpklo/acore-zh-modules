-- mod-zh-chars / B4 玩家养成 —— 角色库建表 + 存量数据迁移
-- 本文件目标库: **角色库 acore_characters**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_characters < mod_zh_chars_characters.sql
--
-- ⚠️ **必须带库名**: 迁移块用 DATABASE() 判定默认库, 若连接未指定默认库, DATABASE() 返回 NULL,
--    迁移会被**静默跳过**(表能建出来, 存量数据却迁不过来)。世界库侧的对象见 mod_zh_chars_world.sql。
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   角色库表名一律以单个 `_` 开头(单概念状态表用 `_名称`, 记录型表用 `_类别_名称`),
--   列名一并中文。旧核心把玩家数据直接加在核心表 `characters` 上, 零核心改动 ⇒ 一律改为模块自管表。
--
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   本文件所有表都装着**玩家数据**, 统一只写 `CREATE TABLE IF NOT EXISTS`, **刻意不加 DROP TABLE**。
--
-- 关于迁移块的**位置**:
--   本文件的迁移全部是"从别处搬数据进来"(源是 characters 的列 / characters_talent_req 表),
--   守卫是"源存在 + 目标表为空", 因此**必须放在 CREATE TABLE 之后** ——
--   若放在建表之前, 目标表还不存在, `SELECT COUNT(*) FROM 目标表` 会直接报错。
--   (这条与"存量表改名型迁移必须放在建表之前"的规则相反, 见 CONVENTIONS.md §2.4。)
--
-- 关于旧核心留下的 characters 列:
--   `SpiritPower` / `MaxSpiritPower` / `reincarnationLv` / `signin_time` / `signin_days` 这些列是
--   旧核心加到核心表 characters 上的。新核心没有它们, 本模块也**不碰核心表** ⇒
--   只"读出来搬走", 不 DROP COLUMN。留在线上表里的后果仅仅是新核心写 characters 时不再列出这些列,
--   旧值静默保留, 无副作用。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- 序位 28 SpiritPower —— 灵力
--
-- 旧核心: Player.h:1401-1404 的 4 个字段 + characters 的 2 列(登录读、登出写)。
-- 新核心: 字段 -> 模块内 _states; 2 列 -> 本表。
-- 列名必须与 SpiritPower.cpp 的 SELECT / INSERT 一致, 不要随意改名。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_灵力` (
    `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `灵力`       INT NOT NULL DEFAULT 0 COMMENT '当前灵力(旧 characters.SpiritPower)',
    `最大灵力`   INT UNSIGNED NOT NULL DEFAULT 100 COMMENT '灵力上限(旧 characters.MaxSpiritPower)',
    PRIMARY KEY (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 28: 玩家灵力';

-- [迁移 1] characters.SpiritPower / MaxSpiritPower 两列 -> `_灵力`
-- ⚠️ 本迁移**不做任何数值修正**, 逐列照搬旧核心口径:
--    旧核心 SpiritPower::GetDBValue 会用读到的列值**覆盖**构造函数默认的 100 ⇒
--    若线上 characters.MaxSpiritPower 的列默认值不是 100(例如是 0), 迁移后这些玩家的
--    "最大灵力"就是 0, 且 SpiritPower::Update 会把灵力夹取到 0(与旧核心行为一致)。
--    导入前请先执行 `SELECT COUNT(*), MIN(MaxSpiritPower), MAX(MaxSpiritPower) FROM characters;` 确认。
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters'
                  AND COLUMN_NAME IN ('SpiritPower', 'MaxSpiritPower'));
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_灵力');
SET @dst_rows = (SELECT COUNT(*) FROM `_灵力`);
SET @sql = IF(@has_src = 2 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_灵力` (`角色GUID`, `灵力`, `最大灵力`) SELECT `guid`, `SpiritPower`, `MaxSpiritPower` FROM `characters`',
              'DO 0');
PREPARE zh_mig_spiritpower FROM @sql;
EXECUTE zh_mig_spiritpower;
DEALLOCATE PREPARE zh_mig_spiritpower;

-- ==================================================================================================
-- 序位 29 Reincarnation —— 转生
--
-- 旧核心: Player.h:1539 的 reincarnationLv + characters 的同名列。
-- 新核心: 字段 -> 模块内 _levels; 列 -> 本表。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_转生` (
    `角色GUID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `转生等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '当前转生等级(旧 characters.reincarnationLv)',
    PRIMARY KEY (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 29: 玩家转生等级';

-- [迁移 2] characters.reincarnationLv 列 -> `_转生`
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters'
                  AND COLUMN_NAME = 'reincarnationLv');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_转生');
SET @dst_rows = (SELECT COUNT(*) FROM `_转生`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_转生` (`角色GUID`, `转生等级`) SELECT `guid`, `reincarnationLv` FROM `characters`',
              'DO 0');
PREPARE zh_mig_reincarnation FROM @sql;
EXECUTE zh_mig_reincarnation;
DEALLOCATE PREPARE zh_mig_reincarnation;

-- ==================================================================================================
-- 序位 30 TalentReq —— 天赋加点记录
--
-- 旧核心: Player.h:1371 的 BuyTalentVec + 角色库表 `characters_talent_req`(guid, spellId)。
-- 新核心: 向量 -> 模块内 _bought; 旧表 -> 本表。
-- 列名必须与 TalentReq.cpp 的 SELECT / REPLACE 一致, 不要随意改名。
--
-- ⚠️ 本表**故意加了主键**(旧 characters_talent_req 无主键):
--    旧核心用的是 `REPLACE INTO`, 无主键时它退化为普通 INSERT, 会累积大量重复行
--    (旧核心登录时把它们全塞进 BuyTalentVec, 靠 std::find 去重, 玩家可感知行为不变)。
--    新表补上主键后 REPLACE 才是幂等 upsert, 迁移也用 INSERT IGNORE 自动去重。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_天赋_天赋加点记录` (
    `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `技能ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '已用需求解锁过的天赋法术 ID',
    PRIMARY KEY (`角色GUID`, `技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 30: 已解锁的天赋技能';

-- [迁移 3] 旧表 characters_talent_req -> `_天赋_天赋加点记录`
-- 旧表**刻意保留、不 DROP**(存量表里是玩家已付费解锁的记录)。
-- 旧表列序为 (guid, spellId); 用 INSERT IGNORE 让主键自动去掉旧表里的重复行。
SET @has_src = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters_talent_req');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_天赋_天赋加点记录');
SET @dst_rows = (SELECT COUNT(*) FROM `_天赋_天赋加点记录`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT IGNORE INTO `_天赋_天赋加点记录` (`角色GUID`, `技能ID`) SELECT `guid`, `spellId` FROM `characters_talent_req`',
              'DO 0');
PREPARE zh_mig_talentreq FROM @sql;
EXECUTE zh_mig_talentreq;
DEALLOCATE PREPARE zh_mig_talentreq;

-- ==================================================================================================
-- 序位 31 SignIn —— **不建表、不迁移**
--
-- 理由:
--   1) 旧核心 SignIn 整体停用(SignIn::Load() 查询体被注释、AddSC_SignIn() 函数体为空);
--   2) characters 的 signin_time / signin_days 两列**从未被写过** —— 唯一写入路径是
--      SignIn::DoAction(), 而它的两个入口调用点(旧 FunctionCollection.cpp:222 / :231)都在注释块里
--      ⇒ 这两列里只可能是列默认值, 没有需要保全的玩家数据;
--   3) 因此既不建 `_签到`, 也不写迁移块。将来启用签到(见 SignInHooks.cpp 的三步说明)时再补。
-- ==================================================================================================

-- ==================================================================================================
-- 序位 36 Talisman —— 法宝
--
-- 旧核心的三处玩家数据:
--   1) `Player.h` 的 `std::unordered_map<uint32, uint32> TalismanMap`(7 个槽位, 键 1..7);
--   2) `Player.h` 的 `uint32 TalismanValue`(本命法宝值);
--   3) 角色库**存量表** `character_talisman(guid, ID_1..ID_7)` —— 由**核心预备语句**
--      `CHAR_REP_TALISMAN`(旧 CharacterDatabase.cpp:607)写入, 是旧核心唯一一处
--      "把自定义功能塞进核心预备语句表"的地方;
--   4) `characters` 表的 1 列 `TalismanValue`(登录读, 登出 / 击杀副本 BOSS 写)。
--
-- 新核心: 两个 Player 字段 -> 模块内 `_equipped` / `_values`(按 ObjectGuid 索引, 登出 erase);
--         两张旧存储 -> 本文件的两张表。
--
-- 列名必须与 Talisman.cpp 的 SELECT / REPLACE 一致(校验脚本第 [6] 项会核对列序), 不要随意改名。
-- 两张表都只写 `CREATE TABLE IF NOT EXISTS` —— 内容全是**玩家数据**, 无法由线上 dump 复原。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_法宝_装备记录` (
    `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `位置1`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 号槽已装备的法宝物品 entry(0 = 空)',
    `位置2`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '2 号槽已装备的法宝物品 entry(0 = 空)',
    `位置3`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '3 号槽已装备的法宝物品 entry(0 = 空)',
    `位置4`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '4 号槽已装备的法宝物品 entry(0 = 空)',
    `位置5`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '5 号槽已装备的法宝物品 entry(0 = 空)',
    `位置6`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '6 号槽已装备的法宝物品 entry(0 = 空)',
    `位置7`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '7 号槽(本命槽, 固定槽)已装备的法宝物品 entry(0 = 空)',
    PRIMARY KEY (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 36: 玩家法宝装备记录(7 个槽位)';

CREATE TABLE IF NOT EXISTS `_法宝_本命值` (
    `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `本命值`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '本命法宝值(旧 characters.TalismanValue); 上限由 __通用配置 的 ST_TALISMAN(=4) 控制',
    PRIMARY KEY (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 36: 玩家本命法宝值';

-- [迁移 4] 存量表 character_talisman -> `_法宝_装备记录`
-- 旧表**刻意保留、不 DROP**(里面是玩家已装备的法宝)。
-- ⚠️ 旧表**没有主键**(旧核心靠 `REPLACE INTO` 写入, 无主键时 REPLACE 退化为普通 INSERT,
--    每次换装都会**新增一行**而不是覆盖 —— 与序位 30 的 characters_talent_req 同款缺陷)。
--    旧核心登录时 `WHERE guid = %u` 只取**第一行**(即该角色最早的那次装备记录, 见旧 Talisman.cpp 的
--    OnLogin), 于是"换过法宝的玩家, 登录后看到的是最初那套" —— 这是旧核心的既有行为。
--    本迁移用 `INSERT IGNORE` 让新表主键自动去重, 保留的正是**第一行** ⇒ 与旧核心登录时的读数一致。
-- 旧表列序为 (guid, ID_1..ID_7), 与新表列序一一对应。
SET @has_src = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'character_talisman');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_法宝_装备记录');
SET @dst_rows = (SELECT COUNT(*) FROM `_法宝_装备记录`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT IGNORE INTO `_法宝_装备记录` (`角色GUID`, `位置1`, `位置2`, `位置3`, `位置4`, `位置5`, `位置6`, `位置7`) SELECT `guid`, `ID_1`, `ID_2`, `ID_3`, `ID_4`, `ID_5`, `ID_6`, `ID_7` FROM `character_talisman`',
              'DO 0');
PREPARE zh_mig_talisman_equip FROM @sql;
EXECUTE zh_mig_talisman_equip;
DEALLOCATE PREPARE zh_mig_talisman_equip;

-- [迁移 5] characters.TalismanValue 列 -> `_法宝_本命值`
-- 列留在线上表里不 DROP(见本文件头"关于旧核心留下的 characters 列")。
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters'
                  AND COLUMN_NAME = 'TalismanValue');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_法宝_本命值');
SET @dst_rows = (SELECT COUNT(*) FROM `_法宝_本命值`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_法宝_本命值` (`角色GUID`, `本命值`) SELECT `guid`, `TalismanValue` FROM `characters`',
              'DO 0');
PREPARE zh_mig_talisman_value FROM @sql;
EXECUTE zh_mig_talisman_value;
DEALLOCATE PREPARE zh_mig_talisman_value;

-- ==================================================================================================
-- 序位 37 Recruit —— 招募(师徒 / 伙伴关系)
--
-- 本序位在**角色库 0 段迁移、0 建表**。
--
-- 唯一的角色库表是 `character_recruit`(旧核心遗留的**存量表**, 线上真实存在):
-- 旧核心有三处活代码在写它(Recruit.cpp 的 INSERT / DELETE / UPDATE timeRewardedN),
-- 重置指令 CustomCommand.cpp 还会 `TRUNCATE character_recruit`。
-- 但旧核心源码里**没有** CONFIG_ZHCN_DB 中文分支(只写英文名)⇒ 线上表名本来就是英文;
-- 且全仓(含旧核心 data/sql)搜不到它的任何 DDL ⇒ 不知道线上真实主键与列类型。
-- ⇒ 本模块**沿用英文原名、只读写不建表**, 已登记进 sql/base/verify_exempt.txt。
--    (理由与序位 32 的 `character_custom_skill` 完全同类, 见 mod-zh-chars/src/Recruit/Recruit.cpp
--     文件尾的"数据表决策"。)
--
-- 另外两张表 `__招募` / `__招募_掉落共享` 属**世界库**(旧核心用的是 WorldDatabase),
-- 已建在 mod_zh_chars_world.sql 里。
-- ==================================================================================================

-- ==================================================================================================
-- 序位 38 StatPoints —— 斗气(可分配属性点)
--
-- 旧核心的两处玩家数据:
--   1) `Player.h:1510` 的 `uint32 stat_points[MAX_STAT_POINTS_TYPE]`(13 项: 0 = 剩余点数,
--      1..12 = 已分配到各属性的点数), 构造函数置 0;
--   2) `characters` 表的 1 列 `stat_points` —— **空格分隔的 13 个数字**(末项后带一个尾随空格),
--      登录读、登出写、加点写、奖励写。
--
-- 新核心: Player 字段 -> 模块内 `_states`(按 ObjectGuid 索引, 登出 erase);
--         characters 列 -> 本文件的 `_斗气` 表。
--
-- --------------------------------------------------------------------------------------------------
-- ★ 为什么 `点数数据` 是"空格分隔的数字串"而不是 13 个数值列
-- --------------------------------------------------------------------------------------------------
--   改成列式表不是不行, 但迁移只能靠 `SUBSTRING_INDEX` 逐个切, 一旦线上某行是双空格 /
--   前导空格 / 不足 13 段, 切出来的列就会**串位** —— 而这是玩家资产, 错了没法回滚。
--   沿用旧串的好处: 迁移退化成一句 `INSERT ... SELECT guid, stat_points FROM characters`,
--   **逐字节等价、零解析**, 且可反向核对(两边 SELECT 出来比一下就知道对没对)。
--   代价只是读的时候要 split 一次 —— 旧核心本来就是这么做的, 不是新增复杂度。
--   (串长: 13 个 uint32 + 13 个空格 ≈ 最多 143 字符 ⇒ VARCHAR(255) 足够。)
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_斗气` (
    `角色GUID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `点数数据`   VARCHAR(255) NOT NULL DEFAULT '' COMMENT '空格分隔的 13 个数字(旧 characters.stat_points, 原格式照搬): 依次为 剩余点数/耐力/敏捷/力量/智力/精神/命中/暴击/攻强/甲穿/法强/法穿/急速',
    PRIMARY KEY (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 38: 玩家斗气点数';

-- [迁移 6] characters.stat_points 列 -> `_斗气`.`点数数据`
-- 列留在线上表里不 DROP(见本文件头"关于旧核心留下的 characters 列")。
-- ⚠️ 只搬非空串: 空串等价于"全 0", 让它保持"表里没有这一行"更干净;
--    旧核心的读路径在查不到行时本来就是全 0(见 StatPoints::LoadPlayerData)。
-- 用 CHAR_LENGTH 而不是 `''` 比较, 避免迁移块里出现多层引号转义。
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters'
                  AND COLUMN_NAME = 'stat_points');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_斗气');
SET @dst_rows = (SELECT COUNT(*) FROM `_斗气`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_斗气` (`角色GUID`, `点数数据`) SELECT `guid`, `stat_points` FROM `characters` WHERE `stat_points` IS NOT NULL AND CHAR_LENGTH(`stat_points`) > 0',
              'DO 0');
PREPARE zh_mig_statpoints FROM @sql;
EXECUTE zh_mig_statpoints;
DEALLOCATE PREPARE zh_mig_statpoints;

-- ==================================================================================================
-- 序位 41 VIP —— 泡点(在线时长奖励)的已领计数
--
-- 旧核心的泡点由三处拼起来: `characters.onlineRewardedCount` 列(已领次数) +
-- `Player::timeRewId`(奖励模板ID, 登录时由 Other/TimeReward.cpp 从 VIP 配置里取) +
-- `Player::Update` 里的一个计时器(Player.cpp:2222-2232)与 MainFunc 的 `MF_ABTAIN_TIME_REWARD` 菜单。
-- 三处的归属见 mod-zh-chars/features.txt 序位 41 节; 本表承接其中的**持久化**那部分。
--
-- ⚠️ 列留在线上表里不 DROP(见本文件头"关于旧核心留下的 characters 列")。
--
-- ⚠️ 关于"查不到行"的取值(迁移后**新增**角色才会遇到的路径):
--    旧核心 `DataLoader.cpp:365-375` 的写法是
--        `if (!result) player->onlineRewardedCount = 10000; else 读列值`
--    但该查询是 `SELECT onlineRewardedCount FROM characters WHERE guid = X` —— 角色必然在
--    characters 里有一行 ⇒ `!result` **在线上不可达**, 真实行为就是"读列值"(列默认 0)。
--    迁移到模块自管表后, "查不到行"变成**可达状态**(迁移之后新建的角色) ⇒
--    本模块取 **0**(即旧核心那列的默认值), 而不是照抄那个不可达的 10000:
--      - 取 0 ⇒ 与旧核心"读列默认值"等效, 泡点功能对新角色正常可用;
--      - 取 10000 ⇒ 新角色需要 10000 小时在线才领得到泡点, 等于把功能关掉。
--    ⚠️ **上线前请核对一次**: 在线上库执行
--        `SHOW COLUMNS FROM characters LIKE 'onlineRewardedCount';`
--      若 Default 不是 0, 把 VIP.cpp 里 `kDefaultOnlineRewardedCount` 与本节说明改成该值。
--      (与序位 28 `_灵力` 迁移前的 `MIN/MAX(MaxSpiritPower)` 核对同款做法。)
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_泡点` (
    `角色GUID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(characters.guid)',
    `已领泡点次数`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '已发放的泡点次数(旧 characters.onlineRewardedCount)',
    PRIMARY KEY (`角色GUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 41: 泡点(在线时长奖励)已领计数';

-- [迁移 7] characters.onlineRewardedCount 列 -> `_泡点`.`已领泡点次数`
-- 只搬 > 0 的行: 0 等价于"表里没有这一行"(见上面的说明 —— 本模块对"查不到行"取 0)。
SET @has_src = (SELECT COUNT(*) FROM information_schema.COLUMNS
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = 'characters'
                  AND COLUMN_NAME = 'onlineRewardedCount');
SET @has_dst = (SELECT COUNT(*) FROM information_schema.TABLES
                WHERE TABLE_SCHEMA = DATABASE() AND TABLE_NAME = '_泡点');
SET @dst_rows = (SELECT COUNT(*) FROM `_泡点`);
SET @sql = IF(@has_src = 1 AND @has_dst = 1 AND @dst_rows = 0,
              'INSERT INTO `_泡点` (`角色GUID`, `已领泡点次数`) SELECT `guid`, `onlineRewardedCount` FROM `characters` WHERE `onlineRewardedCount` > 0',
              'DO 0');
PREPARE zh_mig_timerew FROM @sql;
EXECUTE zh_mig_timerew;
DEALLOCATE PREPARE zh_mig_timerew;

-- ==================================================================================================
-- ★★ 旧核心遗留「存量表」段（3 张）—— 与上文模块自管表**命名约定不同**，务必先读这段
-- ==================================================================================================
-- 本段 3 张表**故意保持英文表名 + 英文列名**，与本模块上文「角色库表名一律以单个 `_` 开头、
-- 列名一并中文」的约定**相反** —— 这是 CONVENTIONS.md 铁律 8 的例外段（§4.7「全英文名 + 无 DDL」类）：
--   · 旧核心对这些表的读写**不分** `CONFIG_ZHCN_DB` 中英分支（源码里直写英文表名）；
--   · 全仓（含旧核心 `data/sql` 与 3.3 MB commit 转储）**搜不到它们的任何 DDL**；
--   ⇒ 硬改中文名会建出一张空表、线上数据读不到**且不报错**（CONVENTIONS §4 的「猜表名」坑）。
--
-- ⚠️⚠️ 本段的 DDL **不是权威结构** ⚠️⚠️
--   · **列名 = 100% 由模块代码的 SQL 语句反推**（每条 `文件:行号` 证据写在对应表上方）；
--   · **类型 = 由 C++ 侧类型强推**（`uint32` -> INT UNSIGNED / `Get<bool>()` -> TINYINT(1) /
--     `Get<std::string>()` -> VARCHAR）；
--   · **主键 / 索引 = 推测**，但凡是 `REPLACE INTO` 的表**必须有唯一键**，否则 REPLACE 会退化成
--     INSERT 并**静默堆重复行**（详见每张表的 [主键依据]）。
--   ⇒ **线上环境请优先从旧核心库 dump 这 3 张表**；本段的 DDL 只在拿不到 dump 时用于**全新安装**。
--     两边差异只可能在「类型宽度 / 主键 / 索引」上 —— **列名不会错**。
--     线上已存在这些表时，`CREATE TABLE IF NOT EXISTS` 是**空操作**，不会碰已有数据。
--
-- 起因: 2026-09-21 序位 37 功能测试时开服即报
--       `[1146] Table 'acore_characters.character_recruit' doesn't exist` ——
--       迁移时这 3 张表按当时的决策「只读写不建表」（登记在 verify_exempt.txt），
--       全新安装必然踩；现按用户决定**并入模块 SQL**，一条命令建全。
--       对应地，verify_exempt.txt 里这 3 条的登记已移除（表已由本文件建出）。
-- 配套: apps/import_module_sql.sh 头部的「存量表」段说明了全部 8 张的现状。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 序位 37 Recruit（modules/mod-zh-chars/src/Recruit/Recruit.cpp）
-- --------------------------------------------------------------------------------------------------
-- [列名依据] 8 列, 由下列 4 条语句的列名并集得出（Recruit.cpp:99-116 / :429 / :439 / :907-917）:
--     SELECT `recruiterGUID`,`friendGUID`,`friendPlayedTime`,`timeRewarded1`,`timeRewarded2`,`timeRewarded3`
--     INSERT INTO ... (`recruiter`,`friend`,`recruiterGUID`,`friendGUID`,`friendPlayedTime`)
--     DELETE FROM ... WHERE `recruiterGUID` = ? AND `friendGUID` = ?
--     UPDATE ... SET `timeRewarded1|2|3` = 1 WHERE `friendGUID` = ?
--   ⇒ {recruiter, friend, recruiterGUID, friendGUID, friendPlayedTime, timeRewarded1, timeRewarded2, timeRewarded3}
-- [主键依据] ★★ **刻意不建主键 / 唯一键**。
--   代码注释明确写着"保留旧行为: **不做幂等**"（Recruit.cpp:426-428）⇒ 同一对
--   (recruiterGUID, friendGUID) 在旧核心**允许重复行**。
--   若加了 UNIQUE, 第二次招募会**报错**而不是新增一行 —— 那是**行为改变**, 不是修 bug。
--   这里只加**非唯一** KEY 供 DELETE / UPDATE 的 WHERE 走索引（不影响任何语义）。
-- [名称列长度] `recruiter` / `friend` 是角色名, AC 的角色名上限为 12（`characters.name` 即 VARCHAR(12)）;
--   且这两列在本模块**只写不读**（SELECT 里没有它们）⇒ 长度不影响读取。
CREATE TABLE IF NOT EXISTS `character_recruit` (
    `recruiter`        VARCHAR(12)  NOT NULL DEFAULT '',
    `friend`           VARCHAR(12)  NOT NULL DEFAULT '',
    `recruiterGUID`    INT UNSIGNED NOT NULL DEFAULT 0,
    `friendGUID`       INT UNSIGNED NOT NULL DEFAULT 0,
    `friendPlayedTime` INT UNSIGNED NOT NULL DEFAULT 0,
    `timeRewarded1`    TINYINT(1)   NOT NULL DEFAULT 0,
    `timeRewarded2`    TINYINT(1)   NOT NULL DEFAULT 0,
    `timeRewarded3`    TINYINT(1)   NOT NULL DEFAULT 0,
    KEY `idx_friendGUID` (`friendGUID`),
    KEY `idx_recruiterGUID` (`recruiterGUID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '旧核心存量表: mod-zh-chars 序位 37 招募关系';

-- --------------------------------------------------------------------------------------------------
-- 序位 32 Skill（modules/mod-zh-chars/src/Skill/Skill.cpp）
-- --------------------------------------------------------------------------------------------------
-- [列名依据] 2 列（Skill.cpp:185 / :222 / :253）:
--     REPLACE INTO character_custom_skill (guid, skill) VALUES (?, ?)
--     DELETE FROM character_custom_skill WHERE guid = ? AND skill = ?
--     SELECT skill FROM character_custom_skill WHERE guid = ?
-- [主键依据] `REPLACE INTO (guid, skill)` + `DELETE ... WHERE guid AND skill`
--   ⇒ 复合唯一键 (`guid`, `skill`) 是唯一自洽解。
-- ⚠️ 序位 32 Skill 目前是**半停用态**（`Load()` 被注释掉, 见 SkillHooks.cpp:37 附近）⇒ 这张表
--   只在**玩家登录**时被 `CharLoadSkill()` 查询, 不参与开服装载。但表不存在会在每次登录刷 [1146]。
CREATE TABLE IF NOT EXISTS `character_custom_skill` (
    `guid`  INT UNSIGNED NOT NULL DEFAULT 0,
    `skill` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`guid`, `skill`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '旧核心存量表: mod-zh-chars 序位 32 已学商业技能';

-- --------------------------------------------------------------------------------------------------
-- 序位 40 Rank（modules/mod-zh-chars/src/Rank/Rank.cpp）—— 角色库侧
-- --------------------------------------------------------------------------------------------------
-- [列名依据] 3 列（Rank.cpp:268 / :294）:
--     REPLACE INTO `character_rank` (`guid`, `level`, `value`) VALUES (?, ?, ?)
--     SELECT `level`, `value` FROM `character_rank` WHERE `guid` = ?
-- [主键依据] `REPLACE INTO` **要求唯一键**, 否则每次登出都会堆一行;
--   `guid` 是唯一候选 ⇒ PRIMARY KEY (`guid`)。**推测, 但语义上必须**。
-- [类型依据] `level` / `value` 均由 `Get<uint32>()` 读出 ⇒ INT UNSIGNED。
-- ⚠️ 本表只在**登录 / 登出**时读写（`Rank::Load()` 只查世界库 `__自定义等级`）⇒ 不参与开服装载。
--   登录库侧的姊妹表 `account_rank` 见 mod_zh_chars_auth.sql。
CREATE TABLE IF NOT EXISTS `character_rank` (
    `guid`  INT UNSIGNED NOT NULL DEFAULT 0,
    `level` INT UNSIGNED NOT NULL DEFAULT 0,
    `value` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`guid`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '旧核心存量表: mod-zh-chars 序位 40 角色修炼进度';
