#include "PetMod.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "DatabaseEnv.h"
#include "Log.h"
#include "Pet.h"
#include "Player.h"
#include "QueryResult.h"
#include "SharedDefines.h"
#include "SpellDefines.h"
#include "Unit.h"
#include "Util.h"

// ==================================================================================================
// 宠物属性修正 (PetMod) —— 序位 22, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/PetMod/ (PetMod.h 27 + PetMod.cpp 160)
//
// 本文件与旧实现逐行对应, 差异只有三处:
//   1) 表名只保留中文分支(`CONFIG_ZHCN_DB` 双分支在新核心不存在);
//   2) 旧核心的全局 `PetModMap` 收进本文件匿名命名空间的双缓冲(原为 `PetMod::_templates` 成员,
//      2026-09-28 因补回热重载而改为"原子换指针 + 旧表永不释放" —— 见下方同名块);
//   3) 三个 `GetXxxMod(Guardian*, float&)` 因为是"算完 base 再改"的补丁, 在新核心没有落点,
//      改为由 `ApplyMods()` 在引擎重算之后统一补施加(时机与脏值检测见 PetModHooks.cpp 文件头)。
// ==================================================================================================

namespace
{
    // ----------------------------------------------------------------------------------------------
    // 旧核心散落在函数体里的硬编码常量, 集中到此处便于核对与修改。
    // ----------------------------------------------------------------------------------------------

    // 血虫: 旧核心在 GetMinDmgMod / GetHpMod 里用 entry 直接判断, 命中后**覆盖**配置表的系数
    constexpr uint32 BLOODWORM_ENTRY          = 24207;
    constexpr float  BLOODWORM_DMG_ADD_PCT  = 5.0f;
    constexpr float  BLOODWORM_HP_ADD_PCT   = 20.0f;

    // 猎人主人的远程伤害光环。旧核心写法是 `if (19551) +30% else if (19550) +20%`
    // 再**独立**接一条 `if (19549) +10%`, 即 19549 可与前两者叠加(三条全有 = 40%, 不是 60%)。
    // 这里保留同样的优先级语义, 不要改成"累加表"。
    constexpr uint32 HUNTER_RANGED_DMG_AURA_30 = 19551;
    constexpr uint32 HUNTER_RANGED_DMG_AURA_20 = 19550;
    constexpr uint32 HUNTER_RANGED_DMG_AURA_10 = 19549;

    // 猎人主人的宠物血量光环。旧核心是纯 else-if 五档, 取命中的最高档位(数值已按降序排列)。
    struct HunterHealthAuraBonus
    {
        uint32 aura;
        float  pct;
    };

    constexpr HunterHealthAuraBonus HUNTER_HEALTH_AURAS[] =
    {
        { 19587, 0.5f },
        { 19586, 0.4f },
        { 19585, 0.3f },
        { 19584, 0.2f },
        { 19583, 0.1f }
    };

    // ----------------------------------------------------------------------------------------------
    // ★★ 2026-09-28: 配置表 —— RCU-lite 双缓冲("原子换指针 + 旧表永不释放")
    //
    //   原实现: `PetMod` 的私有成员 `_templates`。
    //   本序位**早就有** reload 钩子(`OnAfterConfigLoad`), 但当时的论证是"`Load()` 自身取 `_mutex`、
    //   读者全在 `_mutex` 内 ⇒ 补重载不引入竞争" —— **该论证的第二半是错的**:
    //     * `Load()`(世界更新线程, `.reload config` 时地图线程正在跑)确实取 `_mutex`;
    //     * 但读者 `GetTemplate()`(`:PetMod.cpp` 的 `find`)**完全不持锁** —— 两处调用点
    //       (`ApplyMods` 与死代码 `GetSpAddPct`)都在锁外 ⇒ `_mutex` **从未保护过** `_templates`
    //       (它保护的是 `_applied`)。
    //   ⇒ 运行期 `_templates.clear()` = 地图线程遍历时销毁容器 = **UB**。
    //
    //   ★ 为什么**不能**"给 `GetTemplate()` 补一把锁"了事(与 CharMod/CreatureMod 不同的地方):
    //     `GetTemplate()` 返回的是**表内条目的指针**(`&itr->second`), 调用方 `ApplyMods()` 会持有它
    //     **跨越三次调用**(`ApplyDamageMod` / `ApplyHealthMod` / `ApplyArmorLimit`) ⇒ 锁在
    //     `GetTemplate()` 里一放掉, 手里的指针就可能已经悬空。⇒ **"旧表永不释放"是硬要求。**
    //   ★ 读者在**地图线程**的每 tick 宠物更新路径上(`OnAllCreatureUpdate` 跨地图并发),
    //     持锁会把地图线程串起来 ⇒ 双缓冲(读者只做一次 `acquire` load)优于加锁。
    //   ★ 与 `_applied` 的关系: `_applied` 是**真·运行期可变状态**(跨地图并行读写),
    //     仍由 `_mutex` 保护, **不变**。本双缓冲只覆盖"装载后不可变"的配置表。
    // ----------------------------------------------------------------------------------------------
    using PetModTable = std::unordered_map<uint8, PetModTemplate>;

    std::atomic<PetModTable*>                  g_petModTable{ nullptr };
    std::vector<std::unique_ptr<PetModTable>>  g_petModGraveyard;   // ★ 旧表永不释放
    std::mutex                                 g_petModLoadMutex;   // 只串行化 Load() 自身
    PetModTable const                          g_petModEmpty;       // 兜底(尚未装载时)

    // 取当前表引用。**每个函数只取一次**并存入局部名(原成员 `_templates` 的替身) ——
    // 否则 `find()` 与 `end()` 可能来自**不同**的表(swap 恰好发生在两次取值之间)。
    PetModTable const& PetModTableRef()
    {
        PetModTable const* table = g_petModTable.load(std::memory_order_acquire);
        return table ? *table : g_petModEmpty;
    }
}

void PetMod::Load()
{
    // ★ 2026-09-28: 本函数已可在运行期重跑(本序位早就有 `OnAfterConfigLoad` 钩子), 但原实现
    //   在运行期是**不安全**的 —— 故改为"**先在私有表上填满 → 最后一步原子发布**", 不再就地
    //   `clear()` 旧表。详见文件内"配置表 —— RCU-lite 双缓冲"块与 PetMod.h 的说明。
    //   ⚠️ 原来这里取的是 `_mutex` —— 但 `_mutex` 保护的是 `_applied`, 而 `_templates` 的读者
    //      `GetTemplate()` 根本不持锁 ⇒ 那把锁**从未保护过** `_templates`。现改用专用的装载锁。
    std::lock_guard<std::mutex> guard(g_petModLoadMutex);

    auto templates = std::make_unique<PetModTable>();

    // 旧核心: WorldDatabase.PQuery(getBoolConfig(CONFIG_ZHCN_DB) ? "SELECT 职业索引,根据玩家伤害增加物理伤害百分比,
    //                       根据玩家伤害增加法术伤害百分比,根据玩家血量增加血量百分比,护甲值上限 FROM _属性调整_宠物"
    //                     : "SELECT classIndex,DmgAddPct,SpAddPct,HpAddPct,ArmorLimit FROM _pet")
    // 新核心无 CONFIG_ZHCN_DB, 统一采用中文分支(即线上库真实表名)。
    // 列顺序必须与 sql/base/mod_zh_combat_world.sql 的 CREATE TABLE 一致(内核按位置取值)。
    QueryResult result = WorldDatabase.Query(
        "SELECT 职业索引, 根据玩家伤害增加物理伤害百分比, 根据玩家伤害增加法术伤害百分比, "
        "根据玩家血量增加血量百分比, 护甲值上限 FROM `_属性调整_宠物`");

    if (!result)
    {
        // ⚠️ 本分支**只在"表存在但 0 行"时**才会走到 —— 表**不存在**时 `MySQLConnection::_HandleMySQLErrno`
        //   对 `ER_NO_SUCH_TABLE` 会 `LOG_FATAL + ABORT()` **直接终止进程**(2026-09-22 定案)。
        // 与旧实现一致: 读不到 ⇒ 发布**空表**(旧实现在此处 `_templates` 已被上面的 `clear()` 清空)。
        g_petModTable.store(templates.get(), std::memory_order_release);
        g_petModGraveyard.emplace_back(std::move(templates));   // 交给墓地, 永不释放
        LOG_WARN("modules.mod-zh-combat",
                 "PetMod: 未读到 `_属性调整_宠物`, 本轮宠物属性修正不生效"
                 " (表不存在或为空; 建表脚本见 modules/mod-zh-combat/data/sql/db-world/mod_zh_combat_world.sql).");
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        uint8 const unitClass = fields[0].Get<uint8>();

        PetModTemplate temp;
        temp.dmgAddPct  = fields[1].Get<float>();
        temp.spAddPct   = fields[2].Get<float>();
        temp.hpAddPct   = fields[3].Get<float>();
        temp.armorLimit = fields[4].Get<float>();

        // 旧核心同为 insert(重复职业索引保留先读到的那条)
        templates->insert(std::make_pair(unitClass, temp));
    } while (result->NextRow());

    uint32 const templateCount = uint32(templates->size());

    // ★ `store(release)` 必须是最后一步, 且**先填满再发布** —— 发布后该表即不可变(读者只 acquire load)。
    g_petModTable.store(templates.get(), std::memory_order_release);
    g_petModGraveyard.emplace_back(std::move(templates));   // 交给墓地, 永不释放

    LOG_INFO("modules.mod-zh-combat", "PetMod: 宠物属性修正已装载 {} 个职业.", templateCount);
}

PetModTemplate const* PetMod::GetTemplate(uint8 unitClass) const
{
    // ★ 热重载(2026-09-28): 表已收为匿名命名空间的双缓冲 ⇒ 走局部名遮蔽, **只取一次**引用
    //   (否则 `find()` 与 `end()` 可能来自不同的表)。读者**无锁** ⇒ 不把地图线程串起来。
    PetModTable const& templates = PetModTableRef();

    auto itr = templates.find(unitClass);
    return itr != templates.end() ? &itr->second : nullptr;
}

int32 PetMod::GetOwnerPowerBase(Player* owner) const
{
    // 旧 PetMod::GetMinDmgMod 里的 switch(owner->getClass()): 按主人职业取"用于换算宠物伤害的强度"。
    // 返回 int32 是沿用旧核心的写法(旧核心 GetTotalAttackPowerValue 本就返回 int32);
    // 新核心该函数返回 float, 这里显式转回 int32 以保证数值一致。
    switch (owner->getClass())
    {
        case CLASS_HUNTER:
            return int32(owner->GetTotalAttackPowerValue(RANGED_ATTACK));
        case CLASS_DEATH_KNIGHT:
        case CLASS_SHAMAN:
            return int32(owner->GetTotalAttackPowerValue(BASE_ATTACK));
        case CLASS_PRIEST:
            return owner->SpellBaseDamageBonusDone(SPELL_SCHOOL_MASK_SHADOW);
        case CLASS_DRUID:
            return owner->SpellBaseDamageBonusDone(SPELL_SCHOOL_MASK_NATURE);
        case CLASS_WARLOCK:
        {
            // 旧核心: 火毁与暗毁取较高的一系
            int32 const fire   = owner->SpellBaseDamageBonusDone(SPELL_SCHOOL_MASK_FIRE);
            int32 const shadow = owner->SpellBaseDamageBonusDone(SPELL_SCHOOL_MASK_SHADOW);
            return std::max(fire, shadow);
        }
        default:
            return 0;
    }
}

void PetMod::ApplyDamageMod(Guardian* guardian, Player* owner, PetModTemplate const* temp,
                            float& minDamage, float& maxDamage) const
{
    float dmgAddPct = temp ? temp->dmgAddPct : 0.0f;

    if (guardian->GetEntry() == BLOODWORM_ENTRY)
        dmgAddPct = BLOODWORM_DMG_ADD_PCT;

    // 旧核心: `mindamage = mindamage + CalculatePct(base, DmgAddPct)` 中 base 是 int32,
    // CalculatePct 的返回值因此被截断为整数。这里同样先截断, 保证迁移前后数值一致。
    int32 const base  = GetOwnerPowerBase(owner);
    float const bonus = float(CalculatePct(base, dmgAddPct));

    minDamage += bonus;
    maxDamage += bonus;

    if (owner->getClass() != CLASS_HUNTER)
        return;

    // 旧核心: 按主人的 UNIT_FIELD_MIN/MAXRANGEDDAMAGE 再补一档百分比(与上面 base 无关)
    float const ownerMin = owner->GetFloatValue(UNIT_FIELD_MINRANGEDDAMAGE);
    float const ownerMax = owner->GetFloatValue(UNIT_FIELD_MAXRANGEDDAMAGE);

    if (owner->HasAura(HUNTER_RANGED_DMG_AURA_30))
    {
        minDamage += ownerMin * 0.3f;
        maxDamage += ownerMax * 0.3f;
    }
    else if (owner->HasAura(HUNTER_RANGED_DMG_AURA_20))
    {
        minDamage += ownerMin * 0.2f;
        maxDamage += ownerMax * 0.2f;
    }

    // 注意: 旧核心这条是**独立**判断(不是 else if), 19549 可与上面两条叠加
    if (owner->HasAura(HUNTER_RANGED_DMG_AURA_10))
    {
        minDamage += ownerMin * 0.1f;
        maxDamage += ownerMax * 0.1f;
    }
}

void PetMod::ApplyHealthMod(Guardian* guardian, Player* owner, PetModTemplate const* temp, float& maxHealth) const
{
    float hpAddPct = temp ? temp->hpAddPct : 0.0f;

    if (guardian->GetEntry() == BLOODWORM_ENTRY)
        hpAddPct = BLOODWORM_HP_ADD_PCT;

    uint32 const ownerMaxHealth = owner->GetMaxHealth();

    // 旧核心: base 是 uint32, CalculatePct 的返回值同样被截断为整数
    maxHealth += float(CalculatePct(ownerMaxHealth, hpAddPct));

    if (owner->getClass() != CLASS_HUNTER)
        return;

    for (auto const& bonus : HUNTER_HEALTH_AURAS)
    {
        if (owner->HasAura(bonus.aura))
        {
            maxHealth += ownerMaxHealth * bonus.pct;
            break;
        }
    }
}

void PetMod::ApplyArmorLimit(Guardian* /*guardian*/, PetModTemplate const* temp, float& armor) const
{
    // 旧 PetMod::GetArmorLimit: 只有配置了该职业的行才夹上限; 未配置 => 完全不处理
    if (!temp)
        return;

    armor = std::min(armor, temp->armorLimit);
}

void PetMod::ApplyMods(Guardian* guardian)
{
    if (!guardian)
        return;

    // 旧核心在此处判"主人必须是玩家", 非玩家主人的宠物不参与本模块修正
    Unit* const ownerUnit = guardian->GetOwner();

    if (!ownerUnit)
        return;

    Player* owner = ownerUnit->ToPlayer();

    if (!owner)
        return;

    // ★ 与 ZoneAura 同理: OnAllCreatureUpdate 在不同地图上是并行执行的(MapUpdater 多线程),
    //   本容器是模块自管的共享状态, 必须加锁。见 MIGRATION_PROGRESS.md §6.2。
    //   临界区只含"读当前值 + 读写快照", 属性计算在锁外完成。
    GuardianSnapshot snapshot;

    {
        std::lock_guard<std::mutex> guard(_mutex);
        snapshot = _applied[guardian->GetGUID()];
    }

    float  const curMinDamage = guardian->GetFloatValue(UNIT_FIELD_MINDAMAGE);
    float  const curMaxDamage = guardian->GetFloatValue(UNIT_FIELD_MAXDAMAGE);
    uint32 const curMaxHealth = guardian->GetMaxHealth();
    uint32 const curArmor     = guardian->GetArmor();

    PetModTemplate const* temp = GetTemplate(owner->getClass());

    // ---------- 伤害 ----------
    // 值没变 => 引擎没有重算过(或重算结果与上次完全一致), 跳过, 避免每 tick 产生多余的属性写包
    if (curMinDamage != snapshot.minDamage || curMaxDamage != snapshot.maxDamage)
    {
        float minDamage = curMinDamage;
        float maxDamage = curMaxDamage;

        ApplyDamageMod(guardian, owner, temp, minDamage, maxDamage);

        if (minDamage != curMinDamage)
            guardian->SetStatFloatValue(UNIT_FIELD_MINDAMAGE, minDamage);

        if (maxDamage != curMaxDamage)
            guardian->SetStatFloatValue(UNIT_FIELD_MAXDAMAGE, maxDamage);

        // 回读而非直接记 minDamage: SetStatFloatValue 写进去的一定是最终值, 避免浮点/夹取导致的
        // "记的值 != 实际值" 从而每 tick 重复写
        snapshot.minDamage = guardian->GetFloatValue(UNIT_FIELD_MINDAMAGE);
        snapshot.maxDamage = guardian->GetFloatValue(UNIT_FIELD_MAXDAMAGE);
    }

    // ---------- 最大血量 ----------
    if (curMaxHealth != snapshot.maxHealth)
    {
        float maxHealth = float(curMaxHealth);

        ApplyHealthMod(guardian, owner, temp, maxHealth);

        if (uint32(maxHealth) != curMaxHealth)
            guardian->SetMaxHealth(uint32(maxHealth));

        snapshot.maxHealth = guardian->GetMaxHealth();
    }

    // ---------- 护甲上限 ----------
    if (curArmor != snapshot.armor)
    {
        float armor = float(curArmor);

        ApplyArmorLimit(guardian, temp, armor);

        if (int32(armor) != int32(curArmor))
            guardian->SetArmor(int32(armor));

        snapshot.armor = guardian->GetArmor();
    }

    {
        std::lock_guard<std::mutex> guard(_mutex);
        _applied[guardian->GetGUID()] = snapshot;
    }
}

void PetMod::ForgetGuardian(ObjectGuid const& guid)
{
    std::lock_guard<std::mutex> guard(_mutex);
    _applied.erase(guid);
}

float PetMod::GetSpAddPct(Unit* owner)
{
    // [死代码, 按约定保留] 旧核心与新核心都**没有人调用**本函数(全库检索只有这一处定义)。
    // 配置列 `根据玩家伤害增加法术伤害百分比` 目前只有本函数读取。
    // 若后续功能需要"按主人职业取宠物法伤系数", 直接调用本函数即可, 不必再动数据层。
    if (!owner)
        return 0.0f;

    PetModTemplate const* temp = GetTemplate(owner->getClass());
    return temp ? temp->spAddPct : 0.0f;
}
