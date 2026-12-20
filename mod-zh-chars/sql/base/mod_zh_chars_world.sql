-- mod-zh-chars / B4 玩家养成 —— 世界库建表
-- 本文件目标库: **世界库 acore_world**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_world < mod_zh_chars_world.sql
-- (角色库侧的对象见 mod_zh_chars_characters.sql)
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   世界库表 `_类别_名称`(框架级 `__名称`), 列名一并中文 —— 旧核心 CONFIG_ZHCN_DB 的
--   中文分支就是线上库真实表名/列名, 只读英文名会直接 `Unknown column`。
--
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   本文件的表全部是**存量线上表**(内容由运营手工配置 / mysqldump 导入)
--   ⇒ 一律只写 `CREATE TABLE IF NOT EXISTS`, **刻意不加 DROP TABLE**。
--   线上表已存在时 CREATE IF NOT EXISTS 是空操作, 因此列类型即使与线上有细微出入也不会被覆盖。
--
-- 关于表名:
--   序位 29 / 30 的两张表在旧核心有 CONFIG_ZHCN_DB **中文分支**, 线上真实表名就是中文那个, 直接沿用;
--   序位 33 的两张表在旧核心源码里**没有双分支**(直接写英文表名) ⇒ 英文名就是线上真实表名,
--   沿用英文名、零迁移, 见该节注释;
--   序位 34 的三张表旧核心直接写**中文表名 + 中文列名**(同样没有双分支) ⇒ 中文名就是线上真实表名。
--   序位 35 的三张表与序位 34 同理(旧核心直接写中文, 无双分支), 且其中 `魂玉页面购买需求激活表`
--   是**与序位 34 共用的同一张表**, 本序位不重复建。
--
-- 关于迁移块:
--   本文件 **0 段迁移** —— 所有表都是"沿用线上真实表名", 不存在"英文名 -> 中文名"的搬迁。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- 序位 29 Reincarnation —— 转生
-- 旧核心双分支: 中文 `__转生`(转生等级,需求模板ID,奖励模板ID,菜单文本) / 英文 `_reincarnation`。
-- 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是 `__转生`, 直接沿用。
-- 旧核心从未提供 DDL(全靠运维手工维护), 下面的结构按 Reincarnation.cpp 的 SELECT 列序还原。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__转生` (
    `转生等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '转生等级(与角色当前转生等级匹配)',
    `需求模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级到该等级需要的 `_模板_需求` 模板 ID',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级到该等级发放的 `_模板_奖励` 模板 ID',
    `菜单文本`     VARCHAR(255) NOT NULL DEFAULT '' COMMENT 'gossip 菜单条目文本',
    PRIMARY KEY (`转生等级`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 29: 转生配置';

-- ==================================================================================================
-- 序位 30 TalentReq —— 天赋加点需求
-- 旧核心双分支: 中文 `_技能_天赋加点需求`(天赋技能ID,需求模板ID) / 英文 `_talent_req`。
-- 线上库真实表名是中文那个, 直接沿用。
-- ⚠️ `_技能_` 这个类别前缀本属 B3 的 SpellMod 域, 但线上真实表名如此, **不要"顺手"改名**,
--    否则线上配置直接读不到(静默失效)。
-- 英文分支的 DDL 里还有一列 `comment VARCHAR(128)`(旧 TalentReq.h 顶部注释),
-- 但中文分支的 SELECT 只取两列 ⇒ 本表按两列建; 线上表已存在时本语句是空操作, 不受影响。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_技能_天赋加点需求` (
    `天赋技能ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '天赋对应的法术 ID(talent.RankID[rank])',
    `需求模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '学习该天赋需要的 `_模板_需求` 模板 ID',
    PRIMARY KEY (`天赋技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 30: 天赋加点需求';

-- ==================================================================================================
-- 序位 31 SignIn —— **不建表**
--
-- 理由(与 B3 对 `_spellmod_aura_on_spell` 的处理一致):
--   1) 旧核心 SignIn 整体停用: SignIn::Load() 的查询体被整段注释, AddSC_SignIn() 的函数体也是空的;
--   2) 唯一可能写"签到奖励配置"的表在旧核心只有英文名 `_signin`, **没有 CONFIG_ZHCN_DB 中文分支**
--      ⇒ 无法确认线上库是否存在该表, 也就不能凭空发明一个中文名(参见 CONVENTIONS.md §4 的
--        "猜表名"坑: 名字猜错 = 建出一张线上读不到的空表, 且不报错);
--   3) 将来若要启用签到, 再按当时的线上表名补建 + 补迁移块。
-- ==================================================================================================

-- ==================================================================================================
-- 序位 33 Rune(UI) —— 符文界面
--
-- ⚠️ 这两张表**刻意沿用英文表名**(与上文的中文命名约定不同), 理由:
--   旧 Rune.cpp:12 / :30 直接写 `FROM _ui_rune` / `FROM _ui_rune_category`, 源码里
--   **没有 CONFIG_ZHCN_DB 双分支**(不像 `__转生` / `_技能_天赋加点需求` 那样有中文对应名)
--   ⇒ 英文名就是线上真实表名。改名会引入"必须搬迁运营配置"的运维成本, 且一旦漏导,
--   Rune::Load() 查不到数据会让客户端符文界面**静默空白**(不报错、日志也没有 ERROR)。
--   ⇒ 本模块只补一份 `CREATE TABLE IF NOT EXISTS` 保证表存在, **零迁移**。
--
-- 旧核心从未提供 DDL(全靠运维手工维护), 下面的结构按 Rune.cpp 的 SELECT 列序还原。
-- 主键取 `(page, id, classIndex)`: 同一 page+id 允许存在两行 —— 一行 classIndex=0(全职业通用),
-- 一行 classIndex=<职业>(该职业专属), 这与 Rune::Update 里"第二轮覆盖第一轮"的取值顺序一致。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_ui_rune` (
    `page`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '符文页(对应 `_ui_rune_category`.`page`)',
    `id`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '页内序号',
    `spellid`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买后学会的法术 ID',
    `reqId`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买需要的 `_模板_需求` 模板 ID',
    `classIndex` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '职业掩码: 0 = 全职业通用, 其余为该职业专属',
    PRIMARY KEY (`page`, `id`, `classIndex`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 33: 符文配置';

CREATE TABLE IF NOT EXISTS `_ui_rune_category` (
    `page`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '符文页编号',
    `title` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '分类标题',
    `tip`   VARCHAR(512) NOT NULL DEFAULT '' COMMENT '分类提示文本',
    `icon`  VARCHAR(255) NOT NULL DEFAULT '' COMMENT '分类图标(客户端资源名)',
    PRIMARY KEY (`page`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 33: 符文分类';

-- ==================================================================================================
-- 序位 34 SoulStone —— 魂玉(固定激活版)
--
-- 三张表**全部沿用中文表名 + 中文列名 = 线上真实表名, 零迁移、不 DROP**:
--   旧 SoulStone.cpp 的 4 条 SELECT 与 7 条 REPLACE 直接写中文表名与中文列名, 源码里
--   **没有 CONFIG_ZHCN_DB 双分支**(线上跑在 CONFIG_ZHCN_DB = true 下), 且仓库里搜不到
--   这三张表的任何 DDL/INSERT ⇒ 纯线上运维手工维护的存量表。
--
-- ⚠️ `玩家魂玉记录表` 存的是**玩家数据**, 却住在**世界库**里 —— 旧核心用的是
--    WorldDatabase(不是 CharacterDatabase)。这是旧核心的设计选择: 不要"顺手"挪到角色库,
--    挪了就要写跨库搬迁块, 而且与线上现状不符。
--
-- 旧核心从未提供 DDL, 下面的结构按 SoulStone::Load() 的 SELECT 列序还原
-- (apps/verify_module.py 第 [6] 项会双向核对"C++ SELECT 列序 <-> 建表列序", 不要随意调序)。
--
-- `__通用配置`(Load 里 `WHERE ID = 100` 读 `参数`)是 mod-zh-base 建的**框架级**表,
-- 本模块不建, 已在 sql/base/verify_exempt.txt 登记。
-- ==================================================================================================

-- 每页一行: 6 个插槽 + 第 9 列 `是否激活页面属性`。
-- 注意**没有**"插槽7物品ID"这一列: 旧代码里 `td.itemid7` 读的就是第 9 列
-- `是否激活页面属性` —— 该页被激活时它写入"激活给予BUFF的物品ID", 未激活时为 0,
-- IsActi() / SetActiId() / GetPageActi() 全部围绕这一列工作。
CREATE TABLE IF NOT EXISTS `玩家魂玉记录表` (
    `玩家GUID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(注意: 存的是角色 GUID 而不是账号)',
    `页面`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '页号(从 1 开始)',
    `插槽1物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 1 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽2物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 2 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽3物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 3 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽4物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 4 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽5物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 5 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽6物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 6 已镶嵌的魂玉物品 ID(0 = 空)',
    `是否激活页面属性`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '激活本页后写入"激活给予BUFF的物品ID"(0 = 未激活)',
    PRIMARY KEY (`玩家GUID`, `页面`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 34: 玩家魂玉记录';

-- 每页一行的购买需求(物品/金币/军衔/转生/斗气值)与激活奖励物品。
-- 说明: `VIP` / `军衔` / `转生` / `斗气值` 这 4 列虽然被 SELECT 读进来了, 但旧核心的
-- IsBuyPageReq() **只校验了 5 组物品 + 金币**, 这 4 列从未参与判定 —— 如实照抄(见 features.txt)。
CREATE TABLE IF NOT EXISTS `魂玉页面购买需求激活表` (
    `页面`                     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '页号',
    `需求物品1`                INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买本页需要的物品 1(0 = 不需要)',
    `数量1`                    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 1 的数量',
    `需求物品2`                INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买本页需要的物品 2(0 = 不需要)',
    `数量2`                    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 2 的数量',
    `需求物品3`                INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买本页需要的物品 3(0 = 不需要)',
    `数量3`                    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 3 的数量',
    `需求物品4`                INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买本页需要的物品 4(0 = 不需要)',
    `数量4`                    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 4 的数量',
    `需求物品5`                INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买本页需要的物品 5(0 = 不需要)',
    `数量5`                    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 5 的数量',
    `VIP`                      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要 VIP 等级(旧核心读入但未参与判定)',
    `军衔`                     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要军衔(旧核心读入但未参与判定)',
    `转生`                     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要转生等级(旧核心读入但未参与判定)',
    `斗气值`                   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要斗气值(旧核心读入但未参与判定)',
    `金币`                     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要金币(单位: 金; 代码里 × GOLD 换成铜币)',
    `激活给予BUFF的物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '激活本页时按该物品模板的法术位给予 BUFF',
    PRIMARY KEY (`页面`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 34: 魂玉页面购买需求与激活奖励';

-- 物品 -> (类型, 页数) 映射。
-- `物品类型ID` 用于"同一页内每种类型只能镶嵌一个"的互斥判定; `页数` = 0 表示任意页可用。
CREATE TABLE IF NOT EXISTS `魂玉类型表` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '魂玉物品 ID',
    `物品类型ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '类型 ID(同页内同类型互斥)',
    `页数`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '限定页号(0 = 任意页可用)',
    PRIMARY KEY (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 34: 魂玉物品类型与限定页';

-- ==================================================================================================
-- 序位 35 SoulStoneEx —— 魂玉扩展(组合激活版)
--
-- 与序位 34 是**同一套协议的基础版 / 扩展版**: 共用 gossip sender(107000 / 108000)、
-- 共用 `魂玉页面购买需求激活表`(本序位**不重复建**), 但各有独立的玩家数据表与 map。
--
-- 三张表**全部沿用中文表名 + 中文列名 = 线上真实表名, 零迁移、不 DROP**:
--   旧 SoulStoneEx.cpp 的 5 条 SELECT 与 6 条 REPLACE 直接写中文表名与中文列名, 源码里
--   **没有 CONFIG_ZHCN_DB 双分支**, 且仓库里搜不到这三张表的任何 DDL/INSERT
--   ⇒ 纯线上运维手工维护的存量表。
--
-- ⚠️ `玩家魂玉扩展记录表` 存的是**玩家数据**, 却住在**世界库**里 —— 与序位 34 的
--    `玩家魂玉记录表` 同一个道理(旧核心用的是 WorldDatabase)。不要"顺手"挪到角色库。
--
-- 旧核心从未提供 DDL, 下面的结构按 SoulStoneEx::Load() 的 SELECT 列序还原
-- (apps/verify_module.py 第 [6] 项会双向核对"C++ SELECT 列序 <-> 建表列序", 不要随意调序)。
--
-- `__通用配置`(Load 里 `WHERE ID = 101` 读 `参数`, 与序位 34 的 ID = 100 是**不同行**)是
-- mod-zh-base 建的**框架级**表, 本模块不建, 已在 sql/base/verify_exempt.txt 登记。
-- ==================================================================================================

-- 每页一行: 6 个插槽 + 第 9 列 `是否激活页面属性`(与序位 34 的 `玩家魂玉记录表` 结构同形)。
-- 注意**没有**"插槽7物品ID"这一列: 旧代码里 `td.itemid7` 读的就是第 9 列
-- `是否激活页面属性` —— 该页被组合激活时写入"激活物品ID", 未激活时为 0,
-- IsActi() / SetActiId() / GetExActiId() 全部围绕这一列工作。
CREATE TABLE IF NOT EXISTS `玩家魂玉扩展记录表` (
    `玩家GUID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '角色 GUID(注意: 存的是角色 GUID 而不是账号)',
    `页面`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '页号(从 1 开始)',
    `插槽1物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 1 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽2物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 2 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽3物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 3 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽4物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 4 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽5物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 5 已镶嵌的魂玉物品 ID(0 = 空)',
    `插槽6物品ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '插槽 6 已镶嵌的魂玉物品 ID(0 = 空)',
    `是否激活页面属性`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '组合激活后写入"激活物品ID"(0 = 未激活)',
    PRIMARY KEY (`玩家GUID`, `页面`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 35: 玩家魂玉扩展记录';

-- 物品 -> (类型, 页数) 映射(扩展版专用)。
-- 与序位 34 的 `魂玉类型表` 是**两张独立的表**: 基础版只认自己那张, 扩展版只认这张。
-- 同一个物品 ID 要在两边都能镶嵌, 就得在两张表里各配一行 —— 这是旧核心的现状, 照抄。
CREATE TABLE IF NOT EXISTS `魂玉扩展类型表` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '魂玉物品 ID',
    `物品类型ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '类型 ID(同页内同类型互斥)',
    `页数`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '限定页号(0 = 任意页可用)',
    PRIMARY KEY (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 35: 魂玉扩展物品类型与限定页';

-- 组合配方: 某页的 6 个插槽"逐位相等"时, 给出 `激活物品ID`(按该物品模板的法术位给予 BUFF)。
-- ⚠️ 同一页**允许配多行**(多套配方) —— 旧核心用的是 `std::multimap<uint32, SoulStoneExDate>`,
--    GetExActiId() 会遍历所有行、命中即返回。因此**不能**只把 `页面` 当主键。
--    这里用"页面 + 6 个插槽物品"做联合主键: 语义上恰好是"同一页的同一套配方不重复",
--    既允许同页多配方, 又保证 REPLACE/去重语义明确。
--    (线上表已存在时本语句是空操作, 线上真实主键不会被覆盖。)
CREATE TABLE IF NOT EXISTS `魂玉组合配置表` (
    `页面`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '页号',
    `插槽1物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配方要求的插槽 1 物品 ID',
    `插槽2物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配方要求的插槽 2 物品 ID',
    `插槽3物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配方要求的插槽 3 物品 ID',
    `插槽4物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配方要求的插槽 4 物品 ID',
    `插槽5物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配方要求的插槽 5 物品 ID',
    `插槽6物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配方要求的插槽 6 物品 ID',
    `激活物品ID`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '配方齐备时给予 BUFF 的物品 ID',
    PRIMARY KEY (`页面`, `插槽1物品ID`, `插槽2物品ID`, `插槽3物品ID`,
                 `插槽4物品ID`, `插槽5物品ID`, `插槽6物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 35: 魂玉组合配方';

-- ==================================================================================================
-- 序位 36 Talisman —— 法宝(配置表)
--
-- 旧核心 Talisman::Load() 是双分支:
--     英文分支 `SELECT entry,groupid FROM _talisman`
--     中文分支 `SELECT 法宝物品ID,分组ID FROM __法宝`(走 CONFIG_ZHCN_DB)
-- 线上跑在中文分支下 ⇒ `__法宝` 就是**线上真实表名**, 本模块沿用、**零迁移**、不改名。
-- 英文表 `_talisman` 不迁移(线上未使用, 见 Talisman.cpp 的 Load 注释)。
--
-- 内容 = 运营手工配置的"哪些物品算法宝、各属哪个互斥分组", **无法由 dump 复原** ⇒
-- 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE(线上表已存在时本语句是空操作)。
--
-- ⚠️ 列名必须与 Talisman.cpp 的 SELECT 一致(校验脚本第 [6] 项会核对):
--     `SELECT `法宝物品ID`, `分组ID` FROM `__法宝``
--    语义: `分组ID == 0` ⇒ 本命法宝(只能装在 7 号槽, 且不参与同组互斥);
--          `分组ID != 0` ⇒ 互斥分组编号, 同一分组内只允许装备一个(见 EquipTalisman)。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__法宝` (
    `法宝物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '法宝的物品 entry(item_template.entry)',
    `分组ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0 = 本命法宝(仅限 7 号槽, 不参与互斥); 非 0 = 互斥分组编号',
    PRIMARY KEY (`法宝物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 36: 法宝物品与互斥分组(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 37 Recruit —— 招募(师徒 / 伙伴关系)(配置表)
--
-- 旧核心 `Recruit::Load()` 的这三段查询是**双分支**:
--     英文分支 `... FROM _recruit`            / `... FROM _recruit_lootshare`
--     中文分支 `... FROM __招募`              / `... FROM __招募_掉落共享`(走 CONFIG_ZHCN_DB)
-- 线上跑在中文分支下 ⇒ `__招募` / `__招募_掉落共享` 就是**线上真实表名**,
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。
-- 英文表 `_recruit` / `_recruit_lootshare` 不迁移(线上未使用, 与序位 29/36 的处理一致)。
--
-- 内容 = 运营手工配置(需求模板 / 奖励模板 / 数量上限 / 时间档位 / 概率),
-- **无法由线上 dump 复原** ⇒ 只写 `CREATE TABLE IF NOT EXISTS`, 不加 DROP TABLE
-- (线上表已存在时本语句是空操作)。
--
-- ⚠️ 列名与列序必须与 Recruit.cpp 的 SELECT 逐字一致(apps/verify_module.py 第 [6] 项双向核对):
--     `SELECT 招募需求模板ID, 招募者奖励模板ID, ... FROM __招募`
--     `SELECT 物品ID, 共享数量上限, 共享几率, ... FROM __招募_掉落共享`
--    旧核心的 SELECT 没有反引号, 这里建表时加上(表名/列名本身一字未改)。
--
-- ⚠️ 不猜主键: 旧核心从未提供这两张表的任何 DDL, 且它们都是"运营手工维护的少量配置行"
--    (旧 `Load()` 读回来的 `RecruitOrDissVec` 只取第 0 行使用, 见 Recruit.cpp 的
--    `GetRecReqId()` 等 14 个读取器)。凭空指定主键等于发明约束, 故**不设 PRIMARY KEY**;
--    线上表已存在, 本语句对线上是空操作, 真实约束不受影响。
-- ==================================================================================================

-- 招募 / 解除招募的总配置(旧核心实际只使用第 0 行)。
CREATE TABLE IF NOT EXISTS `__招募` (
    `招募需求模板ID`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '招募一个伙伴时向招募者收取的需求模板 ID(mod-zh-framework Requirement)',
    `招募者奖励模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '招募成功时发给招募者的奖励模板 ID(Reward)',
    `被招募者奖励模板ID`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '招募成功时发给被招募者的奖励模板 ID',
    `招募者解除招募需求模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '招募者主动解除关系时的需求模板 ID',
    `被招募者解除招募需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被招募者主动解除关系时的需求模板 ID(菜单里显示为"移除 / 招募关系")',
    `招募数量上限`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单个招募者最多可招募的伙伴数量',
    `是否允许跨阵营招募`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0 = 仅同阵营(GetTeamId 相等); 非 0 = 允许跨阵营',
    `被招募者立即提升等级`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '招募成功时把被招募者直接提升到的等级(0 = 不提升)',
    `招募者获取奖励累计时间1`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '第 1 档: 伙伴累计在线时长达到该秒数后补发(单位: 秒)',
    `招募者获取奖励模板ID1`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '第 1 档补发的奖励模板 ID',
    `招募者获取奖励累计时间2`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '第 2 档累计在线时长(秒)',
    `招募者获取奖励模板ID2`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '第 2 档补发的奖励模板 ID',
    `招募者获取奖励累计时间3`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '第 3 档累计在线时长(秒)',
    `招募者获取奖励模板ID3`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '第 3 档补发的奖励模板 ID'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 37: 招募/解除招募配置(旧核心中文分支表名, 零迁移)';

-- 掉落共享配置: 按"伪条目 ID"逐行配置。
-- ⚠️ `物品ID` 这一列**不是真的物品 ID**, 而是旧核心用的**伪条目**:
--        0 = 金币(RecruitMoneyReward)   1 = 荣誉(RecruitHonorReward)
--        2 = 经验(RecruitXPReward)       其余 = 真实物品 entry(RecruitItemReward)
--    判据: 旧 `Recruit.cpp` 的 GetItemCount(entry, ...) 分别被传 0 / 1 / 2 与真实 entry。
--    ⚠️ 其中 `物品ID = 1`(荣誉共享)在本模块**没有调用点** —— 新核心没有任何钩子能拿到
--       "本次获得的荣誉值", 已登记为 [已知差异 B](见 Recruit.h 文件头与 features.txt 序位 37 节)。
--       该行配置保留、但本序位不生效。
CREATE TABLE IF NOT EXISTS `__招募_掉落共享` (
    `物品ID`                     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '伪条目: 0=金币 1=荣誉 2=经验, 其余=真实物品 entry',
    `共享数量上限`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单次共享给招募者的数量上限',
    `共享几率`                   FLOAT NOT NULL DEFAULT 0 COMMENT '触发共享的百分数(旧核心判据: frand(0,100) <= 该值)',
    `被招募者同时获取奖励几率`   FLOAT NOT NULL DEFAULT 0 COMMENT '额外给被招募者一份的百分数',
    `被招募者同时获取奖励物品上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '额外给被招募者那一份的数量上限'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 37: 招募掉落共享配置(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 38 StatPoints —— 斗气(可分配属性点)
--
-- 旧核心 `StatPoints::Load()` 是双分支:
--     中文分支 `SELECT 每点增加耐力,... FROM __斗气`  (走 CONFIG_ZHCN_DB)
--     英文分支 `SELECT muil_stamina,... FROM _stat_points`
-- 线上跑在中文分支下 ⇒ `__斗气` 就是**线上真实表名**(CONVENTIONS.md §4.5 第 265 行:
-- `__斗气` | `_stat_points` | `StatPoints/StatPoints.cpp:13`), 本模块沿用中文表名 + 中文列名、
-- **零迁移**、不改名、不 DROP。英文表 `_stat_points` 不迁移(线上未使用, 与序位 29/36/37 同)。
--
-- ⚠️ 列名与列序必须与 StatPoints.cpp 的 SELECT **逐字一致**(apps/verify_module.py 第 [6] 项
--    双向核对)。12 个列按 `StatPointsTypes` 的 1..12 顺序排列 —— 旧 `Load()` 是
--    `stat_muil[i] = fields[i - 1]`, 列一动位置, 所有玩家的斗气属性就会整体串位。
--    顺序: 耐力 / 敏捷 / 力量 / 智力 / 精神 / 命中 / 爆击 / 攻强 / 甲穿 / 法强 / 法穿 / 急速。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL, 且它是"运营手工维护的少量配置行"
--    (旧 `Load()` 只 `Fetch()` 一行、不循环)。凭空指定主键等于发明约束 ⇒ **不设 PRIMARY KEY**;
--    线上表已存在时本语句是空操作, 真实约束不受影响(与序位 37 的处理一致)。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__斗气` (
    `每点增加耐力`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的耐力(SPT_STMAMINA 的倍率)',
    `每点增加敏捷`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的敏捷(SPT_AGILITY 的倍率)',
    `每点增加力量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的力量(SPT_STRENGTH 的倍率)',
    `每点增加智力`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的智力(SPT_INTELLECT 的倍率)',
    `每点增加精神`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的精神(SPT_SPIRIT 的倍率)',
    `每点增加命中等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的命中等级(SPT_HIT 的倍率)',
    `每点增加爆击等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的暴击等级(SPT_CRIT 的倍率)',
    `每点增加攻击强度` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的攻击强度(SPT_AP 的倍率)',
    `每点增加护甲穿透` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的护甲穿透(SPT_APE 的倍率)',
    `每点增加法术强度` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的法术强度(SPT_SP 的倍率)',
    `每点增加法术穿透` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的法术穿透(SPT_SPE 的倍率)',
    `每点增加急速等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每点斗气增加的急速等级(SPT_HASTE 的倍率)'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 38: 斗气属性倍率配置(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 39 HonorRank —— 军衔
--
-- 旧核心 `HonorRank::Load()` 是双分支:
--     中文分支 `SELECT 军衔ID,升级需求模板ID,... FROM __军衔`   (走 CONFIG_ZHCN_DB)
--     英文分支 `SELECT title,reqId,rewId,... FROM _hr`
-- 线上跑在中文分支下 ⇒ `__军衔` 就是**线上真实表名**, 本模块沿用中文表名 + 中文列名、
-- **零迁移**、不改名、不 DROP。英文表 `_hr` 不迁移(线上未使用)。
--
-- ⚠️ 列名与列序必须与 HonorRank.cpp 的 SELECT **逐字一致**(apps/verify_module.py 第 [6] 项
--    双向核对)。旧 `Load()` 是 `fields[0..8]` 按位置取, 列一动位置, 所有军衔的需求/奖励/
--    各项加成就会整体串位。
--    顺序: 军衔ID / 升级需求模板ID / 升级后奖励模板ID / 掉落倍率 /
--          物品升级模式0 / 模式1 / 物品强化 / 符印强化 / 移除宝石。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL(运营手工维护的配置表)。按 CONVENTIONS.md
--    §2.5, 多行表用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
--
-- ⚠️ `掉落倍率` 用 FLOAT 而不是 INT: 旧 `Load()` 第 4 列是 `fields[3].GetFloat()`
--    (读进 uint32 成员, 小数会被截断)。整数字面量写进 FLOAT 列值不变,
--    但万一线上真配了 1.5 这类值, INT 列会被 MySQL 四舍五入成 2 ⇒ 掉率直接翻倍。
--    用 FLOAT 至少不放大这个误差。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__军衔` (
    `军衔ID`                    INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '军衔 ID(联盟 1-14 / 部落 15-28, 与 CharTitles 的 bit_index 同值)',
    `升级需求模板ID`            INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '升到该军衔需要满足的需求模板 ID(_模板_需求)',
    `升级后奖励模板ID`          INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '升到该军衔后发放的奖励模板 ID(_模板_奖励)',
    `掉落倍率`                  FLOAT           NOT NULL DEFAULT 0 COMMENT '该军衔的掉落倍率(乘数, 0 或未配 = 1.0)',
    `物品升级模式0增加成功百分比` INT UNSIGNED   NOT NULL DEFAULT 0 COMMENT '物品升级模式0 增加的成功率百分点',
    `物品升级模式1增加成功百分比` INT UNSIGNED   NOT NULL DEFAULT 0 COMMENT '物品升级模式1 增加的成功率百分点',
    `物品强化增加成功百分比`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '物品强化 增加的成功率百分点',
    `符印强化增加成功百分比`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '符印强化 增加的成功率百分点',
    `移除宝石增加成功百分比`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '移除宝石 增加的成功率百分点',
    KEY `军衔ID` (`军衔ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 39: 军衔升级需求/奖励与各项加成(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 40 Rank —— 自定义等级(修炼系统)
--
-- 旧核心 `Rank::Load()` 是双分支:
--     中文分支 `SELECT 等级,升级需达到的值,名称,菜单文本,升级奖励模板ID,玩家名字前缀 FROM __自定义等级`
--     英文分支 `SELECT level,meetValue,name,gossipText,rewId,prefix FROM _rank`
-- 线上跑在中文分支下 ⇒ `__自定义等级` 就是**线上真实表名**, 本模块沿用中文表名 + 中文列名、
-- **零迁移**、不改名、不 DROP。英文表 `_rank` 不迁移(线上未使用, 与序位 29/36/37/38/39 同)。
--
-- ⚠️ 列名与列序必须与 Rank.cpp 的 SELECT **逐字一致**(apps/verify_module.py 第 [6] 项双向核对)。
--    旧 `Load()` 是 `fields[0..5]` 按位置取, 列一动位置, 门槛值/名称/奖励模板就会整体串位。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL(运营手工维护的等级配置表, `等级` 是否连续
--    由运营决定)。按 CONVENTIONS.md §2.5, 多行表用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定
--    主键等于发明约束。线上表已存在时本语句是空操作, 真实约束不受影响。
--
-- ⚠️ 玩家的修炼进度不在本表 —— 在**存量表** `account_rank`(登录库)/ `character_rank`(角色库),
--    旧核心读写它们时不分中英分支 ⇒ 沿用英文原名、只读写不建表、已登记 verify_exempt.txt
--    (依据与序位 32/37 的存量表完全同类, 详见 Rank.h "★ 存量表")。**零数据迁移**:
--    线上数据原位保留, 新旧核心读写同一张表。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__自定义等级` (
    `等级`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '自定义等级键(等级是否连续由运营数据决定, GetMaxLevel 取的是行数而非最大键 —— 旧核心原样)',
    `升级需达到的值`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升到该级需累计的修炼值',
    `名称`             VARCHAR(64)  NOT NULL DEFAULT '' COMMENT '等级名称(需求文案/gossip 染色/GC_S_RANKVALUE 第 3 段)',
    `菜单文本`         VARCHAR(255) NOT NULL DEFAULT '' COMMENT '点击该等级条目时展示的 gossip 文案',
    `升级奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升到该级后发放的奖励模板ID(_模板_奖励)',
    `玩家名字前缀`     VARCHAR(64)  NOT NULL DEFAULT '' COMMENT '该等级的名字前缀(只保留数据, 永不显示; 序位 73 CharNameMod 已定案不可表达)',
    KEY `等级` (`等级`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 40: 自定义等级(修炼)配置(旧核心中文分支表名, 零迁移)';

-- ==================================================================================================
-- 序位 41 VIP —— 会员(旧 VIP 域, B4 收官序位)
--
-- 旧核心 `VIP::Load()` 一字未改的双分支:
--     中文分支 `SELECT 会员等级,升级需求模板ID,掉落倍率,物品升级模式0增加成功百分比,
--                       物品升级模式1增加成功百分比,物品强化增加成功百分比,
--                       符印强化增加成功百分比,移除宝石增加成功百分比,升级后奖励模板ID,
--                       图标,名称,泡点奖励模板ID,菜单文本 FROM __会员`
--     英文分支 `SELECT vipLv,reqId,lootRate,... FROM _vip`
-- 线上跑在中文分支下 ⇒ `__会员` 就是**线上真实表名**(CONVENTIONS.md §4.6 的中英对照表已登记),
-- 本模块沿用中文表名 + 中文列名、**零迁移**、不改名、不 DROP。英文表 `_vip` 不迁移。
--
-- ⚠️ 列**顺序**必须与 VIP.cpp 的 SELECT 逐字一致(apps/verify_module.py 第 [6] 项双向核对):
--    旧 `Load()` 是 `fields[0..12]` 按位置取 —— 尤其注意旧 SELECT 里第 10/11 列是
--    `图标` 在前、`名称` 在后(C++ 结构体的成员声明顺序恰好相反, 是按名字赋值的, 别照抄结构体顺序)。
--
-- ⚠️ 不猜主键: 旧核心从未提供这张表的任何 DDL(运营手工维护的会员配置表, `会员等级` 是否
--    连续由运营决定, `VIP::AddGossip` 的 maxLevel 是遍历取最大值)。
--    按 CONVENTIONS.md §2.5, 多行表用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--    线上表已存在时本语句是空操作, 真实约束不受影响。
--
-- ⚠️ 玩家数据不在本表: 会员等级在**登录库** `_会员_账号`(见 mod_zh_chars_auth.sql),
--    泡点计数在**角色库** `_泡点`(见 mod_zh_chars_characters.sql)。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__会员` (
    `会员等级`                    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '会员等级键(与玩家当前等级比对; 是否连续由运营数据决定)',
    `升级需求模板ID`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升到该级需满足的需求模板ID(_模板_需求)',
    `掉落倍率`                    FLOAT        NOT NULL DEFAULT 1 COMMENT '掉落倍率(1 = 不放大; 汇总进 sCF->GetLootRate 的连乘)',
    `物品升级模式0增加成功百分比` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品升级模式0 的成功率加成(百分点)',
    `物品升级模式1增加成功百分比` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品升级模式1 的成功率加成(百分点)',
    `物品强化增加成功百分比`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品强化 的成功率加成(百分点)',
    `符印强化增加成功百分比`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '符印强化 的成功率加成(百分点)',
    `移除宝石增加成功百分比`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '移除宝石 的成功率加成(百分点)',
    `升级后奖励模板ID`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级成功后发放的奖励模板ID(_模板_奖励)',
    `图标`                        VARCHAR(64)  NOT NULL DEFAULT '' COMMENT '会员图标文件名(代码拼 |TInterface/ICONS/<图标>:…|t)',
    `名称`                        VARCHAR(64)  NOT NULL DEFAULT '' COMMENT '会员称号名称(需求文案/gossip/全服飘字)',
    `泡点奖励模板ID`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '该等级每小时发放的泡点奖励模板ID(0 = 回落到开关 ST_TIME_REW 的配置)',
    `菜单文本`                    VARCHAR(255) NOT NULL DEFAULT '' COMMENT '点击"升级会员等级"条目时展示的 gossip 文案',
    KEY `会员等级` (`会员等级`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-chars 序位 41: 会员(VIP)配置(旧核心中文分支表名, 零迁移)';
