#include "CharMod.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Chat.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GossipDef.h"
#include "Log.h"
#include "Object.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Switch.h"
#include "Unit.h"
#include "UpdateFields.h"
#include "Util.h"
#include "WorldSession.h"

// ==================================================================================================
// 职业属性调整 (CharMod) —— 序位 25, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/UnitMod/CharMod/CharMod.cpp
//
// 与旧实现的差异(全部是"核心零改动"下的等价替代, 逐条对照见 CharModHooks.cpp 文件头):
//   1) 表名只保留中文分支(旧核心的 `CONFIG_ZHCN_DB` 双分支在新核心不存在);
//   2) 旧核心散落在 Player 上的 20 余个 `p_xxx` / `StaticXxx` 字段, 改为本模块自管:
//      按玩家职业查 `_属性调整_职业` 得到配置行, 不往 Player 上挂任何新字段;
//   3) 死代码按约定保留(见 CharMod.h 文件头), 不再接入。
// ==================================================================================================

namespace
{
    // 旧 FunctionCollection.h 的 SENDER_ALT_CLASS
    constexpr uint32 GOSSIP_SENDER_ALT_CLASS = 8002;

    // `PLAYER_FIELD_MOD_DAMAGE_DONE_POS` / `PLAYER_SPELL_CRIT_PERCENTAGE1` 都是 Size: 7
    constexpr uint8 SPELL_SCHOOL_SLOTS = 7;

    // 旧 CharMod::GetClassName1
    char const* GetClassName(uint8 unitClass)
    {
        switch (unitClass)
        {
            case CLASS_WARRIOR:
                return "[战士]";
            case CLASS_PALADIN:
                return "[圣骑士]";
            case CLASS_HUNTER:
                return "[猎人]";
            case CLASS_ROGUE:
                return "[盗贼]";
            case CLASS_PRIEST:
                return "[牧师]";
            case CLASS_DEATH_KNIGHT:
                return "[死亡骑士]";
            case CLASS_SHAMAN:
                return "[萨满祭司]";
            case CLASS_MAGE:
                return "[法师]";
            case CLASS_WARLOCK:
                return "[术士]";
            case CLASS_DRUID:
                return "[德鲁伊]";
            default:
                return "";
        }
    }

    // ----------------------------------------------------------------------------------------------
    // ★★ 2026-09-28: 两张配置表 —— RCU-lite 双缓冲("原子换指针 + 旧表永不释放")
    //
    //   原实现: `CharMod` 的私有成员 `_templates` / `_altClassSpells`, **无锁**。
    //   其安全前提是"只有一个装载阶段, 且它在所有地图线程起来之前"; 本序位补回
    //   `OnAfterConfigLoad(bool reload)` 后该前提失效:
    //     * 写者: `Load()`(世界更新线程, `.reload config` 时可在地图线程运行期跑)
    //     * 读者: `GetTemplate()` ← `GetLimit()` / `GetMod()` / `GetValue()` / `PeriodicApply()`
    //             —— 都在**地图线程**的每 tick 属性计算路径上(`CharModHooks.cpp` 的
    //             `OnPlayerCalcStat` 等), 且 `_mutex` **不**保护它们;
    //             `_altClassSpells` 的读者在 `ModClass()`(世界更新线程, GM 转职)。
    //   ⇒ 运行期 `clear()` = 在别的线程遍历时销毁容器 = UB。
    //
    //   ★ 为什么用双缓冲而不是加锁: 读者在**每 tick 属性计算**上, 持锁会把 9 个地图线程串起来。
    //     双缓冲让读者只做一次 `acquire` load ⇒ **零阻塞、零调用方改动**。
    //   ★ 旧表进"墓地"**永不释放** —— 这一点在本序位**尤其关键**: `GetTemplate()` 返回的是
    //     **表内条目的指针**(`&itr->second`), 调用方会持有它跨越若干语句 ⇒ 若旧表被释放就是悬垂指针。
    //   ★ 与 `_snapshots` 的关系: `_snapshots` 是**真·运行期可变状态**(地图线程与登出并发写),
    //     仍由 `_mutex` 保护, **不变**。本双缓冲只覆盖两张"装载后不可变"的配置表。
    // ----------------------------------------------------------------------------------------------
    using CharModTable     = std::unordered_map<uint8, CharStatTemplate>;
    using CharModSpellList = std::vector<uint32>;

    std::atomic<CharModTable*>                  g_charModTemplates{ nullptr };
    std::atomic<CharModSpellList*>              g_charModSpells{ nullptr };
    std::vector<std::unique_ptr<CharModTable>>     g_charModTemplatesGraveyard;   // ★ 旧表永不释放
    std::vector<std::unique_ptr<CharModSpellList>> g_charModSpellsGraveyard;      // ★ 旧表永不释放
    std::mutex                                  g_charModLoadMutex;   // 只串行化 Load() 自身
    CharModTable const                          g_charModTemplatesEmpty;   // 兜底(尚未装载时)
    CharModSpellList const                      g_charModSpellsEmpty;      // 兜底(尚未装载时)

    // 取当前表引用。**每个函数只取一次**并存入局部名(原成员 `_templates` / `_altClassSpells` 的替身) ——
    // 否则 `find()` 与 `end()` 可能来自**不同**的表(swap 恰好发生在两次取值之间)。
    CharModTable const& CharModTableRef()
    {
        CharModTable const* table = g_charModTemplates.load(std::memory_order_acquire);
        return table ? *table : g_charModTemplatesEmpty;
    }

    CharModSpellList const& CharModSpellListRef()
    {
        CharModSpellList const* list = g_charModSpells.load(std::memory_order_acquire);
        return list ? *list : g_charModSpellsEmpty;
    }
}

void CharMod::Load()
{
    // ★ 2026-09-28: 本函数现已可在运行期重跑(补回了 `OnAfterConfigLoad(bool reload)` 钩子),
    //   故改为"**先在私有表上填满 → 最后一步原子发布**" —— 不再就地 `clear()` 旧表。
    //   好处之一: 重载期间地图线程读到的是**上一版完整配置**, 而不是"空表窗口"。
    std::lock_guard<std::mutex> guard(g_charModLoadMutex);

    auto templates      = std::make_unique<CharModTable>();
    auto altClassSpells = std::make_unique<CharModSpellList>();

    if (QueryResult result = WorldDatabase.Query(
        //     0          1                2                3              4            5
        "SELECT 职业索引,物理伤害PVP倍率,法术伤害PVP倍率,治疗效果PVP倍率,护甲值上限,躲闪百分比上限,"
        //     6                7                8                9                10
        "招架百分比上限,格挡百分比上限,爆击百分比上限,额外精神转法伤, 额外精神转治疗,"
        //     11               12               13               14              15
        "额外智力转法伤, 额外智力转治疗, 额外力量转攻强, 额外敏捷转攻强, 额外精神转攻强,"
        //     16               17               18               19              20
        "额外智力转攻强, 额外力量转法伤, 额外敏捷转法伤, 额外力量转治疗, 额外敏捷转治疗,"
        //     21          22              23              24              25
        "减伤百分比, 物理伤害PVE倍率,法术伤害PVE倍率,治疗效果PVE倍率,急速等级上限,"
        //     26          27          28            29            30
        "生命值上限,法力值上限,物理伤害上限,法术伤害上限,治疗效果上限 FROM _属性调整_职业"))
    {
        do
        {
            Field* fields = result->Fetch();

            CharStatTemplate temp;
            temp.classIndex     = fields[0].Get<uint8>();
            temp.meleePVPDmgMod = fields[1].Get<float>();
            temp.spellPVPDmgMod = fields[2].Get<float>();
            temp.healPVPMod     = fields[3].Get<float>();
            temp.armorLimit     = fields[4].Get<float>();
            temp.dodgeLimit     = fields[5].Get<float>();
            temp.parryLimit     = fields[6].Get<float>();
            temp.blockLimit     = fields[7].Get<float>();
            temp.critLimit      = fields[8].Get<float>();

            temp.spirit2SP      = fields[9].Get<float>();
            temp.spirit2Heal    = fields[10].Get<float>();
            temp.intellect2SP   = fields[11].Get<float>();
            temp.intellect2Heal = fields[12].Get<float>();
            temp.strength2AP    = fields[13].Get<float>();
            temp.agility2AP     = fields[14].Get<float>();

            temp.spirit2AP      = fields[15].Get<float>();
            temp.intellect2AP   = fields[16].Get<float>();
            temp.strength2SP    = fields[17].Get<float>();
            temp.agility2SP     = fields[18].Get<float>();
            temp.strength2Heal  = fields[19].Get<float>();
            temp.agility2Heal   = fields[20].Get<float>();

            temp.reduceDmgMod   = fields[21].Get<float>();

            temp.meleePVEDmgMod = fields[22].Get<float>();
            temp.spellPVEDmgMod = fields[23].Get<float>();
            temp.healPVEMod     = fields[24].Get<float>();

            temp.hasteLimit     = fields[25].Get<uint32>();
            temp.hpLimit        = fields[26].Get<uint32>();
            temp.manaLimit      = fields[27].Get<uint32>();
            temp.meleeDmgLimit  = fields[28].Get<uint32>();
            temp.spellDmgLimit  = fields[29].Get<uint32>();
            temp.healLimit      = fields[30].Get<uint32>();

            (*templates)[temp.classIndex] = temp;
        } while (result->NextRow());
    }
    else
        // ⚠️ 本分支**只在"表存在但 0 行"时**才会走到 —— 表**不存在**时 `MySQLConnection::_HandleMySQLErrno`
        //   对 `ER_NO_SUCH_TABLE` 会 `LOG_FATAL + ABORT()` **直接终止进程**(2026-09-22 定案) ⇒ worldserver 起不来。
        LOG_INFO("server.loading", ">> `_属性调整_职业` 表内无数据, 序位 25 CharMod 全部修正按默认值(不生效)处理。");

    if (QueryResult result = WorldDatabase.Query("SELECT 技能ID FROM __转职保留技能"))
    {
        do
        {
            Field* fields = result->Fetch();
            altClassSpells->push_back(fields[0].Get<uint32>());
        } while (result->NextRow());
    }

    uint32 const templateCount = uint32(templates->size());
    uint32 const spellCount    = uint32(altClassSpells->size());

    // ★ `store(release)` 必须是最后一步, 且**先填满再发布** —— 发布后该表即不可变(读者只 acquire load)。
    g_charModTemplates.store(templates.get(), std::memory_order_release);
    g_charModTemplatesGraveyard.emplace_back(std::move(templates));   // 交给墓地, 永不释放
    g_charModSpells.store(altClassSpells.get(), std::memory_order_release);
    g_charModSpellsGraveyard.emplace_back(std::move(altClassSpells)); // 交给墓地, 永不释放

    // 旧 CharMod::Load 末尾: 对全部在线玩家重新施加一次
    // (重载配置后立刻生效, 不必要求玩家重登)
    // ⚠️ 这里只清 `_snapshots`(真·运行期可变状态, 由 `_mutex` 保护) —— 两张配置表已在上面发布完毕。
    {
        std::lock_guard<std::mutex> guard(_mutex);

        for (auto& [guid, snapshot] : _snapshots)
        {
            (void)guid;
            snapshot.extraSpellPower = 0;
        }
    }

    LOG_INFO("server.loading", ">> 已装载 {} 条职业属性调整, {} 条转职保留技能。",
             templateCount, spellCount);
}

CharStatTemplate const* CharMod::GetTemplate(uint8 unitClass) const
{
    // ★ 热重载(2026-09-28): 表已收为匿名命名空间的双缓冲 ⇒ 走局部名遮蔽, **只取一次**引用
    //   (`find()` 与 `end()` 必须来自同一张表)。
    //   ⚠️ 本函数返回的是**表内条目的指针**(`&itr->second`) —— 旧表进墓地**永不释放**
    //      ⇒ 调用方(如 `PeriodicApply` / `GetLimit`)持有的指针跨越 `.reload config` 依然有效。
    //      这是"旧表永不释放"在本序位的关键作用(见文件内双缓冲的注释)。
    CharModTable const& templates = CharModTableRef();

    auto const itr = templates.find(unitClass);
    return itr != templates.end() ? &itr->second : nullptr;
}

float CharMod::GetLimit(StatLimitTypes type, uint8 unitClass) const
{
    CharStatTemplate const* temp = GetTemplate(unitClass);

    if (!temp)
        return 1000000.0f;

    switch (type)
    {
        case LIMIT_ARMOR:
            return temp->armorLimit;
        case LIMIT_DODGE:
            return temp->dodgeLimit;
        case LIMIT_PARRY:
            return temp->parryLimit;
        case LIMIT_BLOCK:
            return temp->blockLimit;
        case LIMIT_CRIT:
            return temp->critLimit;
        case LIMIT_HASTE:
            return float(temp->hasteLimit);
        case LIMIT_HP:
            return float(temp->hpLimit);
        case LIMIT_MANA:
            return float(temp->manaLimit);
        case LIMIT_MELEEDMG:
            return float(temp->meleeDmgLimit);
        case LIMIT_SPELLDMG:
            return float(temp->spellDmgLimit);
        case LIMIT_HEAL:
            return float(temp->healLimit);
    }

    return 1000000.0f;
}

float CharMod::GetMod(StatModTypes type, uint8 unitClass) const
{
    CharStatTemplate const* temp = GetTemplate(unitClass);

    if (!temp)
        return 1.0f;

    switch (type)
    {
        case CHAR_MOD_PVP_MELEE_DMG:
            return temp->meleePVPDmgMod;
        case CHAR_MOD_PVP_SPELL_DMG:
            return temp->spellPVPDmgMod;
        case CHAR_MOD_PVP_HEAL:
            return temp->healPVPMod;
        case CHAR_MOD_PVE_MELEE_DMG:
            return temp->meleePVEDmgMod;
        case CHAR_MOD_PVE_SPELL_DMG:
            return temp->spellPVEDmgMod;
        case CHAR_MOD_PVE_HEAL:
            return temp->healPVEMod;
        case CHAR_MOD_REDUCE_DMG:
            return temp->reduceDmgMod;
    }

    return 1.0f;
}

float CharMod::GetValue(SwitchStatTypes type, uint8 unitClass) const
{
    CharStatTemplate const* temp = GetTemplate(unitClass);

    if (!temp)
        return 0.0f;

    switch (type)
    {
        case SWITCH_SPIRIT2SP:
            return temp->spirit2SP;
        case SWITCH_SPIRIT2HEAL:
            return temp->spirit2Heal;
        case SWITCH_INTELLECT2SP:
            return temp->intellect2SP;
        case SWITCH_INTELLECT2HEAL:
            return temp->intellect2Heal;
        case SWITCH_STRENGTH2AP:
            return temp->strength2AP;
        case SWITCH_AGILITY2AP:
            return temp->agility2AP;
        case SWITCH_SPIRIT2AP:
            return temp->spirit2AP;
        case SWITCH_INTELLECT2AP:
            return temp->intellect2AP;
        case SWITCH_STRENGTH2SP:
            return temp->strength2SP;
        case SWITCH_AGILITY2SP:
            return temp->agility2SP;
        case SWITCH_STRENGTH2HEAL:
            return temp->strength2Heal;
        case SWITCH_AGILITY2HEAL:
            return temp->agility2Heal;
    }

    return 0.0f;
}

int32 CharMod::GetExtraSP(Player* player) const
{
    uint8 const unitClass = player->getClass();

    float const intellect = float(player->GetTotalStatValue(STAT_INTELLECT));
    float const spirit    = float(player->GetTotalStatValue(STAT_SPIRIT));
    float const strength  = float(player->GetTotalStatValue(STAT_STRENGTH));
    float const agility   = float(player->GetTotalStatValue(STAT_AGILITY));

    // 旧实现还有一项 `player->p_sp`, 该字段恒为 0(见 CharMod.h 文件头"死代码"第 2 条), 故省略。
    return int32(intellect * GetValue(SWITCH_INTELLECT2SP, unitClass) +
                 spirit    * GetValue(SWITCH_SPIRIT2SP, unitClass) +
                 strength  * GetValue(SWITCH_STRENGTH2SP, unitClass) +
                 agility   * GetValue(SWITCH_AGILITY2SP, unitClass));
}

int32 CharMod::GetExtraAP(Player* player) const
{
    uint8 const unitClass = player->getClass();

    float const strength  = float(player->GetTotalStatValue(STAT_STRENGTH));
    float const agility   = float(player->GetTotalStatValue(STAT_AGILITY));
    float const intellect = float(player->GetTotalStatValue(STAT_INTELLECT));
    float const spirit    = float(player->GetTotalStatValue(STAT_SPIRIT));

    // 同 GetExtraSP: 旧实现的 `player->p_ap` 恒为 0, 省略。
    return int32(strength  * GetValue(SWITCH_STRENGTH2AP, unitClass) +
                 agility   * GetValue(SWITCH_AGILITY2AP, unitClass) +
                 intellect * GetValue(SWITCH_INTELLECT2AP, unitClass) +
                 spirit    * GetValue(SWITCH_SPIRIT2AP, unitClass));
}

int32 CharMod::GetExtraHeal(Player* player) const
{
    uint8 const unitClass = player->getClass();

    float const intellect = float(player->GetTotalStatValue(STAT_INTELLECT));
    float const spirit    = float(player->GetTotalStatValue(STAT_SPIRIT));
    float const strength  = float(player->GetTotalStatValue(STAT_STRENGTH));
    float const agility   = float(player->GetTotalStatValue(STAT_AGILITY));

    // 同 GetExtraSP: 旧实现的 `player->p_heal` 恒为 0, 省略。
    return int32(intellect * GetValue(SWITCH_INTELLECT2HEAL, unitClass) +
                 spirit    * GetValue(SWITCH_SPIRIT2HEAL, unitClass) +
                 strength  * GetValue(SWITCH_STRENGTH2HEAL, unitClass) +
                 agility   * GetValue(SWITCH_AGILITY2HEAL, unitClass));
}

// --------------------------------------------------------------------------------------------------
// (A) 精确钩子
// --------------------------------------------------------------------------------------------------

void CharMod::ModifyAttackPowerBase(Player* player, float& baseValue, bool /*ranged*/)
{
    if (!player)
        return;

    // 旧核心 StatSystem.cpp:510 `val2 += sCharMod->GetExtraAP(this);` —— 近战与远程用的是同一个值,
    // 且发生在 `SetModifierValue(unitMod, BASE_VALUE, val2)` 之前, 因此这里加的是 base 部分。
    baseValue += float(GetExtraAP(player));
}

void CharMod::ClampMaxHealth(Player* player, float& value)
{
    if (!player)
        return;

    uint32 const limit = uint32(GetLimit(LIMIT_HP, player->getClass()));

    // 旧核心 StatSystem.cpp:329 `if (p_hpLimit > 0 && value > p_hpLimit)`
    if (limit > 0 && value > float(limit))
        value = float(limit);
}

void CharMod::ClampMaxPower(Player* player, Powers power, float& value)
{
    if (!player || power != POWER_MANA)
        return;

    uint32 const limit = uint32(GetLimit(LIMIT_MANA, player->getClass()));

    if (limit > 0 && value > float(limit))
        value = float(limit);
}

// --------------------------------------------------------------------------------------------------
// (B) 伤害 / 治疗结算
// --------------------------------------------------------------------------------------------------

void CharMod::ModifyMeleeDamage(Unit* attacker, Unit* victim, uint32& damage)
{
    if (!attacker || !victim || !attacker->IsPlayer())
        return;

    Player* player = attacker->ToPlayer();

    // 旧核心 Unit.cpp:1425-1432 —— 打玩家用 PVP 倍率, 打怪用 PVE 倍率
    float const mod = victim->IsPlayer()
        ? GetMod(CHAR_MOD_PVP_MELEE_DMG, player->getClass())
        : GetMod(CHAR_MOD_PVE_MELEE_DMG, player->getClass());

    damage = uint32(damage * mod);

    // 旧核心 Unit.cpp:913 —— DealDamage 开头的伤害上限(近战对应 DIRECT_DAMAGE)
    uint32 const limit = uint32(GetLimit(LIMIT_MELEEDMG, player->getClass()));

    if (limit > 0 && damage > limit)
        damage = limit;
}

void CharMod::ModifySpellDamage(Unit* attacker, Unit* victim, int32& damage)
{
    if (!attacker || !victim || !attacker->IsPlayer() || damage <= 0)
        return;

    Player* player = attacker->ToPlayer();

    // 旧核心 Unit.cpp:10803-10811
    float const mod = victim->IsPlayer()
        ? GetMod(CHAR_MOD_PVP_SPELL_DMG, player->getClass())
        : GetMod(CHAR_MOD_PVE_SPELL_DMG, player->getClass());

    damage = int32(damage * mod);

    // 旧核心 Unit.cpp:915 —— 非 DIRECT_DAMAGE 走法术伤害上限
    uint32 const limit = uint32(GetLimit(LIMIT_SPELLDMG, player->getClass()));

    if (limit > 0 && uint32(damage) > limit)
        damage = int32(limit);
}

void CharMod::ModifyHeal(Player* healer, Unit* target, uint32& heal)
{
    if (!healer || !target)
        return;

    // 旧核心 Unit.cpp:11588-11596
    float const mod = target->IsPlayer()
        ? GetMod(CHAR_MOD_PVP_HEAL, healer->getClass())
        : GetMod(CHAR_MOD_PVE_HEAL, healer->getClass());

    heal = uint32(heal * mod);

    // 旧核心 Unit.cpp:10158-10161 —— DealHeal 开头的治疗上限
    uint32 const limit = uint32(GetLimit(LIMIT_HEAL, healer->getClass()));

    if (limit > 0 && heal > limit)
        heal = limit;
}

void CharMod::ModifyDamageTaken(Unit* victim, uint32& damage)
{
    if (!victim || !victim->IsPlayer())
        return;

    // 旧核心 Unit.cpp:2204 —— `*absorb = GetAbsorb() + GetDamage() * p_reduceDmgMod / 100;`
    float const reduce = GetMod(CHAR_MOD_REDUCE_DMG, victim->ToPlayer()->getClass());

    if (reduce <= 0.0f)
        return;

    damage -= uint32(damage * reduce / 100.0f);
}

// --------------------------------------------------------------------------------------------------
// (C) 定期覆写
// --------------------------------------------------------------------------------------------------

void CharMod::ApplyArmorLimit(Player* player, CharStatTemplate const* temp) const
{
    // 旧核心 StatSystem.cpp:280 —— 护甲在计算**完成后**被夹到上限
    uint32 const limit = uint32(temp->armorLimit);

    if (player->GetArmor() > limit)
        player->SetArmor(int32(limit));
}

void CharMod::ApplyPercentageLimits(Player* player, CharStatTemplate const* temp) const
{
    // 旧核心这几处都是在 `SetStatFloatValue(index, value)` **之前**把 value 夹住,
    // 新核心没有对应钩子, 改为在写入之后读回来夹一次。因为是上限(不是加成), 重复执行不会累加。
    struct LimitField
    {
        uint16 index;
        float  limit;
    };

    LimitField const fields[] =
    {
        { PLAYER_DODGE_PERCENTAGE,  temp->dodgeLimit },
        { PLAYER_PARRY_PERCENTAGE,  temp->parryLimit },
        { PLAYER_BLOCK_PERCENTAGE,  temp->blockLimit },
        { PLAYER_CRIT_PERCENTAGE,   temp->critLimit  },
        { PLAYER_RANGED_CRIT_PERCENTAGE, temp->critLimit },
        { PLAYER_OFFHAND_CRIT_PERCENTAGE, temp->critLimit }
    };

    for (LimitField const& field : fields)
    {
        if (player->GetFloatValue(field.index) > field.limit)
            player->SetStatFloatValue(field.index, field.limit);
    }

    // 旧核心 StatSystem.cpp:885 —— 法术爆击按系分别夹, 7 个槽位
    for (uint8 i = 0; i < SPELL_SCHOOL_SLOTS; ++i)
    {
        uint16 const index = uint16(PLAYER_SPELL_CRIT_PERCENTAGE1 + i);

        if (player->GetFloatValue(index) > temp->critLimit)
            player->SetStatFloatValue(index, temp->critLimit);
    }
}

void CharMod::ApplySpellPowerBonus(Player* player, CharStatTemplate const* temp)
{
    std::lock_guard<std::mutex> guard(_mutex);

    PlayerSnapshot& snapshot = _snapshots[player->GetGUID()];

    // 旧核心 Unit.cpp:11109 / 11854 —— 法伤与治疗强度各加一个"属性换算"出来的额外值。
    // 引擎每次重算都会把字段写回 base, 因此这里用"上次写进去多少"反推 base, 再加新值, 避免累加。
    int32 const extraSP   = GetExtraSP(player);
    int32 const extraHeal = GetExtraHeal(player);

    for (uint8 i = 0; i < SPELL_SCHOOL_SLOTS; ++i)
    {
        uint16 const index = uint16(PLAYER_FIELD_MOD_DAMAGE_DONE_POS + i);
        int32 const current = player->GetInt32Value(index);
        int32 const base    = current - snapshot.extraSpellPower;
        int32 const total   = base + extraSP;

        if (total != current)
        {
            player->SetInt32Value(index, total);
            snapshot.extraSpellPower = extraSP;
        }
    }

    uint16 const healIndex = PLAYER_FIELD_MOD_HEALING_DONE_POS;
    int32 const healCurrent = player->GetInt32Value(healIndex);
    int32 const healBase    = healCurrent - snapshot.extraHealPower;
    int32 const healTotal   = healBase + extraHeal;

    if (healTotal != healCurrent)
    {
        player->SetInt32Value(healIndex, healTotal);
        snapshot.extraHealPower = extraHeal;
    }
}

void CharMod::PeriodicApply(Player* player)
{
    if (!player)
        return;

    CharStatTemplate const* temp = GetTemplate(player->getClass());

    if (!temp)
        return;

    ApplyArmorLimit(player, temp);
    ApplyPercentageLimits(player, temp);
    ApplySpellPowerBonus(player, temp);
}

void CharMod::OnPlayerLogin(Player* player)
{
    if (!player)
        return;

    // 旧 CharModPlayerScript::OnLogin -> ModLimit: 加载该职业的配置并立刻重算一次属性
    PeriodicApply(player);
}

void CharMod::OnPlayerLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _snapshots.erase(player->GetGUID());
}

// --------------------------------------------------------------------------------------------------
// 转职
// --------------------------------------------------------------------------------------------------

bool CharMod::IsPreservedSpell(SpellInfo const* spellInfo)
{
    return
        spellInfo->IsAbilityOfSkillType(SKILL_ALCHEMY) ||          // 炼金
        spellInfo->IsAbilityOfSkillType(SKILL_BLACKSMITHING) ||    // 锻造
        spellInfo->IsAbilityOfSkillType(SKILL_COOKING) ||          // 烹饪
        spellInfo->IsAbilityOfSkillType(SKILL_ENCHANTING) ||       // 附魔
        spellInfo->IsAbilityOfSkillType(SKILL_ENGINEERING) ||      // 工程
        spellInfo->IsAbilityOfSkillType(SKILL_FIRST_AID) ||        // 急救
        spellInfo->IsAbilityOfSkillType(SKILL_HERBALISM) ||        // 草药
        spellInfo->IsAbilityOfSkillType(SKILL_LEATHERWORKING) ||   // 制皮
        spellInfo->IsAbilityOfSkillType(SKILL_INSCRIPTION) ||      // 铭文
        spellInfo->IsAbilityOfSkillType(SKILL_TAILORING) ||        // 裁缝
        spellInfo->IsAbilityOfSkillType(SKILL_MINING) ||           // 挖矿
        spellInfo->IsAbilityOfSkillType(SKILL_FISHING) ||          // 钓鱼
        spellInfo->IsAbilityOfSkillType(SKILL_SKINNING) ||         // 剥皮
        spellInfo->IsAbilityOfSkillType(SKILL_JEWELCRAFTING) ||    // 珠宝
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_HORSE) ||     // 骑术
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_WOLF) ||
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_TIGER) ||
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_RAM) ||
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_RAPTOR) ||
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_MECHANOSTRIDER) ||
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_UNDEAD_HORSE) ||
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING_KODO) ||
        spellInfo->IsAbilityOfSkillType(SKILL_RIDING) ||
        spellInfo->HasAura(SPELL_AURA_MOUNTED) ||                  // 坐骑
        spellInfo->IsAbilityOfSkillType(SKILL_COMPANIONS);         // 小宠物
}

void CharMod::ModClass(Player* player, uint8 targetClass)
{
    if (!player)
        return;

    CloseGossipMenuFor(player);

    uint32 const reqId = uint32(sSwitch->GetValue(ST_ALT_CLASS));

    if (!sReq->Check(player, reqId))
        return;

    sReq->Des(player, reqId);

    // 旧核心: 直接拼 UNIT_FIELD_BYTES_0; 新核心有语义化的 SetRace/SetClass, 但这里要保持
    // "一次写入"的语义(中间态不应对外可见), 故仍按旧做法整体写入。
    uint32 bytes0 = 0;
    bytes0 |= player->getRace();
    bytes0 |= uint32(targetClass) << 8;
    bytes0 |= uint32(player->getGender()) << 16;

    if (ChrClassesEntry const* classEntry = sChrClassesStore.LookupEntry(targetClass))
        if (classEntry->powerType < MAX_POWERS)
            bytes0 |= uint32(classEntry->powerType) << 24;

    player->SetUInt32Value(UNIT_FIELD_BYTES_0, bytes0);

    // 清掉旧职业法术, 保留专业技能/坐骑/小宠物与白名单
    // ★ 热重载(2026-09-28): 白名单表已收为匿名命名空间的双缓冲 ⇒ 走局部名遮蔽, **只取一次**引用
    //   (`find()` 与 `end()` 必须来自同一张表)。
    CharModSpellList const& altClassSpells = CharModSpellListRef();

    for (auto const& [spellId, spellState] : player->GetSpellMap())
    {
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);

        if (!spellInfo || IsPreservedSpell(spellInfo))
            continue;

        if (!altClassSpells.empty() &&
            std::find(altClassSpells.begin(), altClassSpells.end(), spellId) != altClassSpells.end())
            continue;

        player->removeSpell(spellId, SPEC_MASK_ALL, false);
    }

    // 旧核心: `learnDefaultSpells()` —— 新核心没有同名函数, 等价物是按新职业重新学习初始法术。
    // 转职后会把玩家踢下线, 重登时由 `_addSpell` 侧的常规流程补齐; 这里补学初始法术列表。
    // 旧 PlayerInfo::spell 在新核心改名为 PlayerInfo::customSpells, 语义与消费点一致。
    if (PlayerInfo const* info = sObjectMgr->GetPlayerInfo(player->getRace(), targetClass))
        for (uint32 spellId : info->customSpells)
            player->learnSpell(spellId, false);

    player->resetTalents(true);
    player->SendTalentsInfoData(false);

    // 旧核心: 把所有职业类技能线清零
    for (uint32 id = 0; id < sSkillLineStore.GetNumRows(); ++id)
    {
        SkillLineEntry const* skillLine = sSkillLineStore.LookupEntry(id);

        if (!skillLine || skillLine->categoryId != SKILL_CATEGORY_CLASS)
            continue;

        player->SetSkill(id, 0, 0, 0);
    }

    if (targetClass == CLASS_DEATH_KNIGHT)
        player->InitRunes();

    uint32 const lowGuid = player->GetGUID().GetCounter();

    CharacterDatabase.Execute("DELETE FROM character_glyphs WHERE guid = {}", lowGuid);
    CharacterDatabase.Execute("DELETE FROM character_pet WHERE owner = {}", lowGuid);

    // 旧核心: `sWorld->UpdateGlobalPlayerData(...)` 更新服务端的玩家数据缓存并落库 class。
    // 新核心没有该缓存, 直接把新职业写回 characters 表(旧核心这行 UPDATE 是被注释掉的,
    // 靠缓存回写; 这里显式写库, 效果等价且更明确)。
    CharacterDatabase.Execute("UPDATE characters SET class = {} WHERE guid = {}", uint32(targetClass), lowGuid);

    player->GetSession()->KickPlayer("转职完成, 请重新登录");
}

void CharMod::AddClassChangeGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    uint8 const race  = player->getRace();
    uint8 const unitClass = player->getClass();

    for (uint8 i = CLASS_WARRIOR; i <= CLASS_DRUID; ++i)
    {
        // 10 号(最初的死亡骑士占位)与当前职业不列
        if (i == 10 || unitClass == i)
            continue;

        if (!sObjectMgr->GetPlayerInfo(race, i))
            continue;

        std::string const className = GetClassName(i);
        std::string const notice = sReq->Notice(player, uint32(sSwitch->GetValue(ST_ALT_CLASS)), "转职为", className);

        AddGossipItemFor(player, 0, "转职 -> " + className, GOSSIP_SENDER_ALT_CLASS, i, notice, 0, false);
    }

    if (Creature const* creature = obj->ToCreature())
        SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
    else
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
}
