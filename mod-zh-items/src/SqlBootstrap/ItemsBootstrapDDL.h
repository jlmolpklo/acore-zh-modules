#ifndef ZHITEMS_BOOTSTRAP_DDL_H__
#define ZHITEMS_BOOTSTRAP_DDL_H__

#include <string>

// ==================================================================================================
// ⚠️ 本文件由 mod_zh_items_world.sql 自动生成 —— 禁止手工编辑
//
// 用途: SqlBootstrap 的**最后一级兜底**。运行时找不到 mod_zh_items_world.sql(exe 部署在源码树外
//   且未配 SourceDirectory)时, 用这份内嵌 DDL 建表, 保证起服必不因缺表 ABORT。
//
// ⚠️ 漂移警告: .sql 是权威, 内嵌副本只在文件缺失时启用。改了 .sql 的表结构后必须重新生成
//   本文件, 否则全新部署(无 .sql)会建出旧结构。运行时会在文件可用时自动比对两边表清单,
//   不一致 LOG_WARN 提醒重新生成。
//
// 为什么分块(CHUNKS 数组)而非单个大字面量: MSVC 对单个字符串字面量有 C2026 长度上限
//   (UTF-8 中文内容易触顶), 整体 DDL 拆成每块 8 条 CREATE TABLE 的多个字面量规避。
//
// 生成方式: 从 mod_zh_items_world.sql 提取全部 39 条 CREATE TABLE(引号感知切分 + '--'
//   注释剔除), 每块 8 条以 ";\n\n" 连接写入 CHUNKS; 运行时用 Join() 拼回完整 DDL。
// ==================================================================================================

namespace ItemsBootstrapDDL
{

inline char const* const CHUNKS[] =
{
R"sql(CREATE TABLE IF NOT EXISTS `_物品_商人购买` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '出售的物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买所需的需求模板 ID(0=无需求)',
    `商人ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '商人 creature_template.entry',
    `客户端位`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '客户端菜单中的位次(1 基)',
    `购买上限`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单次购买上限(0=用物品自身 BuyCount)',
    KEY `idx_物品_商人_位` (`物品ID`, `商人ID`, `客户端位`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '商人购买需求与上限(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_双甲` (
    `属性倍率`     FLOAT NOT NULL DEFAULT 1.0 COMMENT '双甲基础属性倍率',
    `附魔属性倍率` FLOAT NOT NULL DEFAULT 1.0 COMMENT '双甲附魔属性倍率',
    `是否可以取回` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=允许取回原物品'
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '双甲全局配置(ExtraEquipment)';

CREATE TABLE IF NOT EXISTS `_物品_双甲列表` (
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '可被双甲吸收的物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '双甲可吸收物品白名单(ExtraEquipment)';

CREATE TABLE IF NOT EXISTS `_装备_评分` (
    `编号` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '载体 ID: 物品/技能 ID 或隐藏物品 ID',
    `类型` VARCHAR(16) NOT NULL DEFAULT '' COMMENT '装备 / 技能 / 隐藏物品',
    `评分` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '评分值',
    PRIMARY KEY (`编号`, `类型`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '装备评分(GlobalScore)';

CREATE TABLE IF NOT EXISTS `_装备_套装` (
    `套装ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '套装 ID',
    `需求件数` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发该条说明所需件数',
    `技能1`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '件数达标时附加的技能',
    `技能2`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '件数达标时附加的技能',
    `技能3`    INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '件数达标时附加的技能',
    `说明`     TEXT DEFAULT NULL COMMENT '套装说明文本',
    KEY `idx_套装ID` (`套装ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '装备套装说明(ItemSet)';

CREATE TABLE IF NOT EXISTS `_装备_套装部件` (
    `套装ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属套装 ID',
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '部件物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '装备套装部件映射(ItemSet)';

CREATE TABLE IF NOT EXISTS `_物品_附魔提取与覆盖` (
    `物品ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `是否可以提取附魔` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=可被提取附魔',
    `是否可以覆盖附魔` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=可被覆盖附魔',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔提取与覆盖白名单(RandomEnchant)';

CREATE TABLE IF NOT EXISTS `_物品_自带附魔` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的附魔组模板 ID',
    `附魔位置`     TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '附魔槽位',
    `自带附魔几率` FLOAT NOT NULL DEFAULT 0 COMMENT '掷中该附魔位的几率(%)',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '自带附魔配置(ItemMod)';)sql",
R"sql(CREATE TABLE IF NOT EXISTS `_模板_附魔组` (
    `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '附魔组模板 ID',
    `附魔ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '候选附魔 ID',
    `抽取几率`     FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_附魔组模板ID` (`附魔组模板ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔组候选表(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_当购买时` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '购买所需的需求模板 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品购买需求(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_当装备时` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '装备所需的需求模板 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品装备需求(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_当售卖时` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '卖出后发放的奖励模板 ID',
    `获得奖励几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '发放奖励的几率(1-100)',
    `GM命令组`     TEXT DEFAULT NULL COMMENT '卖出后执行的命令组',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品售卖效果(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_当使用时` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用所需的需求模板 ID',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后发放的奖励模板 ID',
    `获得奖励几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '发放奖励的几率(1-100)',
    `GM命令组`     TEXT DEFAULT NULL COMMENT '使用后执行的命令组',
    `触发技能ID1`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后触发的技能 1',
    `触发技能ID2`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后触发的技能 2',
    `触发技能ID3`  INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '使用后触发的技能 3',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品使用效果(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_额外描述` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `额外描述`     TEXT DEFAULT NULL COMMENT '普通难度下追加的物品描述',
    `英雄模式文本` TEXT DEFAULT NULL COMMENT '英雄模式下追加的物品描述',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品额外描述(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_几率宝石` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '宝石物品 ID',
    `类型`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '作用类型, 见 RateStoneTypes',
    `提高成功几率` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '持有时提高的成功几率(%)',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '几率宝石配置(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_解除绑定` (
    `物品ID`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '解绑消耗的需求模板 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品解绑消耗(ItemMod)';)sql",
R"sql(CREATE TABLE IF NOT EXISTS `_物品_移除宝石` (
    `宝石物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '要摘除的宝石物品 ID',
    `需求模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '摘除消耗的需求模板 ID',
    `成功几率`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '摘除成功几率(%)',
    KEY `idx_宝石物品ID` (`宝石物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '宝石摘除配置(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_升级` (
    `物品ID`                 INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '原物品 ID',
    `升级后物品ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '成功后获得的物品 ID',
    `需求模板ID`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级消耗的需求模板 ID',
    `成功几率`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级成功几率(%)',
    `升级方式`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '0=升级 1=强化',
    `失败时奖励模板ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '失败时发放的奖励模板 ID',
    `失败时是否摧毁原物品`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=失败时摧毁原物品',
    `升级后是否保留附魔效果` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=升级后保留原有附魔',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品升级与强化(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_强化` (
    `附魔ID`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '本条附魔 ID',
    `上级附魔ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '前置附魔 ID(0=无前置)',
    `需求模板ID`           INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '强化消耗的需求模板 ID',
    `移除时附魔奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '移除该附魔时返还的奖励模板 ID',
    `菜单文本`             TEXT DEFAULT NULL COMMENT '菜单中显示的附魔名',
    `成功几率`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '强化成功几率(%)',
    `物品类型掩码`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '可强化物品类型掩码, 见 ITEM_MASK',
    `分组掩码`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '分组掩码',
    `职业掩码`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '可强化的职业掩码',
    KEY `idx_附魔ID` (`附魔ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔强化链(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_宝石上限` (
    `宝石物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '宝石物品 ID',
    `数量上限`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '全身最多可镶嵌的数量',
    KEY `idx_宝石物品ID` (`宝石物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '宝石镶嵌上限(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_刷新附魔` (
    `物品ID`                   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `附魔组模板ID`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '刷新时抽取的附魔组模板 ID',
    `需求模板ID`               INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '刷新消耗的需求模板 ID',
    `附魔位置`                 TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '目标附魔槽位',
    `菜单文本`                 TEXT DEFAULT NULL COMMENT '鉴定菜单说明文本',
    `是否需要当前位置有附魔`   TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1=仅当该槽位已有附魔时才允许刷新',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '附魔刷新(鉴定)配置(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_背包中获得属性` (
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '放在背包/银行中即生效的物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '背包内生效物品(GS 计分用)';

CREATE TABLE IF NOT EXISTS `_物品_徽章掉落方式` (
    `物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '按"徽章类"处理的物品 ID',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '徽章类物品清单(ItemMod)';

CREATE TABLE IF NOT EXISTS `_物品_每日上限` (
    `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 ID',
    `每日上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '每角色每日最多可获得数量',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '物品每日获得上限(ItemMod)';)sql",
R"sql(CREATE TABLE IF NOT EXISTS `_物品_无补丁主表` (
    `物品ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 entry',
    `属性数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '随机属性条数(上限 MAX_ITEM_PROTO_STATS)',
    `技能数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '随机技能条数(上限 MAX_ITEM_PROTO_SPELLS)',
    `最小伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害下限',
    `最小伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害上限',
    `最大伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害下限',
    `最大伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害上限',
    `最小攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度下限(毫秒)',
    `最大攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度上限(毫秒)',
    `源组索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的源物品组(0=用本行 物品ID 自身作源)',
    `技能组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的技能组',
    `属性组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的属性组',
    `等级索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的等级成长组',
    `品质`         INT NOT NULL DEFAULT 0 COMMENT '生成品质; 负值=以本物品为模板改造, 非负=以源物品为模板',
    `物品等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '生成物品等级',
    `后缀`         VARCHAR(128) NOT NULL DEFAULT '' COMMENT '追加在物品名后的后缀',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品生成规则(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁源物品` (
    `源组索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '源物品组 ID',
    `源物品ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '候选源物品 entry(提供模型/图标/部位)',
    `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_源组索引` (`源组索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品源物品池(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁技能` (
    `技能组索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '技能组 ID',
    `技能ID`       INT NOT NULL DEFAULT 0 COMMENT 'Spell.dbc 技能 ID',
    `触发类型`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ItemSpelltriggerType',
    `充能次数`     INT NOT NULL DEFAULT 0 COMMENT '充能次数',
    `每分钟触发率` FLOAT NOT NULL DEFAULT 0 COMMENT 'PPM(每分钟触发次数)',
    `冷却`         INT NOT NULL DEFAULT 0 COMMENT '自身冷却(毫秒), 可负',
    `技能类别`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'SpellCategory.dbc ID',
    `类别冷却`     INT NOT NULL DEFAULT 0 COMMENT '类别共享冷却(毫秒), 可负',
    `概率`         FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_技能组索引` (`技能组索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品技能池(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁属性` (
    `属性组索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '属性组 ID',
    `属性类型`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `最小值`     INT NOT NULL DEFAULT 0 COMMENT '随机区间下限, 可负',
    `最大值`     INT NOT NULL DEFAULT 0 COMMENT '随机区间上限, 可负',
    `概率`       FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_属性组索引` (`属性组索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品属性池(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁属性前缀` (
    `属性类型` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `前缀`     VARCHAR(128) NOT NULL DEFAULT '' COMMENT '命中该属性时加在物品名前的词',
    KEY `idx_属性类型` (`属性类型`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品属性前缀(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁等级` (
    `等级`             TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '当前等级',
    `需求模板ID`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级到下一级消耗的需求模板 ID',
    `概率`             FLOAT NOT NULL DEFAULT 0 COMMENT '升级成功率',
    `技能组索引`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加技能的组 ID',
    `追加技能数`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加的技能条数',
    `属性组索引`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加属性的组 ID',
    `追加属性数`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时追加的属性条数',
    `等级属性修正索引` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的等级属性修正组',
    `伤害计算方式`     VARCHAR(16) NOT NULL DEFAULT '' COMMENT '中文列值: 加值=在基础伤害上叠加, 其他=按倍率乘算',
    `伤害数值`         FLOAT NOT NULL DEFAULT 0 COMMENT '叠加值或倍率, 由 伤害计算方式 决定',
    `后缀`             VARCHAR(128) NOT NULL DEFAULT '' COMMENT '升级后替换物品名后缀',
    `物品等级`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级后物品等级',
    `品质`             INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级后品质',
    `等级索引`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属等级成长组',
    `附魔索引`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级时施加的附魔组',
    KEY `idx_等级索引` (`等级索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品等级成长(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁等级属性修正` (
    `等级属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '修正组 ID',
    `属性类型`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `修正方式`         VARCHAR(16) NOT NULL DEFAULT '' COMMENT '中文列值: 加值=加算, 其他=乘算',
    `数值`             FLOAT NOT NULL DEFAULT 0 COMMENT '加算值或倍率, 由 修正方式 决定',
    KEY `idx_等级属性修正索引` (`等级属性修正索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品等级属性修正(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁光环` (
    `等级索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '所属等级成长组',
    `等级`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '等级',
    `数量`       INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '需要数量',
    `奖励模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '达标后发放的奖励模板 ID',
    `光环1`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 1',
    `光环2`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 2',
    `光环3`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 3',
    `光环4`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 4',
    `光环5`      INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '条件光环 5',
    KEY `idx_等级索引` (`等级索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品等级光环(NoPatchItem)';)sql",
R"sql(CREATE TABLE IF NOT EXISTS `_物品_无补丁升级等级` (
    `物品ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '物品 entry',
    `目标等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '升级后达到的等级',
    `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT '掷中该目标等级的权重',
    KEY `idx_物品ID` (`物品ID`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品升级目标等级(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁合成` (
    `源模板索引`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '源物品等级索引',
    `目标模板索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '合成后达到的等级索引',
    `需求等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '触发合成所需的等级',
    `奖励模板ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '合成后发放的奖励模板 ID',
    KEY `idx_源模板索引` (`源模板索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品合成规则(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁地图` (
    `地图ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '地图 ID',
    `难度`     TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'Difficulty 枚举',
    `挑战等级` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '挑战层数, 由 sCF->GetMapChallengeLevel(map) 提供',
    `模板索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '掷中后使用的模板索引',
    `概率`     FLOAT NOT NULL DEFAULT 0 COMMENT '组内抽取权重',
    KEY `idx_地图_难度` (`地图ID`, `难度`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图掉落规则(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁地图模板` (
    `模板索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '模板 ID',
    `品质`         INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '生成品质',
    `物品等级`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '生成物品等级',
    `附魔索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的地图附魔组',
    `后缀`         VARCHAR(128) NOT NULL DEFAULT '' COMMENT '物品名后缀',
    `等级索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的等级成长组',
    `属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的属性修正组',
    `属性追加数据` TEXT DEFAULT NULL COMMENT '格式 类型,值#类型,值; 在原有属性上叠加',
    `属性覆盖数据` TEXT DEFAULT NULL COMMENT '格式 类型,值#类型,值; 覆盖同类型属性',
    `技能组索引`   INT NOT NULL DEFAULT 0 COMMENT '引用的技能组, 可负',
    `技能数量`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '随机技能条数',
    `武器索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的地图武器参数组',
    `出售奖励ID`   INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '出售该物品时发放的奖励模板 ID',
    `前缀`         VARCHAR(128) NOT NULL DEFAULT '' COMMENT '物品名前缀',
    KEY `idx_模板索引` (`模板索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图模板(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁地图属性修正` (
    `属性修正索引` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '修正组 ID',
    `属性类型`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ITEM_MOD_*',
    `最小值`       FLOAT NOT NULL DEFAULT 0 COMMENT '倍率区间下限',
    `最大值`       FLOAT NOT NULL DEFAULT 0 COMMENT '倍率区间上限',
    KEY `idx_属性修正索引` (`属性修正索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图属性修正(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁地图附魔` (
    `附魔索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '附魔组 ID',
    `槽位`         TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '目标附魔槽位',
    `附魔组模板ID` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '引用的 _模板_附魔组 模板 ID',
    KEY `idx_附魔索引` (`附魔索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图附魔(NoPatchItem)';

CREATE TABLE IF NOT EXISTS `_物品_无补丁地图武器` (
    `武器索引`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器参数组 ID',
    `子类别`       TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'ItemSubClass, 按武器类别匹配',
    `最小伤害倍率` FLOAT NOT NULL DEFAULT 0 COMMENT '最小伤害倍率',
    `最大伤害倍率` FLOAT NOT NULL DEFAULT 0 COMMENT '最大伤害倍率',
    `最小伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害下限',
    `最小伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最小伤害上限',
    `最大伤害下限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害下限',
    `最大伤害上限` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '单手最大伤害上限',
    `最小攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度下限(毫秒)',
    `最大攻速`     INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '武器速度上限(毫秒)',
    KEY `idx_武器索引` (`武器索引`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '无补丁物品地图武器参数(NoPatchItem)';)sql",
};

// 拼接全部分块, 返回完整 DDL(仅 CREATE TABLE, 分号结尾, 与运行时切分逻辑兼容)
inline std::string Join()
{
    std::string result;
    for (char const* chunk : CHUNKS)
        result += chunk;
    return result;
}

}

#endif // ZHITEMS_BOOTSTRAP_DDL_H__
