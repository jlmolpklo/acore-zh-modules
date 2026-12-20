-- mod-zh-combat / 世界库 (acore_world)
--   序位 21: ZoneAura   区域平衡光环 —— `_属性调整_区域平衡光环`
--   序位 22: PetMod     宠物属性修正 —— `_属性调整_宠物`
--   序位 25: CharMod    职业属性修正 —— `_属性调整_职业` / `__转职保留技能`
--   序位 26: CreatureMod 生物属性修正 —— `_属性调整_生物`
--   序位 27: SpellMod   技能调整     —— `_技能` 等 14 张(13 张加载 + `_技能_目标限制` 建表不加载)
-- 列名必须与对应 .cpp 中的 SELECT 顺序一致, 不要调整列顺序。
--
-- 导入 (必须带库名, 否则迁移/建表会被静默跳过; 中文表名需 utf8mb4):
--   mysql -u<user> -p --default-character-set=utf8mb4 acore_world < mod_zh_combat_world.sql
--
-- --------------------------------------------------------------------------------------------------
-- 通用说明 (适用于本文件全部表)
--
-- 1) 表名 / 列名全部取自旧核心 `CONFIG_ZHCN_DB = true` 分支, 即**线上库真实表名**。
--    对照表见 modules/mod-zh-base/CONVENTIONS.md §4.3。
--    这些表在旧核心**已有中文名** ⇒ 不需要任何英文->中文的迁移块。
-- 2) **一律不加 `DROP TABLE`**: 表里都是运营手工配置的数据, 且运维可能在导入线上 dump
--    **之后**才执行本文件 —— DROP 会把配置抹掉 (见 CONVENTIONS.md §3)。
-- 3) 旧核心对其中绝大多数表**从未提供过 DDL**(全靠运维手工维护)。若线上已存在同名表,
--    本文件的 CREATE TABLE IF NOT EXISTS 不会改动它; 此时只需确认**列名与列顺序**一致
--    (`SpellMod::Load()` 等按位置取值 `fields[i]`, 列序错位不会报错, 只会静默读错数据)。
-- 4) 旧核心读的是 `WorldDatabase`(世界库); 唯一例外是 `account_spells`, 它在**登录库**,
--    由上游 AzerothCore 自带, 本文件不建 (见 §序位 27 末尾说明)。
-- 5) 序位 27 光环触发会在**启动期**由 `SpellMod::SyncAuraTriggerBindings()` 自动写两张
--    内核表(均为 INSERT IGNORE, 已有行不覆盖): `spell_script_names`(绑定光环脚本) 与
--    `spell_proc`(给缺行的光环补全默认配置)。这两张表属内核 schema, 本文件**不建也不写**;
--    若需审计, 直接查这两张表里 ScriptName='spell_zh_combat_aura_trigger' 的行与
--    启动日志 "光环触发注册" 一行。
-- --------------------------------------------------------------------------------------------------

-- ==================================================================================================
-- 序位 21: ZoneAura 区域平衡光环
-- 表名说明: 旧核心名为 `_pvp_gap_aura`, 其 CONFIG_ZHCN_DB 中文分支名 `_属性调整_区域平衡光环`
--   即线上库真实表名。
-- 不加 DROP TABLE: 本表是运营手工配置的数据, 理由见文件头通用说明第 2 条。
--
-- 运维侧注意: 旧核心从未给这张表提供 DDL, 全靠手工维护。若线上已存在同名表, 本文件的
--   CREATE TABLE IF NOT EXISTS 不会改动它, 只需确认三个列名与列顺序一致即可。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_属性调整_区域平衡光环` (
    `区域ID`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '区域(zone) ID, 对应 AreaTable 中 zone = 0 的顶层区域',
    `光环ID`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '弱势阵营叠加的光环(spell) ID',
    `玩家最小血量`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '参与人数统计的最低最大生命值, 低于此值不计入',
    PRIMARY KEY (`区域ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat ZoneAura: 区域阵营人数差平衡光环配置';

-- ==================================================================================================
-- 序位 22: PetMod 宠物属性修正
-- 表名说明: 旧核心名为 `_pet`, 其 CONFIG_ZHCN_DB 中文分支名 `_属性调整_宠物` 即线上库真实表名。
-- 不加 DROP TABLE: 本表是运营手工配置的数据(每个职业一行), 理由同文件头通用说明第 2 条。
--
-- 旧核心 SELECT 顺序 (PetMod/PetMod.cpp::PetMod::Load):
--   职业索引, 根据玩家伤害增加物理伤害百分比, 根据玩家伤害增加法术伤害百分比,
--   根据玩家血量增加血量百分比, 护甲值上限
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_属性调整_宠物` (
    `职业索引`                        TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '主人职业(Classes 枚举值), 如 3=猎人 5=牧师',
    `根据玩家伤害增加物理伤害百分比`  FLOAT NOT NULL DEFAULT 0 COMMENT '宠物物理伤害 += 主人强度 * 该百分比; 主人强度按职业取(见 PetMod::GetOwnerPowerBase)',
    `根据玩家伤害增加法术伤害百分比`  FLOAT NOT NULL DEFAULT 0 COMMENT '宠物法伤系数; 目前仅 PetMod::GetSpAddPct 读取(该函数全库无调用点, 属保留的死代码)',
    `根据玩家血量增加血量百分比`      FLOAT NOT NULL DEFAULT 0 COMMENT '宠物最大血量 += 主人最大血量 * 该百分比',
    `护甲值上限`                      FLOAT NOT NULL DEFAULT 0 COMMENT '宠物护甲上限; 只有配置了该职业的行才生效',
    PRIMARY KEY (`职业索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat PetMod: 按主人职业修正宠物属性的配置';

-- ==================================================================================================
-- 序位 25: CharMod 职业属性修正
-- 表名说明: `_属性调整_职业` 在旧核心**仅有中文名**(无英文等价表), 线上库真实表名即本名。
-- 不加 DROP TABLE: 每个职业一行, 是运营手工精调的核心数值, 理由同文件头通用说明第 2 条。
--
-- SELECT 在 src/CharMod/CharMod.cpp::CharMod::Load, 列序 0..30 见该处注释。
--
-- ★ 各列的**实际生效状态**(新核心无对应钩子的列, 见 CharModHooks.cpp 文件头):
--   精确钩子(语义等价) : 护甲值上限以外的 `生命值上限` `法力值上限` / `额外攻强` 类转化
--   等价钩子(时机不同) : `物理伤害PVP倍率` `法术伤害PVP倍率` `治疗效果PVP倍率`
--                        `物理伤害PVE倍率` `法术伤害PVE倍率` `治疗效果PVE倍率`
--                        `物理伤害上限` `法术伤害上限` `治疗效果上限` `减伤百分比`
--                        (`减伤百分比` 改为直接扣减伤害, 不再显示为"吸收"飘字)
--   定期覆写(500ms 幂等): `护甲值上限` `躲闪百分比上限` `招架百分比上限` `格挡百分比上限`
--                        `爆击百分比上限` `急速等级上限` `额外法伤` `额外治疗`
--   ⚠️ 结论: 全部 31 列都有落点, 无"存而不读"的死列; 差异只在**时机**与**飘字表现**。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_属性调整_职业` (
    `职业索引`            TINYINT UNSIGNED NOT NULL DEFAULT 0  COMMENT '职业(Classes 枚举值): 1=战士 2=圣骑士 3=猎人 4=盗贼 5=牧师 6=死亡骑士 7=萨满 8=法师 9=术士 11=德鲁伊',
    `物理伤害PVP倍率`      FLOAT  NOT NULL DEFAULT 1  COMMENT '对玩家(玩家目标)的物理伤害倍率',
    `法术伤害PVP倍率`      FLOAT  NOT NULL DEFAULT 1  COMMENT '对玩家的法术伤害倍率',
    `治疗效果PVP倍率`      FLOAT  NOT NULL DEFAULT 1  COMMENT '对玩家的治疗量倍率',
    `护甲值上限`          FLOAT  NOT NULL DEFAULT 0  COMMENT '护甲值上限; 定期幂等覆写(核心护甲公式内部无钩子)',
    `躲闪百分比上限`        FLOAT  NOT NULL DEFAULT 0  COMMENT '躲闪百分比上限; 定期幂等覆写',
    `招架百分比上限`        FLOAT  NOT NULL DEFAULT 0  COMMENT '招架百分比上限; 定期幂等覆写',
    `格挡百分比上限`        FLOAT  NOT NULL DEFAULT 0  COMMENT '格挡百分比上限; 定期幂等覆写',
    `爆击百分比上限`        FLOAT  NOT NULL DEFAULT 0  COMMENT '爆击百分比上限; 定期幂等覆写',
    `额外精神转法伤`        FLOAT  NOT NULL DEFAULT 0  COMMENT '精神 -> 法术强度 的额外转化系数(在核心自带系数之外追加)',
    `额外精神转治疗`        FLOAT  NOT NULL DEFAULT 0  COMMENT '精神 -> 治疗强度 的额外转化系数',
    `额外智力转法伤`        FLOAT  NOT NULL DEFAULT 0  COMMENT '智力 -> 法术强度 的额外转化系数',
    `额外智力转治疗`        FLOAT  NOT NULL DEFAULT 0  COMMENT '智力 -> 治疗强度 的额外转化系数',
    `额外力量转攻强`        FLOAT  NOT NULL DEFAULT 0  COMMENT '力量 -> 攻击强度 的额外转化系数',
    `额外敏捷转攻强`        FLOAT  NOT NULL DEFAULT 0  COMMENT '敏捷 -> 攻击强度 的额外转化系数',
    `额外精神转攻强`        FLOAT  NOT NULL DEFAULT 0  COMMENT '精神 -> 攻击强度 的额外转化系数',
    `额外智力转攻强`        FLOAT  NOT NULL DEFAULT 0  COMMENT '智力 -> 攻击强度 的额外转化系数',
    `额外力量转法伤`        FLOAT  NOT NULL DEFAULT 0  COMMENT '力量 -> 法术强度 的额外转化系数',
    `额外敏捷转法伤`        FLOAT  NOT NULL DEFAULT 0  COMMENT '敏捷 -> 法术强度 的额外转化系数',
    `额外力量转治疗`        FLOAT  NOT NULL DEFAULT 0  COMMENT '力量 -> 治疗强度 的额外转化系数',
    `额外敏捷转治疗`        FLOAT  NOT NULL DEFAULT 0  COMMENT '敏捷 -> 治疗强度 的额外转化系数',
    `减伤百分比`          FLOAT  NOT NULL DEFAULT 0  COMMENT '受到伤害的直接减免百分比; 旧核心塞进 absorb(飘字显示"吸收"), 新核心改为直接扣减伤害',
    `物理伤害PVE倍率`      FLOAT  NOT NULL DEFAULT 1  COMMENT '对非玩家(生物)的物理伤害倍率',
    `法术伤害PVE倍率`      FLOAT  NOT NULL DEFAULT 1  COMMENT '对生物的 法术伤害倍率',
    `治疗效果PVE倍率`      FLOAT  NOT NULL DEFAULT 1  COMMENT '对生物的 治疗量倍率',
    `急速等级上限`          INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '急速等级上限; 0 表示不限制',
    `生命值上限`          INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '最大生命值上限; 0 表示不限制(PlayerScript::OnPlayerAfterUpdateMaxHealth)',
    `法力值上限`          INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '最大法力值上限; 0 表示不限制(PlayerScript::OnPlayerAfterUpdateMaxPower)',
    `物理伤害上限`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '近战/远程伤害上限; 0 表示不限制',
    `法术伤害上限`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '法术伤害上限; 0 表示不限制',
    `治疗效果上限`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '治疗量上限; 0 表示不限制',
    PRIMARY KEY (`职业索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat CharMod: 按职业修正玩家属性/上限/转化系数的配置';

-- --------------------------------------------------------------------------------------------------
-- 序位 25 附: 转职保留技能
-- 表名说明: 旧核心名为 `_alt_class_spells`, 中文分支名 `__转职保留技能` 即线上库真实表名。
-- 归属说明: 该表名按 CONVENTIONS.md §1.1 属 `__`(框架级)命名, 但 mod-zh-base 的 B0 阶段
--   并未建过它, 且当前**唯一消费方**就是本模块的 CharMod(转职时保留的技能清单),
--   故就近建在 combat 的 world SQL 里。将来若 base 也用到该表, 应迁去 base 并删除本段。
-- 不加 DROP TABLE: 运营手工维护的保留技能清单。
-- 读取: src/CharMod/CharMod.cpp::CharMod::Load -> `SELECT 技能ID FROM __转职保留技能`
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `__转职保留技能` (
    `技能ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '转职(ModClass)后仍然保留、不会被清掉的技能 ID',
    PRIMARY KEY (`技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat CharMod: 转职时保留的技能白名单';

-- ==================================================================================================
-- 序位 26: CreatureMod 生物属性修正
-- 表名说明: `_属性调整_生物` 在旧核心**仅有中文名**(英文分支读的是 `_attribute_creature`,
--   但该分支缺 `难度` 列且已废弃), 线上库真实表名即本名。
-- 不加 DROP TABLE: 运营按生物逐个手工配置的核心数值。
--
-- 读取: src/CreatureMod/CreatureMod.cpp::CreatureMod::Load, 列序 0..27 见该处注释。
-- ★ 匹配键 = (`生物ID`, `副本挑战等级`, `难度`); 故三列组成主键。
--   `副本挑战等级` 由 mod-zh-base 的中立注册表提供(`sCF->GetMapChallengeLevel`, B5 序位 46 注册;
--   未注册时返回 0) —— 见 CreatureModHooks.cpp 文件头 [已知差异]。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_属性调整_生物` (
    `生物ID`                INT UNSIGNED NOT NULL DEFAULT 0  COMMENT 'creature_template.entry',
    `等级`                  TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写等级; 0 表示不覆写',
    `生命值`                INT UNSIGNED NOT NULL DEFAULT 0  COMMENT '覆写最大生命值; 0 表示不覆写',
    `物理伤害值或倍率`      FLOAT  NOT NULL DEFAULT 0  COMMENT '近战伤害: 按本模块规则解释为"值或倍率"',
    `法术伤害倍率`          FLOAT  NOT NULL DEFAULT 0  COMMENT '法术伤害倍率',
    `治疗效果倍率`          FLOAT  NOT NULL DEFAULT 0  COMMENT '治疗量倍率',
    `减伤百分比`            FLOAT  NOT NULL DEFAULT 0  COMMENT '受到伤害的直接减免百分比',
    `抗性值`                INT    NOT NULL DEFAULT 0  COMMENT '全系抗性值(核心抗性公式内部无钩子, 故该列为近似落点)',
    `击杀奖励模板ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单人击杀奖励模板(`_模板_奖励`)',
    `击杀奖励几率`          FLOAT  NOT NULL DEFAULT 0  COMMENT '单人击杀奖励的发放几率(%)',
    `击杀是否全服提示`      TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 击杀时发全服公告',
    `护甲值`                INT    NOT NULL DEFAULT 0  COMMENT '覆写护甲值(核心护甲公式内部无钩子, 故该列为近似落点)',
    `攻击间隔`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '攻击间隔(毫秒); 0 表示不覆写',
    `离开原位置重置距离`    FLOAT  NOT NULL DEFAULT 0  COMMENT '超过该距离即重置脱战; 写入 AntiCheat 的 C_ResetDistance(序位 24 读取)',
    `击杀奖励法宝值`        INT    NOT NULL DEFAULT 0  COMMENT '击杀增加的法宝值; 法宝模块尚未迁移, 暂存不生效',
    `掉落ID1`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '额外掉落模板 ID 1(共 5 组, 见 `掉落ID1`..`掉落ID5`)',
    `掉落ID2`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '额外掉落模板 ID 2',
    `掉落ID3`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '额外掉落模板 ID 3',
    `掉落ID4`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '额外掉落模板 ID 4',
    `掉落ID5`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '额外掉落模板 ID 5',
    `队伍击杀奖励模板ID`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '队伍击杀奖励模板(`_模板_奖励`)',
    `队伍击杀奖励几率`      FLOAT  NOT NULL DEFAULT 0  COMMENT '队伍击杀奖励的发放几率(%)',
    `击杀奖励自定义等级值`  INT    NOT NULL DEFAULT 0  COMMENT '击杀增加的自定义等级值; 自定义等级模块尚未迁移, 暂存不生效',
    `击杀召唤物体ID`        INT    NOT NULL DEFAULT 0  COMMENT '击杀时召唤的游戏物体(gameobject)ID',
    `副本挑战等级`          INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '挑战模式等级; 取值口 = mod-zh-base 的 sCF->GetMapChallengeLevel',
    `是否加载原掉落`        TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 额外掉落之外仍保留 creature_template 原掉落',
    `随机技能组模板ID`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '随机技能组模板(`_模板_随机技能组`); 该表尚未随本序位迁移',
    `难度`                  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'Map::GetDifficulty(); 与 `副本挑战等级` 一同构成匹配键',
    PRIMARY KEY (`生物ID`, `副本挑战等级`, `难度`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat CreatureMod: 按生物 entry+挑战等级+难度 覆写属性的配置';

-- ==================================================================================================
-- 序位 27: SpellMod 技能调整
--
-- 本序位共 14 张旧核心**实际被读取**的表, 模块的处理:
--   加载并生效 (13 张): `_技能` `_技能_数据库修改` `_技能_光环触发` `_技能_吸血技能`
--     `_技能_吸血光环` `_技能_职业全局光环` `_技能_主属性转换` `_技能_光环百分比效果`
--     `_技能_光环叠加` `_技能_光环死亡触发` `_技能_当学习时` `_技能_当遗忘时` `_技能_骑术改变速度`
--   不加载 (1 张, 见下面第 14 节): `_技能_目标限制`
--     旧核心读进 SpellInfo::CusTargetMask, 但该字段**全库零消费点**("存而不读", 旧核心里
--     `HasCusTargetMask()` 也只有定义没有调用) ⇒ 不加载, 行为无差异。
--     **本文件仍为其建表**, 避免线上 dump 导入时缺表报错。
--
-- ⚠️ 旧核心还有一张 `_spellmod_aura_on_spell`, 本文件**不建**:
--   旧核心里它从表名到列名整段被 `//` 注释掉, 且**只有英文名、没有 CONFIG_ZHCN_DB 中文分支** ——
--   说明线上库根本没有这张表(若有, 中文分支必然会给名)。历史上已因"凭印象给旧表起中文名"
--   踩过坑(见 CONVENTIONS.md §4 顶部), 这里明确不发明表名。
--
-- 列序来源: xiaohuaiazcore/src/server/scripts/Custom/SpellMod/SpellMod.cpp 的
--   `CONFIG_ZHCN_DB = true` 分支, 已与 src/SpellMod/SpellMod.cpp::SpellMod::Load 逐列核对。
-- 不加 DROP TABLE: 全部是运营手工配置的技能数值, 理由同文件头通用说明第 2 条。
-- ==================================================================================================

-- --------------------------------------------------------------------------------------------------
-- 序位 27-1: `_技能` 主表  (旧英文名 `_spellmod`)
-- 读取: SpellMod::Load 第 1 段; 可用性判定见 SpellMod::Enable / GetDmgMod / GetHealMod / IsAccountBind
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能` (
    `技能ID`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被调整的技能(spell)ID; 主键',
    `释放技能需求模板ID`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '释放该技能所需的 `_模板_需求` ID; 0 表示无需求(SpellMod::Enable 内校验)',
    `伤害倍率`            FLOAT NOT NULL DEFAULT 1 COMMENT '该技能造成的伤害倍率',
    `治疗倍率`            FLOAT NOT NULL DEFAULT 1 COMMENT '该技能造成的治疗量倍率',
    `是否账号绑定`        TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 学会后写入登录库 account_spells, 账号下其它角色自动学会',
    `是否禁用`            TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 该技能不可用(SpellMod::Enable 直接拒绝)',
    `施法时间`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写施法时间(毫秒); 0 表示不覆写。落点: 重定向 SpellInfo::CastTimeEntry 到等值 DBC 项',
    `持续时间`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写持续时间(毫秒); 0 表示不覆写。落点: 重定向 SpellInfo::DurationEntry 到等值 DBC 项',
    `冷却时间`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写冷却(毫秒); 0 表示不覆写',
    `触发机率`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写触发几率(百分比); 0 表示不覆写',
    `周期时间1`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写第 1 个效果的周期(毫秒); 0 表示不覆写',
    `周期时间2`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写第 2 个效果的周期(毫秒); 0 表示不覆写',
    `周期时间3`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '覆写第 3 个效果的周期(毫秒); 0 表示不覆写',
    PRIMARY KEY (`技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 技能主表(需求/倍率/账号绑定/禁用/时间类覆写)';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-2: `_技能_数据库修改`  (旧英文名 `_spellmod_base`)
-- ★ 唯一一张**列名保持英文**的表 —— 旧核心中文分支的 SQL 本身就用英文列名
--   (见旧 SpellMod.cpp 该处两个分支完全相同), 所以线上库真实列名就是英文, 照抄。
-- 读取: SpellMod::Load 第 2 段; 目前只有 SpellMod::AuraTrigger 读取(该函数无落点, 未接线)。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_数据库修改` (
    `spellId`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被覆写的技能 ID; 主键',
    `Effect1`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的 SPELL_EFFECT_* 类型',
    `Effect2`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的 SPELL_EFFECT_* 类型',
    `Effect3`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的 SPELL_EFFECT_* 类型',
    `AuraName1`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的 SPELL_AURA_* 类型',
    `AuraName2`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的 SPELL_AURA_* 类型',
    `AuraName3`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的 SPELL_AURA_* 类型',
    `MiscValue1`    INT NOT NULL DEFAULT 0 COMMENT '效果 1 的 MiscValue',
    `MiscValue2`    INT NOT NULL DEFAULT 0 COMMENT '效果 2 的 MiscValue',
    `MiscValue3`    INT NOT NULL DEFAULT 0 COMMENT '效果 3 的 MiscValue',
    `BasePoints1`   INT NOT NULL DEFAULT 0 COMMENT '效果 1 的 BasePoints(实际值 = BasePoints + 1)',
    `BasePoints2`   INT NOT NULL DEFAULT 0 COMMENT '效果 2 的 BasePoints',
    `BasePoints3`   INT NOT NULL DEFAULT 0 COMMENT '效果 3 的 BasePoints',
    `SpellMaskA1`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的 SpellClassMask 第 1 个 32 位段(flag96.part1)',
    `SpellMaskA2`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的 SpellClassMask 第 1 段',
    `SpellMaskA3`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的 SpellClassMask 第 1 段',
    `SpellMaskB1`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的 SpellClassMask 第 2 段(flag96.part2)',
    `SpellMaskB2`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的 SpellClassMask 第 2 段',
    `SpellMaskB3`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的 SpellClassMask 第 2 段',
    `SpellMaskC1`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的 SpellClassMask 第 3 段(flag96.part3)',
    `SpellMaskC2`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的 SpellClassMask 第 3 段',
    `SpellMaskC3`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的 SpellClassMask 第 3 段',
    `EffectTarget1` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的隐式目标 A(TARGET_*)',
    `EffectTarget2` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的隐式目标 A',
    `EffectTarget3` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的隐式目标 A',
    `targetspell1`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 触发的技能 ID',
    `targetspell2`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 触发的技能 ID',
    `targetspell3`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 触发的技能 ID',
    `cooldown`      INT NOT NULL DEFAULT 0 COMMENT '覆写冷却(毫秒)',
    `targetflag`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发类型(1=物理 2=远程 4=法术 3/5/6/7 为组合); 加载时映射为内核 ProcFlags 位',
    `chance`        FLOAT NOT NULL DEFAULT 0 COMMENT '触发几率; 旧核心用 GetFloat() 读取后赋给 uint32 字段(截断), 本模块保持一致',
    `charges`       INT NOT NULL DEFAULT 0 COMMENT '触发次数(充能)',
    `SpellFamilyName` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '法术家族(SpellFamilyNames)',
    PRIMARY KEY (`spellId`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 技能数值覆写表(列名沿用旧核心英文, 见注释)';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-3: `_技能_光环触发`  (旧英文名 `_spellmod_aura_trigger`)
-- ★ 本表**当前不生效**: 唯一读取方 SpellMod::AuraTrigger 对应旧 Unit.cpp:9121 的 proc 判定链,
--   新核心无等价钩子。实现完整保留在 SpellMod.cpp, 建表以便将来接线(方案见 features.txt)。
--   `触发类型` 列旧核心**不做**位映射(与 `_技能_数据库修改` 不同), 原样存入 procFlags。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_光环触发` (
    `光环ID`                    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发源光环的 spell ID; 主键',
    `攻强百分比增加基础值1`      FLOAT NOT NULL DEFAULT 0 COMMENT '效果 1: 按攻击强度百分比增加的基础值',
    `攻强百分比增加基础值2`      FLOAT NOT NULL DEFAULT 0 COMMENT '效果 2: 按攻击强度百分比增加的基础值',
    `攻强百分比增加基础值3`      FLOAT NOT NULL DEFAULT 0 COMMENT '效果 3: 按攻击强度百分比增加的基础值',
    `法伤百分比增加基础值1`      FLOAT NOT NULL DEFAULT 0 COMMENT '效果 1: 按法术强度百分比增加的基础值',
    `法伤百分比增加基础值2`      FLOAT NOT NULL DEFAULT 0 COMMENT '效果 2: 按法术强度百分比增加的基础值',
    `法伤百分比增加基础值3`      FLOAT NOT NULL DEFAULT 0 COMMENT '效果 3: 按法术强度百分比增加的基础值',
    `链接技能组`                VARCHAR(255) NOT NULL DEFAULT '' COMMENT '先决技能 ID 列表, 空格分隔; 命中其中一个才允许触发',
    `触发几率`                  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发几率; 旧核心用 GetUInt32() 读取(不做位映射)',
    `触发技能组`                VARCHAR(255) NOT NULL DEFAULT '' COMMENT '被触发的技能 ID 列表, 空格分隔',
    `冷却时间`                  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发冷却(毫秒)',
    `忽略目标类型`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '跳过的目标类型掩码: 1=Boss 2=副本 4=非副本 8=玩家 16=生物',
    `目标最大数量`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '一次触发最多命中的目标数',
    `目标范围`                  FLOAT NOT NULL DEFAULT 0 COMMENT '目标搜索半径(码)',
    `触发类型`                  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ProcFlags 原始值; 旧核心本表不做位映射, 原样使用',
    PRIMARY KEY (`光环ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 光环触发链配置(当前未接线, 无核心钩子)';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-4: `_技能_吸血技能`  (旧英文名 `_spellmod_leech_spell`)
-- 读取: SpellMod::Load 第 4 段; 生效于 SpellMod::HealOnDamage -> UnitScript::ModifySpellDamageTaken
-- ★ 本表是**多行**列表(无主键), 同一技能可配多条, 加载时按行序 push_back。
--   `吸血类型` 列是中文串, 由 ParseLeechType 解析(见 SpellMod.cpp)。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_吸血技能` (
    `吸血技能ID`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发吸血的技能 ID',
    `吸血几率`              FLOAT NOT NULL DEFAULT 0 COMMENT '触发几率(%)',
    `吸血类型`              VARCHAR(32) NOT NULL DEFAULT '' COMMENT '吸血量口径: 自身当前/自身最大/目标当前/目标最大/固定值/技能伤害百分比',
    `基础值`                FLOAT NOT NULL DEFAULT 0 COMMENT '吸血量基数; 与 `吸血类型` 配合换算',
    `吸血是否附带伤害`      TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 吸血之外额外造成一次等量伤害',
    `需要满足的光环ID`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需先拥有该光环才生效; 0 表示无要求',
    KEY `idx_吸血技能ID` (`吸血技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 技能吸血配置(多行, 无唯一键)';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-5: `_技能_吸血光环`  (旧英文名 `_spellmod_leech_aura`)
-- 读取: SpellMod::Load 第 5 段; 生效于 SpellMod::HealOnDamage
-- [已知差异] 本表 `自身最大生命值百分比` 口径在旧核心即误用 GetHealth()(当前血量),
--   本模块逐字保留该口径, 不做"顺手修正"。详见 SpellMod.cpp::GetLeechAmount 注释。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_吸血光环` (
    `吸血光环技能ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发吸血的被动光环 spell ID; 主键',
    `吸血几率`              FLOAT NOT NULL DEFAULT 0 COMMENT '触发几率(%)',
    `吸血类型`              VARCHAR(32) NOT NULL DEFAULT '' COMMENT '吸血量口径, 同 `_技能_吸血技能`',
    `基础值`                FLOAT NOT NULL DEFAULT 0 COMMENT '吸血量基数',
    `吸血是否附带伤害`      TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 额外造成一次等量伤害',
    PRIMARY KEY (`吸血光环技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 光环(被动)吸血配置';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-6: `_技能_职业全局光环`  (旧英文名 `_spellmod_aura_on_classmask`; 旧核心该表中文分支
--   与英文分支 SQL 相同, 线上库真实中文表名即本名)
-- 读取: SpellMod::Load 第 6 段; 生效于 SpellMod::ApplySpellCustomAttr
--   -> GlobalScript::OnLoadSpellCustomAttr (旧 SpellMgr.cpp:6509)
-- `type`/`op` 直接是 SpellModType / SpellModOp 枚举的数值, 会原样写进 SpellInfo。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_职业全局光环` (
    `aura`          INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被改写的技能 ID; 主键',
    `spellfamily`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '写入 SpellInfo::SpellFamilyName',
    `type1`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的 SpellModType 数值',
    `op1`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 1 的 SpellModOp 数值',
    `value1`        INT NOT NULL DEFAULT 0 COMMENT '效果 1 的修正值',
    `type2`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的 SpellModType 数值',
    `op2`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 2 的 SpellModOp 数值',
    `value2`        INT NOT NULL DEFAULT 0 COMMENT '效果 2 的修正值',
    `type3`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的 SpellModType 数值',
    `op3`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '效果 3 的 SpellModOp 数值',
    `value3`        INT NOT NULL DEFAULT 0 COMMENT '效果 3 的修正值',
    PRIMARY KEY (`aura`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 按法术家族的全局光环/属性改写';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-7: `_技能_主属性转换`  (旧英文名 `_spellmod_aura_pct_on_stat`)
-- 读取: SpellMod::Load 第 7 段; 生效于 SpellMod::ApplySpellCustomAttr (旧 SpellMgr.cpp:6530)
-- `光环类型N` / `属性类型N` 均为中文串, 由 ParseAuraTypePctOnStat 解析成 AuraType + misc/miscB。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_主属性转换` (
    `光环技能ID`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '承载转换效果的光环 spell ID; 主键',
    `光环类型1`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 1 的 AuraType 中文名(如 "命中等级" / "攻击强度伤害百分比")',
    `属性类型1`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 1 的属性类型中文名(如 "力量" / "智力"); 决定 MiscValue',
    `转换百分比1`   INT NOT NULL DEFAULT 0 COMMENT '槽位 1 的转换百分比(写入 BasePoints)',
    `光环类型2`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 2 的 AuraType 中文名',
    `属性类型2`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 2 的属性类型中文名',
    `转换百分比2`   INT NOT NULL DEFAULT 0 COMMENT '槽位 2 的转换百分比',
    `光环类型3`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 3 的 AuraType 中文名',
    `属性类型3`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 3 的属性类型中文名',
    `转换百分比3`   INT NOT NULL DEFAULT 0 COMMENT '槽位 3 的转换百分比',
    PRIMARY KEY (`光环技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 主属性 -> 次级属性 的百分比转换';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-8: `_技能_光环百分比效果`  (旧英文名 `_spellmod_aura_pct`)
-- 读取: SpellMod::Load 第 8 段; 生效于 SpellMod::ApplySpellCustomAttr (旧 SpellMgr.cpp:6550)
-- 与 `_技能_主属性转换` 结构相同、语义不同(这里是"提升数值"而非"转换百分比"), 故分两张表。
-- `效果类型N` / `提升类型N` 是中文串, 由 ParseAuraTypePct 解析。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_光环百分比效果` (
    `光环技能ID`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '承载百分比效果的光环 spell ID; 主键',
    `效果类型1`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 1 的 AuraType 中文名',
    `提升类型1`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 1 的提升类型中文名(决定 MiscValue)',
    `提升数值1`     INT NOT NULL DEFAULT 0 COMMENT '槽位 1 的提升数值(写入 BasePoints)',
    `效果类型2`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 2 的 AuraType 中文名',
    `提升类型2`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 2 的提升类型中文名',
    `提升数值2`     INT NOT NULL DEFAULT 0 COMMENT '槽位 2 的提升数值',
    `效果类型3`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 3 的 AuraType 中文名',
    `提升类型3`     VARCHAR(32) NOT NULL DEFAULT '' COMMENT '槽位 3 的提升类型中文名',
    `提升数值3`     INT NOT NULL DEFAULT 0 COMMENT '槽位 3 的提升数值',
    PRIMARY KEY (`光环技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 光环按百分比提升属性';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-9: `_技能_光环叠加`  (旧英文名 `_spellmod_aura_stack`)
-- 读取: SpellMod::Load 第 9 段; 生效于 SpellMod::CheckAuraStackTrigger
--   -> UnitScript::OnAuraApply (旧 Aura::SetStackAmount 内的一段)
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_光环叠加` (
    `光环技能ID`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被观察层数的光环 spell ID; 主键',
    `叠加层数`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '达到该层数时触发',
    `触发技能组`            VARCHAR(255) NOT NULL DEFAULT '' COMMENT '触发时施放的技能 ID 列表, 空格分隔',
    `触发技能后移除层数`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发后扣减的层数',
    PRIMARY KEY (`光环技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 光环叠层触发技能';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-10: `_技能_光环死亡触发`  (旧英文名 `_spellmod_aura_death_trigger`)
-- 读取: SpellMod::Load 第 10 段; 生效于 SpellMod::TriggerAuraOnDeath
--   -> UnitScript::OnDamage (旧 Unit.cpp:922-963 的致死分支)
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_光环死亡触发` (
    `光环技能ID`            INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被观察的光环 spell ID; 主键',
    `冷却时间`              INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发冷却(毫秒)',
    `对攻击者施放技能ID`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '对攻击者施放的技能 ID; 0 表示不施放',
    `对攻击者施放技能几率`  FLOAT NOT NULL DEFAULT 0 COMMENT '对攻击者施放的几率(%)',
    `对自身施放技能ID`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '对自身施放的技能 ID; 0 表示不施放',
    `对自身施放技能几率`    FLOAT NOT NULL DEFAULT 0 COMMENT '对自身施放的几率(%)',
    `是否阻止死亡`          TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = 把这次致死伤害压到"刚好剩 1 点血"',
    PRIMARY KEY (`光环技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 光环持有者受致死伤害时的触发';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-11/12: `_技能_当学习时` / `_技能_当遗忘时`
--   (旧英文名 `_spellmod_on_learn` / `_spellmod_on_remove`)
-- 读取: SpellMod::Load 第 11/12 段; 生效于 SpellMod::RunSpellCommand
--   -> PlayerScript::OnPlayerLearnSpell / OnPlayerForgotSpell (旧 Player.cpp:4656 / 4678)
-- `GM命令组` 是一串核心 GM 命令(如 ".learn xxx .senditems ..."), 由 CustomCommand 逐条执行。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_当学习时` (
    `技能ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被监听的技能 ID; 主键',
    `GM命令组`      VARCHAR(255) NOT NULL DEFAULT '' COMMENT '学会该技能后要执行的核心 GM 命令串',
    PRIMARY KEY (`技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 学习技能时执行的命令';

CREATE TABLE IF NOT EXISTS `_技能_当遗忘时` (
    `技能ID`        INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '被监听的技能 ID; 主键',
    `GM命令组`      VARCHAR(255) NOT NULL DEFAULT '' COMMENT '遗忘该技能后要执行的核心 GM 命令串',
    PRIMARY KEY (`技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 遗忘技能时执行的命令';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-13: `_技能_骑术改变速度`  (旧英文名 `_spellmod_mount`)
-- 读取: SpellMod::Load 第 13 段; 生效于 spell_gen_mount_custom (SpellScript, 脚本名绑定在
--   world 库的 spell_script_names 表, 不在本文件范围内)。
-- 一行代表"一个基础坐骑技能 -> 按骑术等级替换成的坐骑技能"的映射组。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_骑术改变速度` (
    `主坐骑技能ID`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '基础坐骑技能 ID; 主键',
    `60速度坐骑技能ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '骑术 75(60% 速度)时替换成该坐骑技能; 0 表示不替换',
    `100速度坐骑技能ID`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '骑术 150(100% 速度)时替换成该坐骑技能',
    `150速度坐骑技能ID`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '骑术 225(150% 速度)时替换成该坐骑技能',
    `280速度坐骑技能ID`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '骑术 300(280% 速度)时替换成该坐骑技能',
    `310速度坐骑技能ID`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '骑术 375(310% 速度)时替换成该坐骑技能',
    PRIMARY KEY (`主坐骑技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 按骑术等级替换坐骑技能';

-- --------------------------------------------------------------------------------------------------
-- 序位 27-14: `_技能_目标限制`  (旧英文名 `_spellmod_target`; 旧核心从未读过另外的英文分支)
-- ★ 本模块不加载, 但仍建表。旧 SpellInfo::CusTargetMask 的数据源 ——
--   该字段在新核心**连声明都没有**, 在旧核心里也只有赋值、无任何消费者
--   (`HasCusTargetMask()` 与 `SPELL_CUS_TARGET_MASK_*` 全库只有定义、零调用)
--   ⇒ 属真死字段, 不迁移无行为差异; 建表仅为保证线上 dump 导入时表结构完整。
-- ==================================================================================================

CREATE TABLE IF NOT EXISTS `_技能_目标限制` (
    `技能ID`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '技能 ID; 主键',
    `目标掩码`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '旧核心写入 SpellInfo::CusTargetMask 的自定义目标掩码(新核心无该字段)',
    PRIMARY KEY (`技能ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat SpellMod: 技能自定义目标掩码(旧核心死字段, 未接线)';

-- --------------------------------------------------------------------------------------------------
-- ★ 不在本文件但在**本模块其它 SQL 文件**里的表:
--   `account_spells` —— 登录库(acore_auth)。旧核心自定义表(勘误: 并非上游内核表, 2026-09-17 修正),
--     DDL 见 `mod_zh_combat_auth.sql`, 需**单独导入 acore_auth**。本模块只读(SpellMod::Load 第 14 段)
--     与追加写(SpellMod::InsertAccountSpell)。
-- ==================================================================================================
