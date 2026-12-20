#ifndef MODZH_COMBAT_CREATUREMOD_H__
#define MODZH_COMBAT_CREATUREMOD_H__

#include <mutex>
#include <unordered_map>
#include <vector>

#include "CommonFunc.h" // CreatureExtraModData —— 地图级(序位 43 MapMod)的中立数据块
#include "Define.h"
#include "ObjectGuid.h"

class Creature;
class Loot;
class Player;
class Unit;

struct LootStore;

// ==================================================================================================
// 生物属性调整 (CreatureMod) —— 序位 26
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/UnitMod/CreatureMod/ (.h 44 + .cpp 215)
//
// 玩法: 按 `生物模板ID` 配一行, 覆写该生物的一整套属性(等级/血量/伤害/护甲/抗性/攻击间隔)并附加
//   额外掉落、击杀奖励、击杀全服公告、脱战重置距离。旧核心把 20 个 `C_xxx` 字段挂在 Creature 上,
//   本模块改为自管(按生物 GUID 缓存命中的配置行), 不往 Creature 上加任何新字段。
//
// --------------------------------------------------------------------------------------------------
// 数据表 (世界库)
//
//   `_属性调整_生物`  28 列, 每行一个生物模板; 列顺序必须与 CreatureMod::Load 的 SELECT 一致
//                     匹配键 = 生物ID + 副本挑战等级 + 难度
//
// --------------------------------------------------------------------------------------------------
// ★ 与"地图级"配置(`_属性调整_地图`, B5 序位 43 MapMod)的关系 —— 2026-09-18 补
//
//   旧核心那两个写入方共用同一批 `C_xxx` 字段, 调用顺序固定(旧 Creature.cpp:484/1690):
//       Creature::UpdateEntry / Creature::Respawn
//           -> sMapMod->SetMod(creature)      // 地图级(B5 序位 43)
//           -> sCreatureMod->SetMod(creature) // 生物级(本序位), 无条件覆写全部字段
//   ⇒ 两级都命中时**生物级整行覆盖地图级整行**。
//   新架构下两张配置表分属 mod-zh-instance / mod-zh-combat, 领域模块禁止互相 #include
//   ⇒ 由 mod-zh-base 的 `sCF->GetCreatureExtraModData()` 做中立接缝, 本模块在"生物级没命中"
//   时消费它(见 ResolveTemplate)。MapMod 未启用(未注册提供器)时, 行为与"只有生物级"一致。
// --------------------------------------------------------------------------------------------------
// ★ 与旧核心的差异 (核心零改动下的等价替代, 逐条见 CreatureModHooks.cpp 文件头)
//
//   旧核心在 10 处读取 `C_xxx` 字段, 新核心的落点分三类:
//     (A) 精确钩子     —— 等级(`OnBeforeCreatureSelectLevel` 的 level 是**引用**, 可直接改)
//     (B) 伤害钩子     —— 近战伤害 / 法术伤害 / 治疗 / 减伤, 数值等价但时机在抗性结算之前
//     (C) 生成后覆写   —— 血量 / 护甲 / 抗性 / 攻击间隔, 在 `OnCreatureSelectLevel` 里补写
//
//   [已知差异] ~~`副本挑战等级`(challengeLv) 是旧核心给 Map 加的自定义字段, 新核心没有, 本模块按 0 处理~~
//   → ✅ **2026-09-19 已闭环**: 新核心仍无该字段, 但值已由 **mod-zh-base 的中立注册表**接回来 ——
//   `sCF->GetMapChallengeLevel(Map*)`(B5 序位 46 Challenge 注册, 未注册时返回 0)。
//   `ResolveTemplate` 已改读它 ⇒ 表里 `副本挑战等级 != 0` 的行现在会正常命中。
//   ⚠️ 关掉 Challenge 模块 ⇒ 提供器未注册 ⇒ 恒返回 0 ⇒ 行为与迁移前完全一致。
//   [已知差异] `是否加载原掉落`(SrcLoot = false) 需要"阻止原掉落表加载", 而新核心的掉落钩子是
//   `After`(加载完成后才触发), 无法阻止 ⇒ 该项不生效, 只实现"额外掉落"。
// ==================================================================================================

// 旧 CreatureMod.h 的 MAX_CUSTOM_LOOT_COUNT
constexpr uint8 MAX_CUSTOM_LOOT_COUNT = 5;

struct CreatureModTemplate
{
    uint32 entry          = 0;
    uint32 challengeLv    = 0;
    uint32 diff           = 0;

    uint8  level          = 0;      // 0 = 不覆写
    uint32 health         = 0;      // 0 = 不覆写
    // ★ 生命值倍率: 旧核心的 `C_HpMod`。⚠️ `_属性调整_生物`(生物级)**没有这一列**(旧 SetMod 恒写 1)
    //   ⇒ 生物级命中时恒为 1.0f; 只有**地图级**(经 `FromExtra` 从 `CreatureExtraModData::hpMod` 搬过来)
    //   才会是别的值。`ApplyOnSelectLevel` 必须把它乘上去, 否则地图级配的倍率被静默丢掉。
    float  hpMod          = 1.0f;
    float  meleeDmg       = 0.0f;   // > 0 覆写伤害值; < 0 按倍率; 0 = 不生效
    float  spellDmgMod    = 1.0f;
    float  healMod        = 1.0f;
    float  reduceDmgPct   = 0.0f;
    int32  resistance     = -1;     // -1 = 不覆写
    int32  armor          = -1;     // -1 = 不覆写
    uint32 attackTime     = 0;      // 0 = 不覆写
    float  resetDistance  = 0.0f;

    uint32 killRewId         = 0;
    float  killRewChance     = 0.0f;
    uint32 killGroupRewId    = 0;
    float  killGroupRewChance = 0.0f;
    bool   killAnnounce      = false;
    int32  killRewGameObject = 0;

    uint32 lootId[MAX_CUSTOM_LOOT_COUNT] = { };
    bool   srcLoot = true;

    // 旧核心这两个字段分别对应 Rank / Talisman 模块。新架构禁止领域模块互相 #include,
    // 故本模块只负责"给谁"(遍历队伍 + 距离判定), 数值与落库交给 framework 的 sRew 注册表
    // (法宝值由序位 36 Talisman 注册, 自定义等级值由序位 40 Rank 注册; 未注册则静默跳过)。
    int32  addRankValue      = 0;
    int32  addTalismanValue  = 0;

    // 旧 `RandSpellGroupId`: 全库无读取点(旧核心也没有), 按"死代码保留"处理
    uint32 randSpellGroupId  = 0;
};

class CreatureMod
{
public:
    static CreatureMod* instance()
    {
        static CreatureMod instance;
        return &instance;
    }

    // 从 `_属性调整_生物` 装载配置。
    // 挂载点: `WorldScript::OnLoadCustomDatabaseTable`(启动) + `WorldScript::OnAfterConfigLoad(reload=true)`
    //         (`.reload config`) —— 表已改为双缓冲, 可安全在运行期重跑(见 CreatureMod.cpp)。
    void Load();

    // (A) 等级: 直接改引用, 0 表示不覆写
    void ModifyLevel(Creature* creature, uint8& level);

    // (C) 生成后覆写: 血量 / 护甲 / 抗性 / 攻击间隔 / 脱战重置距离
    void ApplyOnSelectLevel(Creature* creature);

    // 生物离开世界: 丢弃缓存
    void ForgetCreature(ObjectGuid const& guid);

    // (B) 伤害 / 治疗结算 (attacker 或 victim 是生物时生效)
    void ModifyMeleeDamage(Unit* attacker, Unit* victim, uint32& damage);
    void ModifySpellDamage(Unit* attacker, Unit* victim, int32& damage);
    void ModifyHeal(Unit* healer, Unit* target, uint32& heal);
    void ModifyDamageTaken(Unit* victim, uint32& damage);

    // 击杀: 召唤物体 / 奖励 / 全服公告
    void OnCreatureKill(Player* killer, Creature* killed);

    // 额外掉落(挂 MiscScript::OnAfterLootTemplateProcess)
    void OnAfterLootTemplateProcess(Player* lootOwner, Loot* loot, LootStore const& store, uint16 lootMode);

    // 供序位 24 AntiCheat 查询的脱战重置距离
    float GetResetDistance(Creature* creature) const;

private:
    // 旧 `FindTemplate`(只认生物级配置)—— 现在改为"生物级优先, 没命中就退回地图级"。
    //
    // 为什么需要这一步: 旧核心有**两个**写入方共写同一批 `C_xxx` 字段 ——
    //   `_属性调整_地图`(地图级, B5 序位 43 MapMod) 与 `_属性调整_生物`(生物级, 本序位)。
    // 旧核心的调用顺序是 `sMapMod->SetMod()` → `sCreatureMod->SetMod()`, 后者**无条件覆写全部
    // 字段** ⇒ 两级都命中时"生物级整行覆盖地图级整行"。
    // 新架构下两个配置表分属 mod-zh-instance / mod-zh-combat, 且领域模块禁止互相 #include
    // ⇒ 由 mod-zh-base 的 `sCF->GetCreatureExtraModData()` 做中立接缝; 本函数在此实现"优先级"。
    // 未注册提供器(MapMod 未启用)时等价于旧行为"只有生物级"。
    bool ResolveTemplate(Creature* creature, CreatureModTemplate& out) const;

    // 生物 GUID -> 生效的配置行(在 ApplyOnSelectLevel 时建立)
    //   ⚠️ 存**值**不存指针: 地图级配置行由别的模块拥有, 指针会跨模块悬空。
    //      本结构体是 POD + 定长数组, 拷贝成本可忽略。
    std::unordered_map<ObjectGuid, CreatureModTemplate> _applied;
    mutable std::mutex                                  _mutex;

    // ★ 2026-09-28: 配置表已从本类**移出** —— 改为 `CreatureMod.cpp` 匿名命名空间里的
    //   "原子换指针 + 旧表永不释放"双缓冲(`CreatureModTableRef()`)。
    //
    //   移出前是:
    //     std::vector<CreatureModTemplate> _templates;   // `_属性调整_生物` 全表
    //   ⇒ 它**无锁**, 而读者 `ResolveTemplate()` 跑在**地图线程**的生成路径上
    //     (`OnBeforeCreatureSelectLevel` / `OnCreatureSelectLevel` / `OnAllCreatureUpdate`)。
    //   补回 `OnAfterConfigLoad(bool reload)` 后, `Load()` 会在运行期重跑 ⇒ 就地 `clear()` 旧表
    //   = 在别的线程遍历时销毁容器 = **UB**。双缓冲后读者只做一次 `acquire` load, **零阻塞**。
    //
    //   ⚠️ 本双缓冲**只**覆盖"装载后不可变"的配置表; `_applied`(按生物 GUID 缓存的生效行,
    //      运行期由地图线程与脱战/移除并发写)是**真·可变状态**, 仍由 `_mutex` 保护, **不变**。
};

#define sCreatureMod CreatureMod::instance()

#endif // MODZH_COMBAT_CREATUREMOD_H__
