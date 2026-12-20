#include "CreatureMod.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "AntiCheat.h"
#include "Chat.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "GameEventMgr.h"
#include "Group.h"
#include "Log.h"
#include "LootMgr.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "Reward.h"
#include "SharedDefines.h"
#include "Unit.h"

// ==================================================================================================
// 生物属性调整 (CreatureMod) —— 序位 26, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/UnitMod/CreatureMod/CreatureMod.cpp
//
// 与旧实现的差异:
//   1) 表名只保留中文分支;
//   2) 旧核心把 20 个 `C_xxx` 字段挂在 Creature 上, 本模块改为按生物 GUID 缓存命中的配置行;
//   3) `副本挑战等级` 改由 **mod-zh-base 的中立注册表**提供(`sCF->GetMapChallengeLevel`, 序位 46 注册;
//      未注册时返回 0) —— 见 CreatureMod.h [已知差异] 与 ResolveTemplate 的注释;
//   4) 击杀奖励里的 Rank / Talisman 两项不再直调领域模块(旧核心 `sRank->Update` /
//      `sTalisman->AddTalismanValue`), 改走 framework 的 sRew 注册表, 见 OnCreatureKill 内说明。
// ==================================================================================================

namespace
{
    // 击杀公告文本。旧核心从字符串表 `sString->GetText(STR_KILL_CREATRE)` 取,
    // 字符串表模块尚未迁移, 这里先用等价的内置文本(颜色码与旧核心一致)。
    // TODO(字符串表模块迁移后): 改回从字符串表读取。
    constexpr char const* KILL_ANNOUNCE_SOLO  = "|cFFFFFC00[击杀]|r {} 击败了 {}";
    constexpr char const* KILL_ANNOUNCE_GROUP = "|cFFFFFC00[击杀]|r {} 的队伍击败了 {}";

    // 队伍奖励的生效距离(旧 CreatureKillRew 里硬编码的 200 码)
    constexpr float GROUP_REWARD_DISTANCE = 200.0f;

    // 旧核心两处 SetMod 各自都写了一遍的排除项, 逐字保留: 1964(旧核心硬编码) / 守卫 / 猎人宠物 / 图腾
    bool IsModifiableCreature(Creature* creature)
    {
        return creature && creature->GetMap() &&
               creature->GetEntry() != 1964 &&
               !creature->IsGuardian() && !creature->IsHunterPet() && !creature->IsTotem();
    }

    // 地图级数据块(B5 序位 43 的中立数据) -> 本模块的配置结构。
    // 字段一一对应; 地图级没有"脱战重置距离"这个概念, 保持 0 = 不生效(旧核心地图级也不写 C_ResetDistance)。
    CreatureModTemplate FromExtra(CreatureExtraModData const& extra)
    {
        static_assert(MAX_CUSTOM_LOOT_COUNT == CREATURE_EXTRA_LOOT_COUNT,
                      "生物级与地图级的掉落列数必须一致");

        CreatureModTemplate temp;
        temp.level               = extra.level;
        temp.health              = extra.health;
        // ★ 地图级独有的 `生命值倍率`(旧 `C_HpMod`)—— 生物级表没有这一列, 只有这条路能带过来,
        //   漏了就是"地图级配的倍率被静默丢掉"(ApplyOnSelectLevel 会乘它)。
        temp.hpMod               = extra.hpMod;
        temp.meleeDmg            = extra.meleeDmg;
        temp.spellDmgMod         = extra.spellDmgMod;
        temp.healMod             = extra.healMod;
        temp.reduceDmgPct        = extra.reduceDmgPct;
        temp.resistance          = extra.resistance;
        temp.armor               = extra.armor;
        temp.attackTime          = extra.attackTime;
        temp.srcLoot             = extra.srcLoot;
        temp.killRewId           = extra.killRewId;
        temp.killRewChance       = extra.killRewChance;
        temp.killGroupRewId      = extra.killGroupRewId;
        temp.killGroupRewChance  = extra.killGroupRewChance;
        temp.killAnnounce        = extra.killAnnounce;
        temp.killRewGameObject   = int32(extra.killRewGameObject);
        temp.addRankValue        = extra.addRankValue;
        temp.addTalismanValue    = extra.addTalismanValue;
        temp.randSpellGroupId    = extra.randSpellGroupId;

        for (uint8 i = 0; i < MAX_CUSTOM_LOOT_COUNT; ++i)
            temp.lootId[i] = extra.lootId[i];

        return temp;
    }

    // ----------------------------------------------------------------------------------------------
    // ★★ 2026-09-28: 配置表 —— RCU-lite 双缓冲("原子换指针 + 旧表永不释放")
    //
    //   原实现: `CreatureMod` 的私有成员 `_templates`, **无锁**。
    //   其安全前提是"只有一个装载阶段, 且它在所有地图线程起来之前"; 本序位补回
    //   `OnAfterConfigLoad(bool reload)` 后该前提失效:
    //     * 写者: `Load()`(世界更新线程, `.reload config` 时可在地图线程运行期跑)
    //     * 读者: `ResolveTemplate()`(`for (... : _templates)` 线性扫描) ← `ModifyLevel()` /
    //             `ApplyOnSelectLevel()` —— 都在**地图线程**的生物生成路径上
    //             (`OnBeforeCreatureSelectLevel` / `OnCreatureSelectLevel`), 且 `_mutex` **不**保护它。
    //   ⇒ 运行期 `clear()` = 在别的线程遍历时销毁容器 = UB。
    //
    //   ★ 为什么用双缓冲而不是加锁: 读者在**每次生物生成**上(开怪/刷怪/副本重生, 高频),
    //     持锁会把 9 个地图线程串起来。双缓冲让读者只做一次 `acquire` load ⇒ **零阻塞**。
    //   ★ 旧表进"墓地"**永不释放** —— 理由同 CharMod(读者可能持有表内引用/迭代器跨越 swap),
    //     且本序位 `ResolveTemplate()` 是**线性扫描**(非一次性 find), 表越大跨越窗口越宽。
    //   ★ 与 `_applied` 的关系: `_applied` 是**真·运行期可变状态**(地图线程写、`ForgetCreature` 删),
    //     仍由 `_mutex` 保护, **不变**。本双缓冲只覆盖"装载后不可变"的配置表。
    //   ★ `ResolveTemplate()` 里 `sCF->GetMapChallengeLevel()` 会取 Challenge 自己的 `_stateMutex`
    //     ⇒ 必须在任何锁之外取值(house style: 两把锁不嵌套)。双缓冲天然满足: 读者**完全不加锁**。
    // ----------------------------------------------------------------------------------------------
    using CreatureModTable = std::vector<CreatureModTemplate>;

    std::atomic<CreatureModTable*>                  g_creatureModTable{ nullptr };
    std::vector<std::unique_ptr<CreatureModTable>>  g_creatureModGraveyard;   // ★ 旧表永不释放
    std::mutex                                      g_creatureModLoadMutex;   // 只串行化 Load() 自身
    CreatureModTable const                          g_creatureModEmpty;       // 兜底(尚未装载时)

    // 取当前表引用。**每个函数只取一次**并存入局部名(原成员 `_templates` 的替身) ——
    // 线性扫描尤其要如此: 若每轮循环都重新取值, swap 恰好发生在两轮之间会得到**两张表拼起来**的结果。
    CreatureModTable const& CreatureModTableRef()
    {
        CreatureModTable const* table = g_creatureModTable.load(std::memory_order_acquire);
        return table ? *table : g_creatureModEmpty;
    }
}

void CreatureMod::Load()
{
    // ★ 2026-09-28: 本函数现已可在运行期重跑(补回了 `OnAfterConfigLoad(bool reload)` 钩子),
    //   故改为"**先在私有表上填满 → 最后一步原子发布**" —— 不再就地 `clear()` 旧表。
    //   好处之一: 重载期间地图线程读到的是**上一版完整配置**, 而不是"空表窗口"。
    std::lock_guard<std::mutex> guard(g_creatureModLoadMutex);

    auto templates = std::make_unique<CreatureModTable>();

    if (QueryResult result = WorldDatabase.Query(
        //     0       1     2       3               4             5
        "SELECT 生物ID,等级,生命值,物理伤害值或倍率,法术伤害倍率,治疗效果倍率,"
        //     6           7       8             9             10
        "减伤百分比,抗性值,击杀奖励模板ID,击杀奖励几率,击杀是否全服提示,"
        //     11      12          13                14              15        16        17
        "护甲值,攻击间隔,离开原位置重置距离,击杀奖励法宝值,掉落ID1,掉落ID2,掉落ID3,"
        //     18        19        20                21                  22
        "掉落ID4,掉落ID5,队伍击杀奖励模板ID,队伍击杀奖励几率,击杀奖励自定义等级值,"
        //     23              24              25              26                  27
        "击杀召唤物体ID,副本挑战等级,是否加载原掉落,随机技能组模板ID,难度 FROM _属性调整_生物"))
    {
        do
        {
            Field* fields = result->Fetch();

            CreatureModTemplate temp;
            temp.entry        = fields[0].Get<uint32>();
            temp.level        = fields[1].Get<uint8>();
            temp.health       = fields[2].Get<uint32>();
            temp.meleeDmg     = fields[3].Get<float>();
            temp.spellDmgMod  = fields[4].Get<float>();
            temp.healMod      = fields[5].Get<float>();

            temp.reduceDmgPct = fields[6].Get<float>();
            temp.resistance   = fields[7].Get<int32>();
            temp.killRewId    = fields[8].Get<uint32>();
            temp.killRewChance = fields[9].Get<float>();
            temp.killAnnounce = fields[10].Get<bool>();

            temp.armor        = fields[11].Get<int32>();
            temp.attackTime   = fields[12].Get<uint32>();
            temp.resetDistance = fields[13].Get<float>();
            temp.addTalismanValue = fields[14].Get<int32>();

            for (uint8 i = 0; i < MAX_CUSTOM_LOOT_COUNT; ++i)
                temp.lootId[i] = fields[15 + i].Get<uint32>();

            temp.killGroupRewId      = fields[20].Get<uint32>();
            temp.killGroupRewChance  = fields[21].Get<float>();
            temp.addRankValue        = fields[22].Get<int32>();
            temp.killRewGameObject   = fields[23].Get<int32>();
            temp.challengeLv         = fields[24].Get<uint32>();
            temp.srcLoot             = fields[25].Get<bool>();
            temp.randSpellGroupId    = fields[26].Get<uint32>();
            temp.diff                = fields[27].Get<uint32>();

            templates->push_back(temp);
        } while (result->NextRow());
    }
    else
        // ⚠️ 本分支**只在"表存在但 0 行"时**才会走到 —— 表**不存在**时 `MySQLConnection::_HandleMySQLErrno`
        //   对 `ER_NO_SUCH_TABLE` 会 `LOG_FATAL + ABORT()` **直接终止进程**(2026-09-22 定案) ⇒ worldserver 起不来。
        LOG_INFO("server.loading", ">> `_属性调整_生物` 表内无数据, 序位 26 CreatureMod 不生效。");

    uint32 const templateCount = uint32(templates->size());

    // ★ `store(release)` 必须是最后一步, 且**先填满再发布** —— 发布后该表即不可变(读者只 acquire load)。
    g_creatureModTable.store(templates.get(), std::memory_order_release);
    g_creatureModGraveyard.emplace_back(std::move(templates));   // 交给墓地, 永不释放

    // ⚠️ 这里**刻意不清** `_applied`(与 CharMod 清 `_snapshots` 的做法不同, 理由如下):
    //   `_applied` 是"按生物 GUID 缓存**已生效**的配置行", 只在 `OnCreatureSelectLevel` 时写入;
    //   它没有周期性重算路径(CharMod 的 `PeriodicApply` 有), 清掉 = **已经在场的生物立刻失去全部修正**
    //   (血量/伤害/掉落全回到未配置状态), 直到它重生/重选等级才恢复 —— 这是相对旧核心的**行为倒退**:
    //   旧核心把 `C_xxx` 字段挂在 Creature 上, `.reload config` 也不会改变已生成生物的属性。
    //   ⇒ 保留缓存 = 与旧核心一致: 新配置对**新生成**的生物生效, 已生成的沿用旧配置。
    //   (安全性已核实: `_applied` 的全部 6 处读者都是 `find()` + 优雅兜底, 清与不清都不会崩。)

    LOG_INFO("server.loading", ">> 已装载 {} 条生物属性调整。", templateCount);
}

// --------------------------------------------------------------------------------------------------
// 配置行解析: 生物级(`_属性调整_生物`)优先; 没命中就退回地图级(序位 43 MapMod 经 sCF 注册)
//
// 旧核心两级都写同一批 `C_xxx` 字段, 而 `sMapMod->SetMod` 先跑、`sCreatureMod->SetMod` 后跑且
// **无条件覆写全部字段** ⇒ 生物级整行覆盖地图级整行。这里用"先问生物级, 没命中才问地图级"
// 表达同一优先级(见 CreatureMod.h 的"与地图级配置的关系")。
// --------------------------------------------------------------------------------------------------
bool CreatureMod::ResolveTemplate(Creature* creature, CreatureModTemplate& out) const
{
    // 排除项对**两级**都生效(旧核心两处 SetMod 各自都写了同一段排除)
    if (!IsModifiableCreature(creature))
        return false;

    uint32 const entry = creature->GetEntry();

    // 旧核心的 `creature->GetMap()->challengeLv` —— 新核心没有这个自定义字段, 改走 mod-zh-base 的
    // 中立注册表(由 B5 序位 46 Challenge 注册; 未注册时返回 0 ⇒ 关掉 Challenge = 回到迁移前行为)。
    // ⚠️ 取值在任何锁之外: Challenge 内部要取它自己的 `_stateMutex`(house style: 两把锁不嵌套)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(creature->GetMap());
    uint32 const diff = uint32(creature->GetMap()->GetDifficulty());

    // (1) 生物级: 配置表已收为匿名命名空间的双缓冲(见上方"配置表 —— RCU-lite 双缓冲") ⇒ 走局部名遮蔽, **只取一次**引用。
    //     ★ 对**线性扫描**而言"只取一次"尤其关键: 若每轮循环都重新取值, swap 恰好发生在两轮之间
    //       就会得到"两张表拼起来"的结果。双缓冲本身无锁, 读者只做一次 acquire load ⇒ **零阻塞**。
    //     ★ 取值在任何锁之外(上面 `sCF->GetMapChallengeLevel()` 已取过 Challenge 的 `_stateMutex`),
    //       符合 house style"两把锁不嵌套" —— 这正是双缓冲优于"在 `Load()` 里加锁"的地方。
    CreatureModTable const& templates = CreatureModTableRef();

    for (CreatureModTemplate const& temp : templates)
        if (temp.entry == entry && temp.challengeLv == challengeLv && temp.diff == diff)
        {
            out = temp;
            return true;
        }

    // (2) 地图级: 走 mod-zh-base 的中立注册表。
    //     未注册提供器(MapMod 未启用) / 没命中都返回 false ⇒ 与旧核心"只有生物级"一致。
    CreatureExtraModData extra;

    if (!sCF->GetCreatureExtraModData(creature, extra))
        return false;

    out = FromExtra(extra);
    return true;
}

// --------------------------------------------------------------------------------------------------
// (A) 等级
// --------------------------------------------------------------------------------------------------
void CreatureMod::ModifyLevel(Creature* creature, uint8& level)
{
    CreatureModTemplate temp;

    if (!ResolveTemplate(creature, temp))
        return;

    // 旧核心 Unit::SetLevel 里 `if (ToCreature()->C_Level) lvl = C_Level;`
    if (temp.level != 0)
        level = temp.level;
}

// --------------------------------------------------------------------------------------------------
// (C) 生成后覆写
// --------------------------------------------------------------------------------------------------
void CreatureMod::ApplyOnSelectLevel(Creature* creature)
{
    CreatureModTemplate temp;

    if (!ResolveTemplate(creature, temp))
        return;

    {
        std::lock_guard<std::mutex> guard(_mutex);
        _applied[creature->GetGUID()] = temp;
    }

    // 血量 —— 旧 Creature.cpp:1211-1213 三行的口径:
    //     if (C_Health != 0) health = C_Health;
    //     health *= C_HpMod;              // ← **无条件**乘, 且乘在"基础血量"上
    //   ⚠️ 两点都容易做错:
    //     ① 倍率不是"只在覆写血量时才生效" —— 地图级配 `生命值=0` + `生命值倍率=2` 时, 旧核心照样
    //        把模板血量翻倍 ⇒ 条件必须是 `health != 0 || hpMod != 1.0f`。
    //     ② 本钩子(`OnCreatureSelectLevel`, Creature.cpp:1555)是 `SelectLevel` 的**最后一句**,
    //        核心已算完 `SetCreateHealth` ⇒ 用 `GetCreateHealth()` 取到的就是旧核心那句里的
    //        `uint32(basehp * healthmod)`。
    if (temp.health != 0 || temp.hpMod != 1.0f)
    {
        uint32 health = temp.health != 0 ? temp.health : creature->GetCreateHealth();

        // `> 0.0f` 守卫是迁移期就有的防御(旧核心不判, `C_HpMod = 0` 会把血量乘成 0);
        // 倍率配 0 视为"配置写错, 不生效", 与旧核心的差别只在这种异常配置下出现。
        if (temp.hpMod > 0.0f)
            health = uint32(float(health) * temp.hpMod);

        creature->SetCreateHealth(health);
        creature->SetMaxHealth(health);
        creature->SetHealth(health);
        creature->ResetPlayerDamageReq();
    }

    // 攻击间隔 —— 旧 Creature.cpp:491-497, 三个攻击类型一起覆写
    if (temp.attackTime != 0)
    {
        creature->SetAttackTime(BASE_ATTACK, temp.attackTime);
        creature->SetAttackTime(OFF_ATTACK, temp.attackTime);
        creature->SetAttackTime(RANGED_ATTACK, temp.attackTime);
    }

    // 护甲 —— 旧 StatSystem.cpp:1096 `if (C_Armor != -1) value = C_Armor;`
    if (temp.armor != -1)
        creature->SetArmor(temp.armor);

    // 抗性 —— 旧 StatSystem.cpp:1084, 只覆盖 SPELL_SCHOOL_NORMAL 之外的 6 个系
    if (temp.resistance != -1)
        for (uint8 school = SPELL_SCHOOL_HOLY; school <= SPELL_SCHOOL_ARCANE; ++school)
            creature->SetResistance(SpellSchools(school), temp.resistance);

    // 脱战重置距离 —— 供序位 24 AntiCheat::CreatureReset 使用
    //   (只有生物级配置会填 `离开原位置重置距离`; 地图级没有这个概念 ⇒ 恒 0 = 不生效)
    if (temp.resetDistance > 0.0f)
        sAntiCheat->SetResetDistance(creature, temp.resetDistance);
}

void CreatureMod::ForgetCreature(ObjectGuid const& guid)
{
    std::lock_guard<std::mutex> guard(_mutex);
    _applied.erase(guid);
}

float CreatureMod::GetResetDistance(Creature* creature) const
{
    if (!creature)
        return 0.0f;

    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _applied.find(creature->GetGUID());
    return itr != _applied.end() ? itr->second.resetDistance : 0.0f;
}

// --------------------------------------------------------------------------------------------------
// (B) 伤害 / 治疗结算
// --------------------------------------------------------------------------------------------------
void CreatureMod::ModifyMeleeDamage(Unit* attacker, Unit* victim, uint32& damage)
{
    if (!attacker || !victim || !attacker->IsCreature())
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _applied.find(attacker->GetGUID());

    if (itr == _applied.end())
        return;

    // 旧 Unit.cpp:1418-1422 —— 正数直接覆写伤害值, 负数当倍率用
    float const meleeDmg = itr->second.meleeDmg;

    if (meleeDmg > 0.0f)
        damage = uint32(meleeDmg);
    else if (meleeDmg < 0.0f)
        damage = uint32(damage * (-meleeDmg));
}

void CreatureMod::ModifySpellDamage(Unit* attacker, Unit* victim, int32& damage)
{
    if (!attacker || !victim || !attacker->IsCreature() || damage <= 0)
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _applied.find(attacker->GetGUID());

    // 旧 Unit.cpp:10815 与 12278 —— `DoneTotalMod *= C_SpellDmgMod` / `tmpDamage *= C_SpellDmgMod`
    if (itr != _applied.end())
        damage = int32(damage * itr->second.spellDmgMod);
}

void CreatureMod::ModifyHeal(Unit* healer, Unit* target, uint32& heal)
{
    if (!healer || !target || !healer->IsCreature())
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _applied.find(healer->GetGUID());

    // 旧 Unit.cpp:11600 —— `DoneTotalMod *= C_HealMod`
    if (itr != _applied.end())
        heal = uint32(heal * itr->second.healMod);
}

void CreatureMod::ModifyDamageTaken(Unit* victim, uint32& damage)
{
    if (!victim || !victim->IsCreature())
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _applied.find(victim->GetGUID());

    if (itr == _applied.end())
        return;

    // 旧 Unit.cpp:2203 —— `*absorb = GetAbsorb() + GetDamage() * C_ReduceDmgPct / 100;`
    // 与序位 25 同样: 数值等价, 但**不再显示为"吸收"**。
    float const reduce = itr->second.reduceDmgPct;

    if (reduce > 0.0f)
        damage -= uint32(damage * reduce / 100.0f);
}

// --------------------------------------------------------------------------------------------------
// 击杀
// --------------------------------------------------------------------------------------------------
void CreatureMod::OnCreatureKill(Player* killer, Creature* killed)
{
    if (!killer || !killed)
        return;

    CreatureModTemplate temp;
    bool hasTemp = false;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        auto const itr = _applied.find(killed->GetGUID());

        if (itr != _applied.end())
        {
            temp = itr->second;
            hasTemp = true;
        }
    }

    if (!hasTemp)
        return;

    // 击杀召唤物体
    if (temp.killRewGameObject > 0)
        killed->GetMap()->SummonGameObject(uint32(temp.killRewGameObject),
                                           killed->GetPositionX(), killed->GetPositionY(), killed->GetPositionZ(),
                                           killed->GetOrientation(), 0.0f, 0.0f, 0.0f, 0.0f, 0);

    // 击杀奖励
    if (temp.killRewId != 0 && frand(0.0f, 100.0f) <= temp.killRewChance)
        sRew->Rew(killer, temp.killRewId);

    // 队伍击杀奖励
    if (temp.killGroupRewId != 0)
        if (Group* group = killer->GetGroup())
            for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
                if (Player* member = itr->GetSource())
                    if (member->IsInWorld() && member->GetGUID() != killer->GetGUID() &&
                        frand(0.0f, 100.0f) <= temp.killGroupRewChance &&
                        member->IsSelfOrInSameMap(killer) && member->GetDistance(killer) <= GROUP_REWARD_DISTANCE)
                        sRew->Rew(member, temp.killGroupRewId);

    // 击杀公告
    if (temp.killAnnounce)
    {
        std::string const format = killer->GetGroup() ? KILL_ANNOUNCE_GROUP : KILL_ANNOUNCE_SOLO;
        ChatHandler(nullptr).SendWorldText(Acore::StringFormat(format, killer->GetName(), killed->GetName()));
    }

    // ----------------------------------------------------------------------------------------------
    // 自定义等级值 / 法宝值(正数给击杀者, 负数给 200 码内的队友)
    //
    // 旧核心 `UnitMod/CreatureMod.cpp:164-208` 是**直调** `sRank->Update(...)` /
    // `sTalisman->AddTalismanValue(...)`, 属"领域直调领域"。新架构禁止领域模块互相 #include
    // (见 mod-zh-chars/src/Talisman/Talisman.h 的"依赖倒挂"一节) ⇒ 统一改走 framework 的
    // `sRew` 注册表: 由持有该状态的模块注册回调(法宝值 = 序位 36 Talisman;
    // 自定义等级值 = 序位 40 Rank), 本模块只负责"给谁"。
    // **未注册时静默跳过** —— 旧核心这两个功能与 CreatureMod 同属一个编译单元, 必然存在;
    // 新架构下模块可被单独禁用(-DDISABLED_AC_MODULES), 回调为空是合法状态, 不能崩。
    //
    // ⚠️ 两处与旧核心的等价说明(均不改行为, 记入 mod-zh-combat/features.txt):
    //   1) 旧核心法宝分支写的是 `killed->IsDungeonBoss() || killed->IsDungeonBoss()`
    //      —— 同一判断重复两遍, 应为笔误; `x || x` 恒等于 `x` 且该函数无副作用
    //      ⇒ 这里简化为单次判断。
    //   2) 旧核心 Rank 分支的第三个实参**恒为 true**(每次都落库), 只有法宝分支才按
    //      `IsDungeonBoss()` 决定是否落库 ⇒ 这里如实保留两者的差异, 不做统一。
    // ----------------------------------------------------------------------------------------------
    if (temp.addRankValue > 0)
        sRew->AddKillRankValue(killer, temp.addRankValue, true);
    else if (temp.addRankValue < 0)
    {
        // 旧核心: `abs(killed->C_AddAddRankValue)`; 此处已在 `< 0` 分支内, 取反即等价。
        if (Group* group = killer->GetGroup())
        {
            for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
                if (Player* member = itr->GetSource())
                    if (member->IsInWorld() && member->GetDistance(killer) <= GROUP_REWARD_DISTANCE)
                        sRew->AddKillRankValue(member, -temp.addRankValue, true);
        }
        else
            sRew->AddKillRankValue(killer, -temp.addRankValue, true);
    }

    if (temp.addTalismanValue != 0)
    {
        bool const saveNow = killed->IsDungeonBoss();

        if (temp.addTalismanValue > 0)
            sRew->AddKillTalismanValue(killer, temp.addTalismanValue, saveNow);
        else
        {
            if (Group* group = killer->GetGroup())
            {
                for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
                    if (Player* member = itr->GetSource())
                        if (member->IsInWorld() && member->GetDistance(killer) <= GROUP_REWARD_DISTANCE)
                            sRew->AddKillTalismanValue(member, -temp.addTalismanValue, saveNow);
            }
            else
                sRew->AddKillTalismanValue(killer, -temp.addTalismanValue, saveNow);
        }
    }
}

// --------------------------------------------------------------------------------------------------
// 额外掉落
// --------------------------------------------------------------------------------------------------
void CreatureMod::OnAfterLootTemplateProcess(Player* lootOwner, Loot* loot, LootStore const& store, uint16 lootMode)
{
    // 只处理生物掉落表
    if (&store != &LootTemplates_Creature)
        return;

    if (!lootOwner || !loot)
        return;

    // 追加掉落会再次触发本钩子, 用线程局部标志阻断递归
    static thread_local bool filling = false;

    if (filling)
        return;

    Creature* creature = ObjectAccessor::GetCreature(*lootOwner, lootOwner->GetLootGUID());

    if (!creature)
        return;

    CreatureModTemplate temp;
    bool hasTemp = false;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        auto const itr = _applied.find(creature->GetGUID());

        if (itr != _applied.end())
        {
            temp = itr->second;
            hasTemp = true;
        }
    }

    if (!hasTemp)
        return;

    // [已知差异] `是否加载原掉落` = false 时旧核心会**跳过**原掉落表, 而本钩子是 After 触发,
    // 无法阻止已经加载完成的部分, 故该项不生效(原掉落照常)。这里只追加自定义掉落。
    filling = true;

    for (uint8 i = 0; i < MAX_CUSTOM_LOOT_COUNT; ++i)
        if (temp.lootId[i])
            loot->FillLoot(temp.lootId[i], LootTemplates_Creature, lootOwner, false, false, lootMode);

    filling = false;
}
