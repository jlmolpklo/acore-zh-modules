#include "CombatBalance.h"

#include <algorithm>

#include "DatabaseEnv.h"
#include "Log.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "Switch.h"
#include "Unit.h"

void CombatBalance::Load()
{
    std::lock_guard<std::mutex> guard(_loadMutex);

    // ---- 开关与参数(来源: mod-zh-base 的 __通用配置 / sSwitch, 手工 .reload config 后即时生效) ----
    // ⚠️ 依赖顺序: 模块脚本按字母序注册(base < custom) ⇒ 本 Load 触发时 sSwitch->Load() 已完成。
    //    参数缺失/非法时保留当前值(默认值见 CombatBalance.h 成员初始化), 不做破坏性回退。
    _enabled.store(sSwitch->GetOnOff(ST_HASTE_BALANCE), std::memory_order_relaxed);

    int32 physThreshold = sSwitch->GetValueByIndex(ST_HASTE_BALANCE_PHYS, 1);
    int32 physRate = sSwitch->GetValueByIndex(ST_HASTE_BALANCE_PHYS, 2);
    int32 physCap = sSwitch->GetValueByIndex(ST_HASTE_BALANCE_PHYS, 3);
    if (physThreshold >= 0)
        _physThresholdPct.store(uint32(physThreshold), std::memory_order_relaxed);
    if (physRate > 0)
        _physRatePermille.store(uint32(physRate), std::memory_order_relaxed);
    if (physCap > 0)
        _physCapPct.store(uint32(physCap), std::memory_order_relaxed);

    int32 casterCap = sSwitch->GetValueByIndex(ST_HASTE_BALANCE_CASTER, 1);
    int32 casterKeep = sSwitch->GetValueByIndex(ST_HASTE_BALANCE_CASTER, 2);
    if (casterCap >= 0)
        _casterCapPct.store(uint32(casterCap), std::memory_order_relaxed);
    if (casterKeep > 0 && casterKeep <= 100)
        _casterKeepPct.store(uint32(casterKeep), std::memory_order_relaxed);

    // ---- 名单表(世界库自管表 _平衡_急速技能名单) ----
    auto tables = std::make_unique<NameTables>();

    uint32 whiteCount = 0;
    uint32 blackCount = 0;
    if (QueryResult result = WorldDatabase.Query("SELECT `技能ID`, `名单类型` FROM `_平衡_急速技能名单`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 spellId = fields[0].Get<uint32>();
            uint32 listType = fields[1].Get<uint32>();

            if (!spellId)
                continue;

            if (listType == 2)
            {
                tables->blacklist.insert(spellId);
                ++blackCount;
            }
            else
            {
                tables->whitelist.insert(spellId);
                ++whiteCount;
            }
        } while (result->NextRow());
    }

    _graveyard.emplace_back(std::move(tables));
    _tables.store(_graveyard.back().get(), std::memory_order_release);

    LOG_INFO("modules.mod-zh-custom", "CombatBalance: 急速平衡已装载 (开关={}, 名单 白{}/黑{}).",
        _enabled.load() ? "开" : "关", whiteCount, blackCount);
}

void CombatBalance::ModifySpellDamage(Unit* /*target*/, Unit* attacker, int32& damage, SpellInfo const* spellInfo)
{
    if (!_enabled.load(std::memory_order_relaxed) || damage <= 0 || !attacker || !attacker->IsPlayer() || !spellInfo)
        return;

    ApplyBalance(attacker->ToPlayer(), spellInfo, damage);
}

void CombatBalance::ModifyPeriodicDamage(Unit* /*target*/, Unit* attacker, uint32& damage, SpellInfo const* spellInfo)
{
    if (!_enabled.load(std::memory_order_relaxed) || !damage || !attacker || !attacker->IsPlayer() || !spellInfo)
        return;

    ApplyBalance(attacker->ToPlayer(), spellInfo, damage);
}

template <typename T>
void CombatBalance::ApplyBalance(Player* caster, SpellInfo const* spellInfo, T& damage)
{
    uint32 spellId = spellInfo->Id;

    if (IsBlacklisted(spellId))
        return;

    bool isPhys = spellInfo->DmgClass == SPELL_DAMAGE_CLASS_MELEE
        || spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED
        || IsWhitelisted(spellId);

    if (isPhys)
    {
        // [B] 物理技能补偿: 过剩急速 -> 技能伤害加成(带上限)。
        // 猎人系(DmgClass RANGED)技能用远程急速评级, 其余(含白名单兜底的 AP 类技能)用近战急速评级。
        CombatRating rating = spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED ? CR_HASTE_RANGED : CR_HASTE_MELEE;
        float hastePct = caster->GetRatingBonusValue(rating) * 100.0f;

        float threshold = float(_physThresholdPct.load(std::memory_order_relaxed));
        if (hastePct <= threshold)
            return;

        float excess = hastePct - threshold;
        float rate = float(_physRatePermille.load(std::memory_order_relaxed)) / 1000.0f;
        float cap = float(_physCapPct.load(std::memory_order_relaxed));
        float bonusPct = std::min(excess * rate, cap);

        damage = T(damage * ((100.0f + bonusPct) / 100.0f));
    }
    else if (spellInfo->DmgClass == SPELL_DAMAGE_CLASS_MAGIC)
    {
        // [C] 法系软上限: 急速评级超过阈值后, 伤害端按"超出部分保留比例"折算,
        // 使急速等级对法系 DPS 的贡献在阈值后不再线性增长:
        //   DPS ∝ (1 + 急速); 折算后 = (1 + 急速) * (1 + 有效急速) / (1 + 急速) = (1 + 有效急速) = 常数。
        float hastePct = caster->GetRatingBonusValue(CR_HASTE_SPELL) * 100.0f;

        float cap = float(_casterCapPct.load(std::memory_order_relaxed));
        if (hastePct <= cap)
            return;

        float keep = float(_casterKeepPct.load(std::memory_order_relaxed)) / 100.0f;
        float effPct = cap + (hastePct - cap) * keep;
        float scale = (100.0f + effPct) / (100.0f + hastePct);

        damage = T(damage * scale);
    }
}

// 显式实例化: 直伤(int32) 与 DOT 跳伤(uint32) 两种签名
template void CombatBalance::ApplyBalance<int32>(Player*, SpellInfo const*, int32&);
template void CombatBalance::ApplyBalance<uint32>(Player*, SpellInfo const*, uint32&);

bool CombatBalance::IsWhitelisted(uint32 spellId) const
{
    if (NameTables const* tables = _tables.load(std::memory_order_acquire))
        return tables->whitelist.count(spellId) > 0;

    return false;
}

bool CombatBalance::IsBlacklisted(uint32 spellId) const
{
    if (NameTables const* tables = _tables.load(std::memory_order_acquire))
        return tables->blacklist.count(spellId) > 0;

    return false;
}
