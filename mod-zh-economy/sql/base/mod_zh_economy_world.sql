-- mod-zh-economy / B6 经济·玩法 —— 世界库建表
-- 本文件目标库: **世界库 acore_world**。导入:
--     mysql -u<user> -p --default-character-set=utf8mb4 acore_world < mod_zh_economy_world.sql
--
-- 命名约定见 modules/mod-zh-base/CONVENTIONS.md:
--   世界库表 `_类别_名称`(框架级 `__名称`), 列名一并中文 —— 旧核心 CONFIG_ZHCN_DB 的
--   中文分支就是线上库真实表名/列名, 只读英文名会直接 `Unknown column`。
--
-- --------------------------------------------------------------------------------------------------
-- 关于 DROP TABLE:
--   本文件的表是**存量线上表**(内容由运营手工配置 / mysqldump 导入)
--   ⇒ 一律只写 `CREATE TABLE IF NOT EXISTS`, **刻意不加 DROP TABLE**。
--   线上表已存在时 CREATE IF NOT EXISTS 是空操作, 因此列类型即使与线上有细微出入也不会被覆盖。
--
-- 关于迁移块:
--   本文件 **0 段迁移** —— 八张表(序位 49 两张 + 序位 50 一张 + 序位 51 一张 + 序位 52 一张 +
--   序位 53 一张 + 序位 54 一张 + 序位 57 一张)都沿用线上真实表名(旧核心 `CONFIG_ZHCN_DB`
--   的**中文分支**; 序位 57 的 `_ui_blackmarket` 没有中英双分支), 不存在
--   "英文名 -> 中文名"的搬迁, 也不需要搬数据。
--   旧核心的英文分支(`_recovery` / `_recovery_category`)**不迁移**: 线上跑在
--   `CONFIG_ZHCN_DB = true` 下(中文名才是真实表名); 而且 `_物品_回收` 的英文分支
--   `SELECT entry,categoryId,rewToken` **只有 3 列**, 旧代码却读到 `fields[5]` = 越界读(UB)。
--   本模块因此只按中文名读写, 顺带消除了这处 UB —— 逐条留痕见
--   `src/Recovery/Recovery.h` 文件头 [1]。
--
-- 关于主键:
--   按 CONVENTIONS.md §2.5, 多行配置表用 `KEY` 而非 `PRIMARY KEY` —— 凭空指定主键等于发明约束。
--   (旧核心这两张表都没有主键, 读表用的是 `std::unordered_map`, 重复行由 `emplace` 的
--    "先出现者胜"决定 ⇒ 线上若真有重复行, 行为与旧核心一致。)
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- 序位 49 Recovery —— 物品回收
-- 旧核心双分支(Recovery.cpp:15-17 / :34-36):
--     中文 `SELECT 物品ID,分组ID,奖励积分数量,物品,数量,奖励模板ID FROM _物品_回收`
--     英文 `SELECT entry,categoryId,rewToken FROM _recovery`   ← 列数不足, 越界读(不迁移)
-- 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**。
-- ==================================================================================================

-- 可回收物品配置: 一件物品属于哪个分组、每件换多少积分、是否额外补发物品 / 发奖励模板。
-- 对应 CONVENTIONS.md §4.5(旧核心有中英双分支 ⇒ 沿用中文名、零迁移、不 DROP)。
CREATE TABLE IF NOT EXISTS `_物品_回收` (
    `物品ID`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '可回收物品的物品 ID(item_template.entry)',
    `分组ID`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '所属回收分组 ID(_物品_回收分组.分组ID)',
    `奖励积分数量`   FLOAT           NOT NULL DEFAULT 0 COMMENT '每件物品换算的积分(浮点; 逐件累加后整体截断, 见 Recovery.h 文件头 [B])',
    `物品`           INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '额外补发的物品 ID, 0 = 不补发',
    `数量`           INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '每件物品额外补发的数量(与 `物品` 同时非 0 才生效), 0 = 不补发',
    `奖励模板ID`     INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '逐件发放的奖励模板 ID(_模板_奖励), 0 = 不发放',
    KEY `物品ID` (`物品ID`),
    KEY `分组ID` (`分组ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='物品回收配置(序位 49, 旧 _物品_回收)';

-- 回收分组: 分组 ID -> 客户端面板上显示的分组名。
CREATE TABLE IF NOT EXISTS `_物品_回收分组` (
    `分组ID`         INT UNSIGNED    NOT NULL DEFAULT 0 COMMENT '回收分组 ID(_物品_回收.分组ID 引用它)',
    `分组名称`       VARCHAR(64)     NOT NULL DEFAULT '' COMMENT '客户端回收面板上显示的分组名',
    KEY `分组ID` (`分组ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='物品回收分组名(序位 49, 旧 _物品_回收分组)';

-- ==================================================================================================
-- 序位 50 Lottery —— 彩票开奖配置
-- 旧核心双分支(Lottery.cpp:17-22):
--     中文 `SELECT 购买总积分上限,开奖间隔,开豹子翻倍数,开大翻倍数,开小翻倍数,开豹子几率,开大几率,开小几率 FROM __彩票`
--     英文 `SELECT tokenLimit,intervals,aaa_muil,max_muil,min_muil,aaa_chance,max_chance,min_chance FROM _lottery`
-- 线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是 `__彩票`(框架级 `__` 前缀, 与 CONVENTIONS §1.2 一致)。
-- 本模块**只按中文名读写**, 英文分支 `_lottery` 不迁移。
--
-- ⚠️ 旧核心只读**第一行**(`result->Fetch()` 之后没有 `NextRow()` 循环) ⇒ 线上若配了多行,
--    只有第一行生效。本模块逐字保留该行为(见 Lottery.cpp::Load 的注释), 因此这里**不加主键**,
--    也不假装"多行会按顺序取"。
--
-- ⚠️ `开奖间隔` 为 0 是无效配置: 旧核心会因此**每个 tick 开一次奖**(见 LotteryHooks.cpp 缺陷 (d)),
--    本模块加了守卫直接停摆。列注释里已写明单位是"分钟"。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__彩票` (
    `购买总积分上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单个玩家累计购买彩票的积分上限(tokenLimit)',
    `开奖间隔`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '开奖间隔(分钟, interval; 0 = 无效配置, 功能停摆)',
    `开豹子翻倍数`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '开豹子(AAA)的奖励倍数(aaa_muil)',
    `开大翻倍数`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '开大(MAX)的奖励倍数(max_muil)',
    `开小翻倍数`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '开小(MIN)的奖励倍数(min_muil)',
    `开豹子几率`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '开豹子几率权重(aaa_chance; 三列全 0 = 走"按累计压注额最少者胜"分支)',
    `开大几率`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '开大几率权重(max_chance)',
    `开小几率`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '开小几率权重(min_chance)'
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='彩票开奖配置(序位 50, 旧 __彩票)';

-- ==================================================================================================
-- 序位 51 LuckDraw —— 幸运抽奖概率表
-- 旧核心双分支(LuckDraw.cpp:14-16):
--     中文 `SELECT 物品ID,几率,物品数量 FROM __抽奖`
--     英文 `SELECT itemId,chance,itemCount FROM _luckdraw`
-- 线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是 `__抽奖`(框架级 `__` 前缀)。
-- 本模块**只按中文名读写**, 英文分支 `_luckdraw` 不迁移。
--
-- ⚠️ 旧核心是 `do/while` **遍历全表**(与序位 50 彩票的"只读第一行"相反), 但用的是
--    `LuckDrawMap.insert(...)` ⇒ 同一 `物品ID` 配多行时**只有第一行生效**(后续行静默丢弃)。
--    本模块逐字保留 `insert`, 因此这里**不加主键**(加了会改变"重复行"的语义)。
--
-- ⚠️ `物品数量` 必须是**有符号** INT —— 旧核心读的是 `GetInt32()`, 且**符号有含义**:
--      正数 = 抽中后静默发奖; 负数 = 发奖**并全服公告**
--      (旧 `if (count < 0) sWorld->SendScreenMessage(...)`, LuckDraw.cpp:120-125 / :187-192)。
--    若建成 `INT UNSIGNED`, 负数配置会被截断成一个巨大的正数 ⇒ 抽奖直接崩坏。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__抽奖` (
    `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '奖品物品 ID(item_template.entry)',
    `几率`     FLOAT        NOT NULL DEFAULT 0 COMMENT '中奖权重(chance; 按升序排列后做区间加权, 不是百分比)',
    `物品数量` INT          NOT NULL DEFAULT 0 COMMENT '发放数量(有符号! 正数=静默发放, 负数=发放并全服公告)',
    KEY `物品ID` (`物品ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='幸运抽奖概率表(序位 51, 旧 __抽奖)';

-- ==================================================================================================
-- 序位 52 Gift —— 上线奖励与提示
-- 旧核心双分支(Gift.cpp:11-15):
--     中文 `SELECT 上线时长,奖励模板ID,弹窗提示文本 from __上线奖励与提示`
--     英文 `SELECT time,rewId,notice from _gift`
-- 线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是 `__上线奖励与提示`(框架级 `__` 前缀)。
-- 本模块**只按中文名读写**, 英文分支 `_gift` 不迁移。
--
-- ⚠️ `上线时长` 的单位是**秒**, 且判据是**严格大于**(`>`, 不是 `>=`) ⇒
--    配 60 表示"本次上线第 61 秒"才发。这一处逐字保留(见 Gift.cpp::CheckLocked)。
--
-- ⚠️ 旧核心是 `GiftVec.push_back(...)` —— **保留重复行**(与序位 51 的 `insert` 相反)。
--    重复行的实际效果: 同一 `上线时长` 的后续行永远不会被消费, 因为第一行命中后就把该
--    `上线时长` 记进了"本次会话已领"列表。本模块逐字保留 `push_back`, 因此这里
--    **不加主键**、也不加 UNIQUE(加了会改变"重复行"的语义)。
--
-- ⚠️ 门槛是**每次上线重新计**的: 旧核心的"已领列表"是 `Player` 的成员、构造时清空、
--    **不落库** ⇒ 玩家重登会重新领一遍。这是设计, 不是缺陷(因此本表**没有**玩家维度)。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__上线奖励与提示` (
    `上线时长`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '本次上线时长门槛(秒; 判据是 > 而不是 >=)',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '达标后发放的奖励模板 ID(_模板_奖励)',
    `弹窗提示文本` VARCHAR(255) NOT NULL DEFAULT '' COMMENT '达标后弹出的提示正文; 空串 = 只发奖不弹窗',
    KEY `上线时长` (`上线时长`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='上线奖励与提示(序位 52, 旧 __上线奖励与提示)';

-- ==================================================================================================
-- 序位 54 MountVendor —— 坐骑预览与售卖
-- 旧核心中文分支读取: SELECT 坐骑技能ID,购买需求模板ID,是否售卖 FROM _坐骑_预览与售卖。
-- 本模块只按中文表名/列名读取; 英文分支不迁移。
-- 不加主键: 旧核心用 vector push_back 保留重复行及其顺序语义。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_坐骑_预览与售卖` (
    `坐骑技能ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '坐骑技能/法术 ID',
    `购买需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'framework 需求模板 ID',
    `是否售卖`       TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '是否允许购买',
    KEY `坐骑技能ID` (`坐骑技能ID`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='坐骑商人预览与售卖配置(序位 54)';

-- ==================================================================================================
-- 序位 53 CDK —— 兑换码
-- 旧核心双分支(CDK.cpp:13-15 / :47-49 / :61-63 / :100):
--     中文 `SELECT 兑换码, 奖励模板ID FROM __兑换码` / `INSERT INTO __兑换码(备注,兑换码,奖励模板ID)`
--          / `SELECT 备注,ID,兑换码,奖励模板ID FROM __兑换码 ORDER BY 备注,ID`
--          / `DELETE FROM __兑换码 WHERE 兑换码 = '%s'`
--     英文 `SELECT cdk, rewId FROM _cdk` / `INSERT INTO _cdk(comment,cdk,rewId)` /
--          `SELECT comment,id,cdk,rewId FROM _cdk ORDER BY comment,id` /
--          `DELETE FROM _CDK WHERE cdk = '%s'`
-- 线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是 `__兑换码`(框架级 `__` 前缀, CONVENTIONS §1.2)。
-- 本模块**只按中文名读写**, 英文分支不迁移 —— 顺带绕开旧核心自己的一处不一致:
-- 同一个表在 `CDK.cpp:13` 写成 `_cdk`、在 `:100` 写成 `_CDK`。
--
-- ⚠️ 这是**玩家会消耗的数据表**(一码一用: `Redeem` 成功后删行) ⇒ 按 §3 绝不 DROP,
--    只 `CREATE TABLE IF NOT EXISTS`(线上 dump 是唯一的存量码来源, 抹掉无法复原)。
--
-- ⚠️ 刻意**不加主键、不加 UNIQUE(兑换码)**:
--    * 旧核心 `Load()` 用的是 `CDKMap.insert(...)` ⇒ 同一 `兑换码` 配多行时**先出现者胜**
--      (与序位 51 的 `insert` 同款, 与序位 52 的 `push_back` 相反);
--    * `Create()` 也**不查重** ⇒ 撞码是可能发生的(概率极低但非零);
--      加 UNIQUE 会让 `Create()` 在撞码时**直接报错**, 属发明约束(见 CONVENTIONS §2.5)。
--    ⇒ 只加 `KEY 兑换码`(加速 `DELETE ... WHERE 兑换码 = ...`)。
--
-- ⚠️ `ID` 列: 旧核心**从不写它**, 却在 `OutPut()` 里 `ORDER BY 备注,ID` 并把值打进导出文件
--    的"[编号N]" ⇒ 线上它极可能是 AUTO_INCREMENT。按 CONVENTIONS §2.5"旧核心从未提供 DDL 的
--    表不要凭空发明主键/自增" ⇒ 这里**只声明列、不加 AUTO_INCREMENT**。
--    线上表已存在时本语句是空操作(不影响真实自增); 只有在**空库**首次建表时 `ID` 会恒为 0,
--    后果仅限 `.cdk out` 导出文件里的"编号"一列全是 0 —— 不影响任何玩法逻辑。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `__兑换码` (
    `ID`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '编号(仅 .cdk out 导出时展示; 线上极可能是 AUTO_INCREMENT, 见上方说明)',
    `备注`       VARCHAR(255) NOT NULL DEFAULT '' COMMENT '运营备注(建码时写入; .cdk out 按它排序)',
    `兑换码`     VARCHAR(64)  NOT NULL DEFAULT '' COMMENT '兑换码本身(9 位随机字母数字, 见 CDK::CreateRandomCode)',
    `奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '兑换成功后发放的奖励模板 ID(_模板_奖励)',
    KEY `兑换码` (`兑换码`),
    KEY `备注` (`备注`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='兑换码(序位 53, 旧 __兑换码)';

-- ==================================================================================================
-- 序位 57 BlackMarket —— 黑市
-- 旧核心 `BlackMarket.cpp:12`:
--     SELECT id,itmemId,itemCount,reqId FROM _ui_blackmarket
-- 线上库**真实表名/列名**就是这几串( `_ui_` 前缀是旧核心 UI 类表的命名, 与 `_物品_` / `__` 系列并列)。
--
-- ⚠️⚠️ 列名 `itmemId` 是线上真实列名, **少了一个 `e` 的拼写错误必须逐字保留** ——
--    改成 `itemId` 会让 `Load()` 直接 `Unknown column` ⇒ 黑市静默变空表(无任何报错)。
--    (与序位 54 的 `坐骑技能ID` 等中文列名同理: 本文件一律以线上真实名为准。)
--
-- ⚠️ 本表是**运营手工配置**的存量表 ⇒ 按 §3 绝不 DROP, 只 `CREATE TABLE IF NOT EXISTS`。
--
-- ⚠️ 刻意**不加主键 / 不加 UNIQUE(id)**:
--    * 旧核心 `Load()` 用 `push_back` 遍历全表 ⇒ **保留重复行**;
--      `Update()` 匹配到第一个 `id` 就 `break` ⇒ 重复 `id` 的实际效果是"后面的行买不到"。
--      线上是否真的存在重复 `id` 未知 ⇒ 加 UNIQUE 属发明约束(见 CONVENTIONS §2.5)。
--    * 按 CONVENTIONS §2.5"旧核心从未提供 DDL 的表不要凭空发明主键, 写成无主键或 KEY;
--      多行表用 `KEY` 而非 `PRIMARY KEY`" ⇒ 本表是多行配置表, 给 `id` 一个普通 `KEY`
--      (**不是** PRIMARY KEY / UNIQUE)。
--    * ⚠️ 是"**建表**"而不是"只读不建 + 登记 verify_exempt.txt": 本表是**运营手工维护的
--      只读配置表**(模块从不写它), 与 `_坐骑_预览与售卖`(序位 54) / `__兑换码`(序位 53)同款,
--      按 §2.5 允许补 `CREATE TABLE IF NOT EXISTS` 的骨架;
--      `verify_exempt.txt` 那条路径只给"有活写入路径 + 表里是玩家资产"的存量表
--      (如 `character_recruit` / `account_rank`) ⇒ 不适用。
--
-- ⚠️ `enable`(是否可售)**不是**本表的列 —— 它是装载时置 true 的内存态,
--    售出 / `._blackmarket off` 后置 false, 不落库 ⇒ 每次 `Load()` 都会让全部条目恢复可售。
-- ==================================================================================================
CREATE TABLE IF NOT EXISTS `_ui_blackmarket` (
    `id`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条目编号(客户端 GC_S_BLACKMARKET 第 1 段; 购买协议 GC_C_BUY_BLACKMARKET 按它匹配)',
    `itmemId`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID(⚠️ 线上真实列名就是这个错字, 勿改, 见上方说明)',
    `itemCount` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买一次发放的数量',
    `reqId`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买需求模板 ID(_模板_需求, 由 framework 的 Req 核对并扣除)',
    KEY `id` (`id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='黑市条目(序位 57, 旧 _ui_blackmarket)';
