#include "SpellMod.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "CellImpl.h"
#include "Command.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "GridNotifiers.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "Requirement.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellHistory.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Tokenize.h"
#include "Unit.h"
#include "WorldSession.h"

// ==================================================================================================
// 技能调整 (SpellMod) —— 序位 27, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/SpellMod/SpellMod.cpp (1305 行)
//
// 与旧实现的结构差异(逐项行为差异见 SpellModHooks.cpp 文件头):
//   1) 表名只保留中文分支(旧核心的 `CONFIG_ZHCN_DB` 双分支在新核心不存在);
//   2) 旧核心的 16 个全局容器收进 SpellMod 的成员, 读写统一走 _mutex;
//   3) 旧核心"每次登录查一次 account_spells 表"改为启动时全量载入 +
//      登出时同步追加内存副本(见 LearnAccountSpell / InsertAccountSpell);
//   4) `_技能_目标限制` 不加载 —— 旧核心把它读进 SpellInfo::CusTargetMask,
//      但该字段全库没有任何消费点(HasCusTargetMask 零调用), 属"存而不读", 行为无差异;
//   5) `_spellmod_aura_on_spell` 不加载、不建表 —— 旧核心那两行从表名到列名整段被注释掉,
//      且**只有英文名、没有中文分支**, 说明该表在线上库根本不存在。
//      不要为它编一个中文名(参见 CONVENTIONS.md §4 "表名一律回旧核心源码核对")。
//
// ★ 锁纪律: 所有对外函数都是"锁内取副本 -> 解锁 -> 再动作"。任何回调进核心的调用
//   (learnSpell / RemoveAura / CastSpell / HealBySpell / DoCommand)一律在锁外执行,
//   否则核心回调可能再次进入本类(CastSpell -> CanPrepare -> Enable)造成自死锁。
// ==================================================================================================

namespace
{
    // 旧核心提供的默认目标检索半径(Player.h 里的常量, 新核心已移除, 原样保留取值)
    constexpr float DEFAULT_TARGET_RANGE = 30.0f;

    // 旧 SpellMod::AuraTrigger 里的 procFlags 位映射(表里的 1/2/4/7 是"近战/远程/法术"的组合位)
    uint32 ConvertProcFlags(uint32 raw)
    {
        switch (raw)
        {
            case 1: return 20;                  // 物理
            case 2: return 320;                 // 远程
            case 4: return 81920;               // 法术
            case 7: return 20 + 320 + 81920;    // 全部
            case 3: return 20 + 320;
            case 5: return 20 + 81920;
            case 6: return 320 + 81920;
            default: return 0;
        }
    }

    // ----------------------------------------------------------------------------------------------
    // `_技能.施法时间` / `_技能.持续时间` 的覆写手法 (★ 已知差异, 详见 SpellModHooks.cpp [已知差异 6])
    //
    // 旧核心直接改了 `SpellInfo::CalcCastTime()` 与 `SpellInfo::GetDuration()` 的实现
    // (旧 SpellInfo.cpp:2296 / 2281), 新核心这两个函数都没有脚本钩子, 且没有别的落点。
    //
    // 本模块退一步: 在**加载期**把 SpellInfo 的 DBC 指针指向一个数值相同的既有 DBC 条目。
    //   · GetDuration() 读 DurationEntry->Duration[0]  -> 命中配置的持续时间
    //   · GetMaxDuration() 读 DurationEntry->Duration[2] -> 用 FindDurationEntry 的第二个参数保住原值
    //   · CalcCastTime() 读 CastTimeEntry->CastTime    -> 命中配置的施法时间
    //
    // 与旧核心的差异(不能声称"完全一致"):
    //   (a) 必须存在数值相同的 DBC 条目, 否则放弃覆写并打 WARN; 旧核心直接返回配置值, 不依赖 DBC。
    //   (b) 旧核心只改 getter 的返回值, DBC 指针本身不变; 本模块改了指针, 于是**所有读该指针的
    //       代码**都会看到新值。已核对全部消费点:
    //         CastTimeEntry  : SpellInfo.cpp:2755/2758(CalcCastTime 目标) / SpellAuras.cpp:2288
    //                          (proc 攻速) / Spell.cpp:4708,4790(IsTriggered 快速路径的
    //                          `CastTimeEntry->CastTime > 0` 判定) / cs_spellinfo.cpp:876(调试输出)
    //         DurationEntry  : SpellInfo.cpp:2740/2747(目标) / SpellAuras.cpp:804
    //                          (`IsPassive() && !DurationEntry` 的**判空**) /
    //                          boss_onyxia.cpp:532(按 ID==328 判 Deep Breath) / cs_spellinfo.cpp:879
    //       其中 SpellAuras.cpp:804 与 Spell.cpp:4708/4790 两处判空/判正分支可能因此翻转,
    //       前者只影响"原本无 DurationEntry 的被动技能", 后者只影响"原本 CastTime=0 的技能"。
    // ----------------------------------------------------------------------------------------------
    SpellCastTimesEntry const* FindCastTimeEntry(int32 want)
    {
        for (uint32 i = 0; i < sSpellCastTimesStore.GetNumRows(); ++i)
            if (SpellCastTimesEntry const* entry = sSpellCastTimesStore.LookupEntry(i))
                if (entry->CastTime == want)
                    return entry;

        return nullptr;
    }

    // keepMaxDuration 必须一起匹配: 旧核心只改了 GetDuration(Duration[0]),
    // **没有**改 GetMaxDuration(Duration[2]), 这里跟着保留, 避免悄悄改变光环最大持续时间。
    SpellDurationEntry const* FindDurationEntry(int32 want, int32 keepMaxDuration)
    {
        for (uint32 i = 0; i < sSpellDurationStore.GetNumRows(); ++i)
            if (SpellDurationEntry const* entry = sSpellDurationStore.LookupEntry(i))
                if (entry->Duration[0] == want && entry->Duration[2] == keepMaxDuration)
                    return entry;

        return nullptr;
    }

    // 旧 Tokenizer(str, ' ') 的等价实现: 空白分隔的技能 ID 列表
    std::vector<uint32> SplitIds(std::string const& text)
    {
        std::vector<uint32> ids;

        for (std::string_view token : Acore::Tokenize(text, ' ', false))
        {
            if (token.empty())
                continue;

            uint32 const id = uint32(std::atol(std::string(token).c_str()));

            if (id)
                ids.push_back(id);
        }

        return ids;
    }

    // 旧核心 吸血类型 列的中文取值 -> 枚举(见旧 SpellMod.cpp:222-244)
    LeechTypes ParseLeechType(char const* text)
    {
        if (!text)
            return LEECH_TYPE_NONE;

        if (strcmp(text, "自身当前生命值百分比") == 0)
            return LEECH_TYPE_SELF_CUR_PCT;

        if (strcmp(text, "自身最大生命值百分比") == 0)
            return LEECH_TYPE_SELF_MAX_PCT;

        if (strcmp(text, "目标当前生命值百分比") == 0)
            return LEECH_TYPE_TARGET_CUR_PCT;

        if (strcmp(text, "目标最大生命值百分比") == 0)
            return LEECH_TYPE_TARGET_MAX_PCT;

        if (strcmp(text, "固定数值") == 0)
            return LEECH_TYPE_STATIC;

        if (strcmp(text, "技能伤害百分比") == 0)
            return LEECH_TYPE_DAMGE_PCT;

        return LEECH_TYPE_NONE;
    }

    // 旧 SpellMod::GetParams_PctOnStat(SpellMod.cpp:489-533)
    // 返回的 auraType 为 0(SPELL_AURA_NONE) 表示该槽位不生效。
    void ParseAuraTypePctOnStat(char const* strAuraType, char const* strStatType,
                                uint32& auraType, int32& misc, int32& miscB)
    {
        int32 stat = -1;

        if (strAuraType == nullptr || strStatType == nullptr)
            return;

        if (strcmp(strStatType, "精神") == 0)
            stat = STAT_SPIRIT;
        else if (strcmp(strStatType, "力量") == 0)
            stat = STAT_STRENGTH;
        else if (strcmp(strStatType, "敏捷") == 0)
            stat = STAT_AGILITY;
        else if (strcmp(strStatType, "耐力") == 0)
            stat = STAT_STAMINA;
        else if (strcmp(strStatType, "智力") == 0)
            stat = STAT_INTELLECT;

        if (strcmp(strAuraType, "法术强度") == 0)
        {
            auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
            misc     = SPELL_SCHOOL_MASK_MAGIC;
            miscB    = stat;
        }

        if (strcmp(strAuraType, "近战攻击强度") == 0)
        {
            auraType = SPELL_AURA_MOD_ATTACK_POWER_OF_STAT_PERCENT;
            misc     = stat;
        }

        if (strcmp(strAuraType, "远程攻击强度") == 0)
        {
            auraType = SPELL_AURA_MOD_RANGED_ATTACK_POWER_OF_STAT_PERCENT;
            misc     = stat;
        }

        if (strcmp(strAuraType, "治疗效果") == 0)
        {
            auraType = SPELL_AURA_MOD_SPELL_HEALING_OF_STAT_PERCENT;
            misc     = stat;
        }
    }

    // 旧 SpellMod::GetParams_Pct(SpellMod.cpp:536-786)
    void ParseAuraTypePct(char const* strAuraType, char const* strModType,
                          uint32& auraType, int32& misc, int32& miscB)
    {
        if (strAuraType == nullptr || strModType == nullptr)
            return;

        if (strcmp(strAuraType, "施法速度") == 0)
            auraType = SPELL_AURA_MOD_CASTING_SPEED_NOT_STACK;

        if (strcmp(strAuraType, "近战攻击速度") == 0)
            auraType = SPELL_AURA_MOD_MELEE_HASTE;

        if (strcmp(strAuraType, "远程攻击速度") == 0)
            auraType = SPELL_AURA_MOD_RANGED_HASTE;

        if (strcmp(strAuraType, "造成暴击伤害") == 0)
        {
            auraType = SPELL_AURA_MOD_CRIT_DAMAGE_BONUS;
            misc     = SPELL_SCHOOL_MASK_ALL;
        }

        bool const pct = strcmp(strModType, "百分比") == 0;

        if (strcmp(strAuraType, "生命值") == 0)
            auraType = pct ? SPELL_AURA_MOD_INCREASE_HEALTH_PERCENT : SPELL_AURA_MOD_INCREASE_HEALTH;

        if (strcmp(strAuraType, "全属性") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_PERCENT_STAT : SPELL_AURA_MOD_STAT;
            misc     = -1;
        }

        if (strcmp(strAuraType, "耐力") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_PERCENT_STAT : SPELL_AURA_MOD_STAT;
            misc     = STAT_STAMINA;
        }

        if (strcmp(strAuraType, "敏捷") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_PERCENT_STAT : SPELL_AURA_MOD_STAT;
            misc     = STAT_AGILITY;
        }

        if (strcmp(strAuraType, "力量") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_PERCENT_STAT : SPELL_AURA_MOD_STAT;
            misc     = STAT_STRENGTH;
        }

        if (strcmp(strAuraType, "智力") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_PERCENT_STAT : SPELL_AURA_MOD_STAT;
            misc     = STAT_INTELLECT;
        }

        // 注意: 旧核心这里写的是 STAT_STRENGTH(应为 STAT_SPIRIT), 是旧实现的既有缺陷。
        // 按"保留旧行为"原则原样复刻 —— 线上若已有依赖该行为的配置, 改动会产生可感知差异。
        if (strcmp(strAuraType, "精神") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_PERCENT_STAT : SPELL_AURA_MOD_STAT;
            misc     = STAT_STRENGTH;
        }

        if (strcmp(strAuraType, "近战攻击强度") == 0)
            auraType = pct ? SPELL_AURA_MOD_ATTACK_POWER_PCT : SPELL_AURA_MOD_ATTACK_POWER;

        if (strcmp(strAuraType, "远程攻击强度") == 0)
            auraType = pct ? SPELL_AURA_MOD_RANGED_ATTACK_POWER_PCT : SPELL_AURA_MOD_RANGED_ATTACK_POWER;

        if (strcmp(strAuraType, "法术强度") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_DAMAGE_DONE;

            misc = SPELL_SCHOOL_MASK_MAGIC;
        }

        if (strcmp(strAuraType, "奥术法术强度") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_DAMAGE_DONE;

            misc = SPELL_SCHOOL_MASK_ARCANE;
        }

        if (strcmp(strAuraType, "火焰法术强度") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_DAMAGE_DONE;

            misc = SPELL_SCHOOL_MASK_FIRE;
        }

        if (strcmp(strAuraType, "冰霜法术强度") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_DAMAGE_DONE;

            misc = SPELL_SCHOOL_MASK_FROST;
        }

        if (strcmp(strAuraType, "神圣法术强度") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_DAMAGE_DONE;

            misc = SPELL_SCHOOL_MASK_HOLY;
        }

        if (strcmp(strAuraType, "暗影法术强度") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_DAMAGE_DONE;

            misc = SPELL_SCHOOL_MASK_SHADOW;
        }

        if (strcmp(strAuraType, "自然法术强度") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_DAMAGE_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_DAMAGE_DONE;

            misc = SPELL_SCHOOL_MASK_NATURE;
        }

        if (strcmp(strAuraType, "治疗效果") == 0)
        {
            if (pct)
            {
                auraType = SPELL_AURA_MOD_SPELL_HEALING_OF_STAT_PERCENT;
                miscB    = -1000;
            }
            else
                auraType = SPELL_AURA_MOD_HEALING;

            misc = SPELL_SCHOOL_MASK_MAGIC;
        }

        if (strcmp(strAuraType, "造成所有伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_ALL;
        }

        if (strcmp(strAuraType, "造成物理伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_NORMAL;
        }

        if (strcmp(strAuraType, "造成法术伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_MAGIC;
        }

        if (strcmp(strAuraType, "造成奥术伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_ARCANE;
        }

        if (strcmp(strAuraType, "造成火焰伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_FIRE;
        }

        if (strcmp(strAuraType, "造成冰霜伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_FROST;
        }

        if (strcmp(strAuraType, "造成神圣伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_HOLY;
        }

        if (strcmp(strAuraType, "造成暗影伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_SHADOW;
        }

        if (strcmp(strAuraType, "造成自然伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_DONE : SPELL_AURA_MOD_DAMAGE_DONE;
            misc     = SPELL_SCHOOL_MASK_NATURE;
        }

        if (strcmp(strAuraType, "受到所有伤害") == 0)
        {
            auraType = pct ? SPELL_AURA_MOD_DAMAGE_PERCENT_TAKEN : SPELL_AURA_MOD_DAMAGE_TAKEN;
            misc     = SPELL_SCHOOL_MASK_ALL;
        }
    }
}

void SpellMod::Load()
{
    std::lock_guard<std::mutex> guard(_mutex);

    _spellMods.clear();
    _baseMods.clear();
    _auraTriggers.clear();
    _mounts.clear();
    _auraModClassSpells.clear();
    _auraModStats.clear();
    _auraPcts.clear();
    _auraStackTriggers.clear();
    _auraTriggerOnDeaths.clear();
    _onLearnCommands.clear();
    _onRemoveCommands.clear();
    _spellLeeches.clear();
    _auraLeeches.clear();
    _accountSpells.clear();

    // ----------------------------------------------------------------------------------------------
    // 1) `_技能` —— 主表
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 技能ID,释放技能需求模板ID,伤害倍率,治疗倍率,是否账号绑定,是否禁用,施法时间,持续时间,"
        "冷却时间,触发机率,周期时间1,周期时间2,周期时间3 FROM _技能"))
    {
        do
        {
            Field* fields = result->Fetch();

            SpellModTemplate temp;
            temp.reqId       = fields[1].Get<uint32>();
            temp.dmgMod      = fields[2].Get<float>();
            temp.healMod     = fields[3].Get<float>();
            temp.accountBind = fields[4].Get<bool>();
            temp.disable     = fields[5].Get<bool>();
            temp.castingTime = fields[6].Get<uint32>();
            temp.duration    = fields[7].Get<uint32>();
            temp.cooldown    = fields[8].Get<uint32>();
            temp.procChance  = fields[9].Get<uint32>();

            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
                temp.periodic[i] = fields[10 + i].Get<uint32>();

            _spellMods[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 2) `_技能_数据库修改` —— 运行时改写 SpellInfo + 光环触发第一段的触发法术来源
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT spellId, Effect1,Effect2,Effect3,"
        "AuraName1,AuraName2,AuraName3,MiscValue1,MiscValue2,MiscValue3,"
        "BasePoints1,BasePoints2,BasePoints3,"
        "SpellMaskA1,SpellMaskA2,SpellMaskA3,"
        "SpellMaskB1,SpellMaskB2,SpellMaskB3,"
        "SpellMaskC1,SpellMaskC2,SpellMaskC3,"
        "EffectTarget1,EffectTarget2,EffectTarget3,"
        "targetspell1,targetspell2,targetspell3,"
        "cooldown,targetflag,chance,charges,SpellFamilyName FROM _技能_数据库修改"))
    {
        do
        {
            Field* fields = result->Fetch();

            SpellModBaseTemplate temp;

            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                temp.effect[i]                = fields[1 + i].Get<uint32>();
                temp.effectApplyAuraName[i]   = fields[4 + i].Get<uint32>();
                temp.effectMiscValue[i]       = fields[7 + i].Get<int32>();
                temp.effectBasePoints[i]      = fields[10 + i].Get<int32>();
                temp.effectSpellClassMask[i]  = flag96(fields[13 + i * 3].Get<uint32>(),
                                                       fields[14 + i * 3].Get<uint32>(),
                                                       fields[15 + i * 3].Get<uint32>());
                temp.effectImplicitTargetA[i] = fields[22 + i].Get<uint32>();
                temp.effectTriggerSpell[i]    = fields[25 + i].Get<uint32>();
            }

            temp.recoveryTime    = fields[28].Get<int32>();
            temp.procFlags       = ConvertProcFlags(fields[29].Get<uint32>());
            // 旧核心这里取的是 GetFloat(), 赋给 uint32 字段时截断。
            // 本模块保持同一取法(而不是"顺手改成 GetUInt32"): MySQL 端 FLOAT 列经
            // GetUInt32() 走 val_int() -> 截断, 与 GetFloat() 再截断在正数上等价,
            // 但保留原取法可以避免将来列类型改动时出现口径漂移。
            temp.procChance      = uint32(fields[30].Get<float>());
            temp.procCharges     = fields[31].Get<int32>();
            temp.spellFamilyName = fields[32].Get<uint32>();

            _baseMods[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 3) `_技能_光环触发`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 光环ID,攻强百分比增加基础值1,攻强百分比增加基础值2,攻强百分比增加基础值3,"
        "法伤百分比增加基础值1,法伤百分比增加基础值2,法伤百分比增加基础值3,"
        "链接技能组,触发几率,触发技能组,冷却时间,忽略目标类型,目标最大数量,目标范围,触发类型 FROM _技能_光环触发"))
    {
        do
        {
            Field* fields = result->Fetch();

            AuraTriggerSpellTemplate temp;

            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                temp.bpApPct[i] = fields[1 + i].Get<float>();
                temp.bpSpPct[i] = fields[4 + i].Get<float>();
            }

            temp.linkSpellData    = SplitIds(fields[7].Get<std::string>());
            // 旧实现是 GetUInt32() 取整后赋给 float 字段, 这里保持一致(不做"顺手修正")
            temp.procChance       = float(fields[8].Get<uint32>());
            temp.triggerSpellData = SplitIds(fields[9].Get<std::string>());
            temp.cooldown         = fields[10].Get<uint32>();
            temp.ignoreMask       = fields[11].Get<uint32>();
            temp.targets          = fields[12].Get<uint32>();
            temp.targetRange      = fields[13].Get<float>();
            // 注意: 光环触发表的"触发类型"列旧核心**不做**位映射(与 `_技能_数据库修改` 不同)
            temp.procFlags        = fields[14].Get<uint32>();
            temp.auraId           = fields[0].Get<uint32>();

            _auraTriggers[temp.auraId] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 4) `_技能_吸血技能`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 吸血技能ID,吸血几率,吸血类型,基础值,吸血是否附带伤害,需要满足的光环ID FROM _技能_吸血技能"))
    {
        do
        {
            Field* fields = result->Fetch();

            SpellLeechTemplate temp;
            temp.spellId    = fields[0].Get<uint32>();
            temp.chance     = fields[1].Get<float>();
            temp.type       = ParseLeechType(fields[2].Get<std::string>().c_str());
            temp.basePoints = fields[3].Get<float>();
            temp.addDmg     = fields[4].Get<bool>();
            temp.meetAura   = fields[5].Get<uint32>();

            _spellLeeches.push_back(temp);
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 5) `_技能_吸血光环`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 吸血光环技能ID,吸血几率,吸血类型,基础值,吸血是否附带伤害 FROM _技能_吸血光环"))
    {
        do
        {
            Field* fields = result->Fetch();

            AuraLeechTemplate temp;
            temp.chance     = fields[1].Get<float>();
            temp.type       = ParseLeechType(fields[2].Get<std::string>().c_str());
            temp.basePoints = fields[3].Get<float>();
            temp.addDmg     = fields[4].Get<bool>();
            temp.auraId     = fields[0].Get<uint32>();

            _auraLeeches[temp.auraId] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 6) `_技能_职业全局光环` —— 加载期改写 SpellInfo 的家族/效果
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT aura, spellfamily,type1,op1,value1,"
        "type2,op2,value2,type3,op3,value3 FROM _技能_职业全局光环"))
    {
        do
        {
            Field* fields = result->Fetch();

            AuraModClassSpellTemplate temp;
            temp.familyName = fields[1].Get<uint32>();

            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                temp.type[i]  = fields[2 + i * 3].Get<uint32>();
                temp.op[i]    = fields[3 + i * 3].Get<uint32>();
                temp.value[i] = fields[4 + i * 3].Get<int32>();
            }

            _auraModClassSpells[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 7) `_技能_主属性转换`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 光环技能ID,光环类型1,属性类型1,转换百分比1,光环类型2,属性类型2,转换百分比2,"
        "光环类型3,属性类型3,转换百分比3 FROM _技能_主属性转换"))
    {
        do
        {
            Field* fields = result->Fetch();

            AuraModStatTemplate temp;

            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                uint32 auraType = 0;
                int32  misc     = 0;
                int32  miscB    = 0;

                ParseAuraTypePctOnStat(fields[1 + i * 3].Get<std::string>().c_str(),
                                       fields[2 + i * 3].Get<std::string>().c_str(), auraType, misc, miscB);

                temp.auraType[i]   = auraType;
                temp.misc[i]       = misc;
                temp.miscB[i]      = miscB;
                temp.basePoints[i] = fields[3 + i * 3].Get<int32>();
            }

            _auraModStats[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 8) `_技能_光环百分比效果`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 光环技能ID,效果类型1,提升类型1,提升数值1,效果类型2,提升类型2,提升数值2,"
        "效果类型3,提升类型3,提升数值3 FROM _技能_光环百分比效果"))
    {
        do
        {
            Field* fields = result->Fetch();

            AuraModStatTemplate temp;

            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                uint32 auraType = 0;
                int32  misc     = 0;
                int32  miscB    = 0;

                ParseAuraTypePct(fields[1 + i * 3].Get<std::string>().c_str(),
                                 fields[2 + i * 3].Get<std::string>().c_str(), auraType, misc, miscB);

                temp.auraType[i]   = auraType;
                temp.misc[i]       = misc;
                temp.miscB[i]      = miscB;
                temp.basePoints[i] = fields[3 + i * 3].Get<int32>();
            }

            _auraPcts[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 9) `_技能_光环叠加`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 光环技能ID, 叠加层数, 触发技能组, 触发技能后移除层数 FROM _技能_光环叠加"))
    {
        do
        {
            Field* fields = result->Fetch();

            AuraStackTriggerTemplate temp;
            temp.stacks        = fields[1].Get<uint32>();
            temp.triggerSpells = SplitIds(fields[2].Get<std::string>());
            temp.removeStacks  = fields[3].Get<uint32>();

            _auraStackTriggers[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 10) `_技能_光环死亡触发`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 光环技能ID, 冷却时间, 对攻击者施放技能ID, 对攻击者施放技能几率, "
        "对自身施放技能ID, 对自身施放技能几率, 是否阻止死亡 FROM _技能_光环死亡触发"))
    {
        do
        {
            Field* fields = result->Fetch();

            AuraTriggerOnDeathTemplate temp;
            temp.cooldown          = fields[1].Get<uint32>();
            temp.attackerSpell     = fields[2].Get<uint32>();
            temp.attackerChance    = fields[3].Get<float>();
            temp.selfSpell         = fields[4].Get<uint32>();
            temp.selfChance        = fields[5].Get<float>();
            temp.preventLastDamage = fields[6].Get<bool>();

            _auraTriggerOnDeaths[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 11) `_技能_当学习时` / 12) `_技能_当遗忘时` —— GM 命令组
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query("SELECT 技能ID, GM命令组 FROM _技能_当学习时"))
    {
        do
        {
            Field* fields = result->Fetch();
            _onLearnCommands[fields[0].Get<uint32>()] = fields[1].Get<std::string>();
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query("SELECT 技能ID, GM命令组 FROM _技能_当遗忘时"))
    {
        do
        {
            Field* fields = result->Fetch();
            _onRemoveCommands[fields[0].Get<uint32>()] = fields[1].Get<std::string>();
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 13) `_技能_骑术改变速度`
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = WorldDatabase.Query(
        "SELECT 主坐骑技能ID,60速度坐骑技能ID,100速度坐骑技能ID,150速度坐骑技能ID,280速度坐骑技能ID,"
        "310速度坐骑技能ID FROM _技能_骑术改变速度"))
    {
        do
        {
            Field* fields = result->Fetch();

            MountSpellTemplate temp;
            temp.mount60  = fields[1].Get<uint32>();
            temp.mount100 = fields[2].Get<uint32>();
            temp.mount150 = fields[3].Get<uint32>();
            temp.mount280 = fields[4].Get<uint32>();
            temp.mount310 = fields[5].Get<uint32>();

            _mounts[fields[0].Get<uint32>()] = temp;
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // 14) `account_spells` —— 账号共享法术(在**登录库**)
    // ----------------------------------------------------------------------------------------------
    if (QueryResult result = LoginDatabase.Query("SELECT account, spell FROM account_spells"))
    {
        do
        {
            Field* fields = result->Fetch();
            _accountSpells[fields[0].Get<uint32>()].push_back(fields[1].Get<uint32>());
        } while (result->NextRow());
    }

    // ----------------------------------------------------------------------------------------------
    // ★ 另外一张旧表本模块**不加载**:
    //     `_技能_目标限制` —— 旧核心读进 SpellInfo::CusTargetMask, 但该字段无任何消费点
    //   以及一张**不存在于线上库**的死表 `_spellmod_aura_on_spell`(旧核心整段注释, 且无中文分支)。
    //
    // 旧核心 14 张实际被读取的表 -> 本模块 14 个成员, 一对一。
    // ----------------------------------------------------------------------------------------------

    // 光环触发的运行期注册(写 spell_script_names / 补 spell_proc), 依赖上面两张表已就绪
    SyncAuraTriggerBindings();

    LOG_INFO("server.loading",
             ">> 已装载技能调整: 主表 {} / 数据库修改 {} / 光环触发 {} / 职业全局光环 {} / 主属性转换 {} / "
             "光环百分比 {} / 光环叠加 {} / 死亡触发 {} / 学习命令 {} / 遗忘命令 {} / 吸血 {} / 坐骑 {} / 账号法术 {} 个账号。",
             _spellMods.size(), _baseMods.size(), _auraTriggers.size(), _auraModClassSpells.size(),
             _auraModStats.size(), _auraPcts.size(), _auraStackTriggers.size(), _auraTriggerOnDeaths.size(),
             _onLearnCommands.size(), _onRemoveCommands.size(), _spellLeeches.size() + _auraLeeches.size(),
             _mounts.size(), _accountSpells.size());
}

// --------------------------------------------------------------------------------------------------
// 查询接口
// --------------------------------------------------------------------------------------------------
uint32 SpellMod::GetReqId(uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _spellMods.find(spellId);
    return itr != _spellMods.end() ? itr->second.reqId : 0;
}

float SpellMod::GetDmgMod(uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _spellMods.find(spellId);
    return itr != _spellMods.end() ? itr->second.dmgMod : 1.0f;
}

float SpellMod::GetHealMod(uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _spellMods.find(spellId);

    // 旧实现: `healMod == 0 ? 1.0f : healMod` —— 表里填 0 视为不调整
    if (itr == _spellMods.end())
        return 1.0f;

    return itr->second.healMod == 0.0f ? 1.0f : itr->second.healMod;
}

bool SpellMod::IsAccountBind(uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _spellMods.find(spellId);
    return itr != _spellMods.end() && itr->second.accountBind;
}

MountSpellTemplate const* SpellMod::GetMountTemplate(uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _mounts.find(spellId);
    return itr != _mounts.end() ? &itr->second : nullptr;
}

// --------------------------------------------------------------------------------------------------
// `_技能` 主表: 可用性判定
// --------------------------------------------------------------------------------------------------
bool SpellMod::Enable(Player* player, uint32 spellId)
{
    if (!player)
        return true;

    uint32 reqId = 0;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        auto const itr = _spellMods.find(spellId);

        // 未配置的技能一律放行
        if (itr == _spellMods.end())
            return true;

        if (itr->second.disable)
            return false;

        reqId = itr->second.reqId;
    }

    // 锁外调用: sReq 的提示/扣费会回调进核心(发送聊天消息), 持锁调用有死锁风险
    if (!sReq->Check(player, reqId))
        return false;

    sReq->Des(player, reqId);
    return true;
}

void SpellMod::OnUpdateZone(Player* player)
{
    if (!player)
        return;

    // 锁内只取"本模块配置了的所有技能 ID", 之后逐个走 Enable(与旧 OnUpdateZone 逐字一致)
    std::vector<uint32> spellIds;

    {
        std::lock_guard<std::mutex> guard(_mutex);
        spellIds.reserve(_spellMods.size());

        for (auto const& [spellId, temp] : _spellMods)
            spellIds.push_back(spellId);
    }

    for (uint32 spellId : spellIds)
    {
        if (!player->HasAura(spellId))
            continue;

        // 旧实现就是复用 Enable(含 sReq->Des 的提示副作用), 这里保持一致
        if (!Enable(player, spellId))
            player->RemoveAura(spellId);
    }
}

// --------------------------------------------------------------------------------------------------
// 账号共享法术
// --------------------------------------------------------------------------------------------------
void SpellMod::LearnAccountSpell(Player* player)
{
    if (!player || !player->GetSession())
        return;

    uint32 const accountId = player->GetSession()->GetAccountId();
    std::vector<uint32> spellIds;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        auto const itr = _accountSpells.find(accountId);

        if (itr == _accountSpells.end())
            return;

        spellIds = itr->second;
    }

    // 锁外调用: learnSpell 会触发 OnPlayerLearnSpell(-> RunSpellCommand -> 本类的锁)
    for (uint32 spellId : spellIds)
        if (!player->HasSpell(spellId))
            player->learnSpell(spellId, false);
}

void SpellMod::InsertAccountSpell(Player* player)
{
    if (!player || !player->GetSession())
        return;

    uint32 const accountId = player->GetSession()->GetAccountId();

    // 待落库的清单在锁内算好, 落库与内存同步都在锁外/单独完成
    std::vector<uint32> pending;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        for (auto const& [spellId, temp] : _spellMods)
        {
            if (!temp.accountBind || !player->HasSpell(spellId))
                continue;

            std::vector<uint32>& known = _accountSpells[accountId];

            if (std::find(known.begin(), known.end(), spellId) != known.end())
                continue;

            known.push_back(spellId);
            pending.push_back(spellId);
        }
    }

    // 旧核心用的是登录库预编译语句 LOGIN_INS_ACCOUNT_SPELL, 新核心没有该枚举, 改用变参版本
    for (uint32 spellId : pending)
        LoginDatabase.Execute("INSERT INTO account_spells (account, spell) VALUES ({}, {})", accountId, spellId);
}

// --------------------------------------------------------------------------------------------------
// SpellInfo 自定义属性(旧 SpellMgr.cpp:6460-6570)
// --------------------------------------------------------------------------------------------------
void SpellMod::ApplySpellCustomAttr(SpellInfo* spell)
{
    if (!spell)
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    // ---- 旧 SpellMgr.cpp:6460-6476 —— 主表覆写 procChance / 冷却 / 效果周期 ----------------
    if (auto const itr = _spellMods.find(spell->Id); itr != _spellMods.end())
    {
        SpellModTemplate const& temp = itr->second;

        if (temp.procChance != 0)
            spell->ProcChance = temp.procChance;

        if (temp.cooldown != 0)
            spell->RecoveryTime = temp.cooldown;

        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (temp.periodic[i] != 0)
                spell->Effects[i].Amplitude = temp.periodic[i];

        // 施法时间: 旧 SpellInfo.cpp:2296 —— 只有原本就有 CastTimeEntry 的技能才会被覆写
        // (旧实现是 `if (!CastTimeEntry || custime == 0) return 0;`, 无条目时直接返回 0 = 瞬发)
        if (temp.castingTime != 0 && spell->CastTimeEntry)
        {
            if (SpellCastTimesEntry const* entry = FindCastTimeEntry(int32(temp.castingTime)))
                spell->CastTimeEntry = entry;
            else
                LOG_WARN("server.loading",
                         ">> 技能调整: 技能 {} 配置的施法时间 {} 在 SpellCastTimes.dbc 中无同值条目, 该覆写未生效。",
                         spell->Id, temp.castingTime);
        }

        // 持续时间: 旧 SpellInfo.cpp:2281
        if (temp.duration != 0)
        {
            int32 const keepMax = spell->DurationEntry ? spell->DurationEntry->Duration[2] : 0;

            if (SpellDurationEntry const* entry = FindDurationEntry(int32(temp.duration), keepMax))
                spell->DurationEntry = entry;
            else
                LOG_WARN("server.loading",
                         ">> 技能调整: 技能 {} 配置的持续时间 {} 在 SpellDuration.dbc 中无同值条目, 该覆写未生效。",
                         spell->Id, temp.duration);
        }
    }

    // ---- 旧 SpellMgr.cpp:6505-6525 —— `_技能_职业全局光环` ---------------------------------
    if (auto const itr = _auraModClassSpells.find(spell->Id); itr != _auraModClassSpells.end())
    {
        AuraModClassSpellTemplate const& temp = itr->second;

        spell->SpellFamilyName = temp.familyName;

        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (temp.value[i] == 0)
                continue;

            spell->Effects[i].Effect         = SPELL_EFFECT_APPLY_AURA;
            spell->Effects[i].SpellClassMask = flag96(0xffffffff, 0xffffffff, 0xffffffff);
            spell->Effects[i].ApplyAuraName  = AuraType(temp.type[i]);
            spell->Effects[i].MiscValue      = int32(temp.op[i]);
            spell->Effects[i].BasePoints     = temp.value[i];
        }
    }

    // ---- 旧 SpellMgr.cpp:6527-6572 —— `_技能_主属性转换` 与 `_技能_光环百分比效果` ----------
    auto const applyAuraMod = [spell](std::unordered_map<uint32, AuraModStatTemplate> const& table)
    {
        auto const itr = table.find(spell->Id);

        if (itr == table.end())
            return;

        AuraModStatTemplate const& temp = itr->second;

        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (temp.auraType[i] == SPELL_AURA_NONE)
                continue;

            spell->Effects[i].Effect        = SPELL_EFFECT_APPLY_AURA;
            spell->Effects[i].ApplyAuraName = AuraType(temp.auraType[i]);
            spell->Effects[i].BasePoints    = temp.basePoints[i];
            spell->Effects[i].MiscValue     = temp.misc[i];
            spell->Effects[i].MiscValueB    = temp.miscB[i];
            spell->Effects[i].DieSides      = 0;
        }
    };

    applyAuraMod(_auraModStats);
    applyAuraMod(_auraPcts);
}

// --------------------------------------------------------------------------------------------------
// `_技能_当学习时` / `_技能_当遗忘时`
// --------------------------------------------------------------------------------------------------
bool SpellMod::RunSpellCommand(Player* player, uint32 spellId, bool learned)
{
    if (!player)
        return false;

    std::string command;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        auto const& table = learned ? _onLearnCommands : _onRemoveCommands;
        auto const  itr   = table.find(spellId);

        if (itr == table.end())
            return false;

        command = itr->second;

        // 防重入: 命令组自身可能再学习/遗忘法术(旧核心没有这层保护, 会无限递归)。
        // 这里对同一 spellId 加一层在执行标记, 属于"防崩溃"性质的最小加固, 不改变正常路径行为。
        if (!_runningSpellCommands.insert(spellId).second)
            return true;
    }

    sCustomCommand->DoCommand(player, command);

    {
        std::lock_guard<std::mutex> guard(_mutex);
        _runningSpellCommands.erase(spellId);
    }

    return true;
}

// --------------------------------------------------------------------------------------------------
// `_技能_光环叠加`(旧 Aura::SetStackAmount 内的一段)
// --------------------------------------------------------------------------------------------------
void SpellMod::CheckAuraStackTrigger(Unit* owner, Aura* aura)
{
    if (!owner || !aura)
        return;

    AuraStackTriggerTemplate temp;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        auto const itr = _auraStackTriggers.find(aura->GetId());

        if (itr == _auraStackTriggers.end())
            return;

        temp = itr->second;
    }

    uint32 const stackAmount = aura->GetStackAmount();

    // 旧实现判的是"等于"(不是 >=): 只有刚好叠到配置层数那一次才触发
    if (stackAmount != temp.stacks)
        return;

    // 旧核心此处做无符号减法, 配错(移除层数 > 当前层数)会回绕成巨大的 uint8;
    // 这里改为夹到 0, 属防崩溃加固, 正常配置下与旧行为完全一致。
    uint32 const remain = temp.removeStacks >= stackAmount ? 0 : stackAmount - temp.removeStacks;
    aura->SetStackAmount(uint8(remain));

    // 锁外施法: CastSpell 会走 CanPrepare(本类的 Enable), 持锁会自死锁
    for (uint32 triggerSpell : temp.triggerSpells)
        owner->CastSpell(owner, triggerSpell, true);
}

// --------------------------------------------------------------------------------------------------
// `_技能_光环死亡触发`(旧 Unit::DealDamage 致死分支内的一段)
// --------------------------------------------------------------------------------------------------
void SpellMod::TriggerAuraOnDeath(Unit* victim, Unit* attacker, uint32& damage)
{
    if (!victim)
        return;

    uint32 const health = victim->GetHealth();

    // 旧核心这段在 `if (health <= damage)` 的致死分支内
    if (health > damage)
        return;

    // 锁内取副本后再回调核心(表很小, 拷贝成本可忽略)
    std::vector<std::pair<uint32, AuraTriggerOnDeathTemplate>> triggers;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        triggers.assign(_auraTriggerOnDeaths.begin(), _auraTriggerOnDeaths.end());
    }

    bool preventLastDamage = false;

    for (auto const& [auraId, temp] : triggers)
    {
        if (!victim->HasAura(auraId) || victim->GetSpellHistory()->HasCooldown(auraId))
            continue;

        bool trigger = false;

        if (roll_chance_f(temp.selfChance))
        {
            trigger = true;
            victim->CastSpell(victim, temp.selfSpell, true);
        }

        if (attacker && roll_chance_f(temp.attackerChance))
        {
            trigger = true;
            victim->CastSpell(attacker, temp.attackerSpell, true);
        }

        if (trigger)
        {
            victim->GetSpellHistory()->AddCooldown(auraId, 0, std::chrono::milliseconds(temp.cooldown));

            if (temp.preventLastDamage)
                preventLastDamage = true;
        }
    }

    // 旧核心: 配置了"是否阻止死亡"时 SetHealth(1) 并把本次伤害归零。
    // 新核心只能在结算前的伤害钩子里改数值, 故等价写法: 把伤害压到"刚好剩 1 点血"。
    // 差异: 旧核心是"先结算再拉回 1 血", 新核心是"直接不打死", 玩家可感知结果一致(都剩 1 血)。
    if (preventLastDamage)
        damage = health > 0 ? health - 1 : 0;
}

// --------------------------------------------------------------------------------------------------
// 吸血(旧 SpellMod::HealOnDamage)
//
// 旧核心对"技能吸血"和"光环吸血"写了两段几乎相同的 switch, 但 SELF_MAX_PCT 那一支两边不同:
//   技能吸血:  amount = caster->GetMaxHealth() * pct / 100   (SpellMod.cpp:1095)
//   光环吸血:  amount = caster->GetHealth()    * pct / 100   (SpellMod.cpp:1140)
// 后者是旧实现的既有缺陷(少了个 Max)。按"保留旧行为"原则原样复刻。
//
// 旧核心的治疗接口 `caster->HealBySpell(caster, spellInfo, amount)` 在新核心改为
// `HealBySpell(HealInfo&)`, 故此处构造 HealInfo(healer=caster, target=caster)。
// --------------------------------------------------------------------------------------------------
uint32 SpellMod::GetLeechAmount(LeechTypes type, Unit* caster, Unit* target, uint32 damage, float basePoints)
{
    switch (type)
    {
        case LEECH_TYPE_SELF_CUR_PCT:
            return uint32(caster->GetHealth() * basePoints / 100.0f);
        case LEECH_TYPE_SELF_MAX_PCT:
            return uint32(caster->GetMaxHealth() * basePoints / 100.0f);
        case LEECH_TYPE_TARGET_CUR_PCT:
            // 旧核心这一支同样用的是 GetMaxHealth()(SpellMod.cpp:1101), 原样保留
            return uint32(target->GetMaxHealth() * basePoints / 100.0f);
        case LEECH_TYPE_TARGET_MAX_PCT:
            return uint32(target->GetMaxHealth() * basePoints / 100.0f);
        case LEECH_TYPE_STATIC:
            return uint32(basePoints);
        case LEECH_TYPE_DAMGE_PCT:
            return uint32(damage * basePoints / 100.0f);
        default:
            return 0;
    }
}

void SpellMod::HealOnDamage(Unit* caster, Unit* target, SpellInfo const* spellInfo, uint32& damage)
{
    if (!caster || !target || !spellInfo)
        return;

    // 锁内挑出候选, 锁外施法/治疗
    std::vector<SpellLeechTemplate> spellLeeches;
    std::vector<AuraLeechTemplate>  auraLeeches;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        for (SpellLeechTemplate const& leech : _spellLeeches)
            if (leech.spellId == spellInfo->Id)
                spellLeeches.push_back(leech);

        if (!_auraLeeches.empty())
            for (auto const& [auraId, leech] : _auraLeeches)
                if (caster->HasAura(auraId))
                    auraLeeches.push_back(leech);
    }

    // 技能吸血
    for (SpellLeechTemplate const& leech : spellLeeches)
    {
        if (!roll_chance_f(leech.chance))
            continue;

        if (leech.meetAura != 0 && !caster->HasAura(leech.meetAura))
            continue;

        uint32 const amount = GetLeechAmount(leech.type, caster, target, damage, leech.basePoints);

        if (amount == 0)
            continue;

        if (leech.addDmg)
            damage += amount;

        if (caster->IsAlive())
        {
            HealInfo healInfo(caster, caster, amount, spellInfo, spellInfo->GetSchoolMask());
            caster->HealBySpell(healInfo);
        }
    }

    // 光环吸血
    for (AuraLeechTemplate const& leech : auraLeeches)
    {
        // 顺序与旧核心一致: 先 roll 几率, 再看身上有没有该光环
        if (!roll_chance_f(leech.chance))
            continue;

        if (!caster->HasAura(leech.auraId))
            continue;

        uint32 const amount = GetLeechAmount(leech.type, caster, target, damage, leech.basePoints);

        if (amount == 0)
            continue;

        if (leech.addDmg)
            damage += amount;

        if (caster->IsAlive())
        {
            HealInfo healInfo(caster, caster, amount, spellInfo, spellInfo->GetSchoolMask());
            caster->HealBySpell(healInfo);
        }
    }
}

// --------------------------------------------------------------------------------------------------
// 光环触发链(旧 Unit.cpp:9121 `Unit::HandleProcTriggerSpell` 内的一段, 序位 27)
//
// 旧核心在 proc 判定链内部调用 AuraTrigger(...), 返回 true 吞掉原生触发施法。
// 新核心等价落点是 AuraScript::OnEffectProc(见 SpellModHooks.cpp 的
// spell_zh_combat_aura_trigger), 在其中 PreventDefaultAction() 即等价 return true;
// 注册与 spell_proc / spell_script_names 自动写入见 SyncAuraTriggerBindings()。
// 差异逐条见 SpellModHooks.cpp 文件头 [已知差异 7]。
// --------------------------------------------------------------------------------------------------
namespace
{
// 光环触发的延迟施法事件。
// AzerothCore 明确警告不要在 proc 钩子内直接施放法术("runs mid proc-iteration and may be
// unsafe", 见 SpellScript.h OnEffectProc 注释) —— 旧核心恰恰是中途施放的。处理方式:
// 判定(几率 roll / 目标选择 / 冷却检查)留在钩子内以保留旧随机序列位置, 实际施法经施法者
// 自己的 m_Events 延迟到下一更新周期。事件挂在施法者身上 ⇒ 施法者析构时本事件必先被
// Abort 并析构, caster 指针安全; 目标与光环持有者只存 GUID, 执行期重查(期间消失则放弃,
// 与旧核心"目标没了自然不施放"一致), 无悬垂指针。
class AuraTriggerCastEvent final : public BasicEvent
{
public:
    AuraTriggerCastEvent(Unit* caster, Unit* target, Unit* auraOwner, uint32 auraSpellId, uint8 auraEffIndex,
                         uint32 triggerSpell, int32 const* bp)
        : _caster(caster), _targetGuid(target->GetGUID()), _auraOwnerGuid(auraOwner->GetGUID()),
          _auraSpellId(auraSpellId), _auraEffIndex(auraEffIndex), _triggerSpell(triggerSpell), _useBp(bp != nullptr)
    {
        if (bp)
        {
            _bp[0] = bp[0];
            _bp[1] = bp[1];
            _bp[2] = bp[2];
        }
    }

    bool Execute(uint64 /*time*/, uint32 /*diff*/) override
    {
        Unit* target = ObjectAccessor::GetUnit(*_caster, _targetGuid);

        if (!target)
            return true;

        Unit* auraOwner = ObjectAccessor::GetUnit(*_caster, _auraOwnerGuid);
        // 光环若在延迟期间被移除, 回退为无光环归属施放(旧核心在移除前施放时也是这么带的参数,
        // 仅影响触发归属链, 不影响数值)。
        AuraEffect* aurEff = auraOwner ? auraOwner->GetAuraEffect(_auraSpellId, _auraEffIndex) : nullptr;

        if (_useBp)
            _caster->CastCustomSpell(target, _triggerSpell, &_bp[0], &_bp[1], &_bp[2], true, nullptr, aurEff);
        else
            _caster->CastSpell(target, _triggerSpell, true, nullptr, aurEff);

        return true;
    }

private:
    Unit* _caster;              // 事件挂在 _caster 自己的 m_Events 上, 指针安全
    ObjectGuid _targetGuid;
    ObjectGuid _auraOwnerGuid;
    uint32 _auraSpellId;
    uint8 _auraEffIndex;
    uint32 _triggerSpell;
    int32 _bp[3] = { };
    bool _useBp;
};

void QueueAuraTriggerCast(Unit* caster, Unit* target, Unit* auraOwner, uint32 auraSpellId, uint8 auraEffIndex,
                          uint32 triggerSpell, int32 const* bp)
{
    // 1ms 延迟 = 排到施法者下一次 Unit::Update, 保证已离开 proc 迭代。
    caster->m_Events.AddEventAtOffset(new AuraTriggerCastEvent(caster, target, auraOwner, auraSpellId,
                                  auraEffIndex, triggerSpell, bp), std::chrono::milliseconds(1));
}
}

bool SpellMod::QueueAuraTrigger(Unit* caster, Unit* victim, SpellInfo const* auraSpellInfo, SpellInfo const* procSpell,
                                uint32 procFlags, Unit*& target, AuraEffect const* aurEff)
{
    // victim 判空是新加的防御(旧核心不判, victim 为空时会在目标选择处解引用空指针);
    // 返回 false = 放行原生触发, 与旧核心"未配置"分支一致。
    if (!caster || !victim || !auraSpellInfo || !procSpell || !aurEff)
        return false;

    std::lock_guard<std::mutex> guard(_mutex);

    // 第一段: 按 `_技能_数据库修改` 的触发法术直接施放(旧 SpellMod.cpp:954-980 原样移植,
    // 仅把施法替换为延迟队列)
    if (auto const itr = _baseMods.find(auraSpellInfo->Id); itr != _baseMods.end())
    {
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            SpellInfo const* triggerSpellInfo = sSpellMgr->GetSpellInfo(itr->second.effectTriggerSpell[i]);

            if (!triggerSpellInfo)
                continue;

            // 旧实现: 配置了 procFlags 的行走另一套(未实现)分支
            if (itr->second.procFlags != 0)
                continue;

            if (!roll_chance_f(float(itr->second.procChance)))
                continue;

            if (procSpell->Effects[i].SpellClassMask != auraSpellInfo->Effects[i].SpellClassMask)
                continue;

            if (!target)
                target = !(procFlags & (PROC_FLAG_DONE_SPELL_MAGIC_DMG_CLASS_POS |
                                        PROC_FLAG_DONE_SPELL_NONE_DMG_CLASS_POS)) &&
                         triggerSpellInfo->IsPositive() ? caster : victim;

            QueueAuraTriggerCast(caster, target, caster, auraSpellInfo->Id, aurEff->GetEffIndex(),
                                 triggerSpellInfo->Id, nullptr);
        }
    }

    // 第二段: 按 `_技能_光环触发` 的配置施放(旧 SpellMod.cpp:981-1095 原样移植)
    auto const iter = _auraTriggers.find(auraSpellInfo->Id);

    if (iter == _auraTriggers.end())
        return false;

    AuraTriggerSpellTemplate const& temp = iter->second;

    uint32 triggerSpell = 0;

    if (!temp.triggerSpellData.empty())
        triggerSpell = temp.triggerSpellData[urand(0, temp.triggerSpellData.size() - 1)];

    if (triggerSpell == 0)
        triggerSpell = procSpell->Id;

    SpellInfo const* triggerSpellInfo = sSpellMgr->GetSpellInfo(triggerSpell);

    if (!triggerSpellInfo)
        return true;

    if (!target)
        target = !(procFlags & (PROC_FLAG_DONE_SPELL_MAGIC_DMG_CLASS_POS | PROC_FLAG_DONE_SPELL_NONE_DMG_CLASS_POS)) &&
                 triggerSpellInfo->IsPositive() ? caster : victim;

    if (Ignore(temp.ignoreMask, target))
        return true;

    if (caster->GetSpellHistory()->HasCooldown(triggerSpell))
    {
        if (Player* player = caster->ToPlayer())
        {
            if (player->GetSpellHistory()->GetRemainingCooldown(triggerSpell) <= temp.cooldown)
                return true;
        }
        else
            return true;
    }

    bool const canTrigger = temp.linkSpellData.empty() ||
        std::find(temp.linkSpellData.begin(), temp.linkSpellData.end(), procSpell->Id) != temp.linkSpellData.end();

    if (!canTrigger || !roll_chance_f(temp.procChance))
        return true;

    float const ap = std::max(caster->GetTotalAttackPowerValue(BASE_ATTACK),
                              caster->GetTotalAttackPowerValue(RANGED_ATTACK));
    float const sp = float(caster->SpellBaseDamageBonusDone(SPELL_SCHOOL_MASK_MAGIC));

    int32 bp[MAX_SPELL_EFFECTS];

    for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        bp[i] = triggerSpellInfo->Effects[i].BasePoints +
                int32(ap * temp.bpApPct[i] / 100.0f + sp * temp.bpSpPct[i] / 100.0f);

    // 单目标(旧实现判的是 == 1; targets 配 0 时旧实现不施放, 这里保持一致)
    if (temp.targets == 1)
    {
        QueueAuraTriggerCast(caster, target, caster, auraSpellInfo->Id, aurEff->GetEffIndex(), triggerSpell, bp);
        // 旧核心在 CastCustomSpell 之后立刻加冷却(不看施法是否实际生效), 位置保持一致
        caster->GetSpellHistory()->AddCooldown(triggerSpell, 0, std::chrono::milliseconds(temp.cooldown));
        return true;
    }

    // 多目标: 取距离最近的 N 个(敌人或友方, 取决于触发目标是谁)
    float const range = temp.targetRange > 0.0f ? temp.targetRange : DEFAULT_TARGET_RANGE;

    std::list<Unit*> unitList;

    // 旧核心用 Unit::VisitNearbyObject 按半径收集; 新核心改为等价的 Cell::VisitObjects + 检索器
    if (target == victim)
    {
        Acore::AnyAoETargetUnitInObjectRangeCheck u_check(caster, caster, range);
        Acore::UnitListSearcher<Acore::AnyAoETargetUnitInObjectRangeCheck> searcher(caster, unitList, u_check);
        Cell::VisitObjects(caster, searcher, range);
    }
    else if (target == caster)
    {
        Acore::AnyFriendlyUnitInObjectRangeCheck u_check(caster, caster, range, true);
        Acore::UnitListSearcher<Acore::AnyFriendlyUnitInObjectRangeCheck> searcher(caster, unitList, u_check);
        Cell::VisitObjects(caster, searcher, range);
    }

    if (unitList.empty())
        return true;

    // 按距离升序取前 N 个(旧 GetNearestUnitVec: i < MaxTarget 才收集, MaxTarget=0 时为空)
    std::vector<std::pair<float, Unit*>> sorted;

    for (Unit* unit : unitList)
        sorted.emplace_back(unit->GetDistance(caster), unit);

    std::sort(sorted.begin(), sorted.end(),
              [](std::pair<float, Unit*> const& a, std::pair<float, Unit*> const& b) { return a.first < b.first; });

    uint32 const count = std::min<uint32>(temp.targets, uint32(sorted.size()));

    if (count == 0)
        return true;

    // 旧实现是 `每个单位自己` 施法给自己(`sorted[i].second->CastCustomSpell(sorted[i].second, ...)`),
    // 原样保留(施法者 = 目标自己), 光环归属仍记在光环持有者名下
    for (uint32 i = 0; i < count; ++i)
        QueueAuraTriggerCast(sorted[i].second, sorted[i].second, caster, auraSpellInfo->Id,
                             aurEff->GetEffIndex(), triggerSpell, bp);

    caster->GetSpellHistory()->AddCooldown(triggerSpell, 0, std::chrono::milliseconds(temp.cooldown));
    return true;
}

void SpellMod::SyncAuraTriggerBindings()
{
    // 旧核心在 Unit.cpp:9121 对**所有** PROC_TRIGGER_SPELL 光环调用 AuraTrigger, 内部再按
    // `_baseMods` / `_auraTriggers` 查表。新核心的等价点(AuraScript::OnEffectProc)必须把脚本
    // 绑到具体光环上 ⇒ 这里在启动期把两个表的键并集写进 spell_script_names。
    //
    // 依赖启动顺序(已在 World.cpp 核实):
    //   本函数(WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE, :376)
    //   -> SpellMgr::LoadSpellProcs(:498)      读 spell_proc
    //   -> ObjectMgr::LoadSpellScriptNames(:867) 读 spell_script_names
    // ⇒ 写入用同步 Query(而非异步 Execute), 保证在本进程内先于上面两步可见。
    std::set<uint32> auraIds;

    for (auto const& entry : _auraTriggers)
        auraIds.insert(entry.first);

    for (auto const& entry : _baseMods)
        auraIds.insert(entry.first);

    std::string idList;
    uint32 bound = 0;
    uint32 procs = 0;

    for (uint32 auraId : auraIds)
    {
        if (!idList.empty())
            idList += ',';

        idList += std::to_string(auraId);

        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(auraId);

        if (!spellInfo)
        {
            LOG_WARN("server.loading", "技能调整: 光环触发相关表引用的技能 {} 不存在, 跳过注册", auraId);
            continue;
        }

        // 光环脚本绑定(脚本查不到配置时会原样放行, 绑多了无副作用)
        WorldDatabase.Query(
            "INSERT IGNORE INTO spell_script_names (spell_id, ScriptName) "
            "VALUES ({}, 'spell_zh_combat_aura_trigger')",
            auraId);
        ++bound;

        if (spellInfo->ProcFlags == 0)
        {
            // 旧核心的 proc 循环同样要求 DBC ProcFlags 非零, 这种光环在旧核心也无法触发,
            // 只提示运维, 不造假数据。
            LOG_WARN("server.loading", "技能调整: 光环 {} DBC 无 ProcFlags, 新旧核心均无法触发 proc, 未补 spell_proc 行", auraId);
            continue;
        }

        // 给没有 spell_proc 行的光环补一行"全默认": ProcFlags/Chance/Charges 留 0 会在
        // LoadSpellProcs 里回落到 SpellInfo 的 DBC 值(OnLoadSpellCustomAttr 的改写此时已生效),
        // 与旧核心的 proc 判定同源。SpellPhaseMask=7(全部阶段): 新核心对"施法阶段型 proc
        // 标志"强制要求阶段掩码, 旧核心没有阶段概念, 全放行即等价。
        // 注意: 若该光环已存在 spell_proc 行(AC 自带或运营配置), INSERT IGNORE 保留原行。
        WorldDatabase.Query("INSERT IGNORE INTO spell_proc VALUES ({},0,0,0,0,0,0,0,7,0,0,0,0,0,0,0)", auraId);
        ++procs;
    }

    // 清理已从配置表移除的光环的残留绑定(残留无害但会越积越多)。
    // spell_proc 行无法区分是否本模块写入, 不做清理。
    if (!idList.empty())
        WorldDatabase.Query(
            "DELETE FROM spell_script_names WHERE ScriptName = 'spell_zh_combat_aura_trigger' "
            "AND spell_id NOT IN ({})",
            idList);
    else
        WorldDatabase.Query("DELETE FROM spell_script_names WHERE ScriptName = 'spell_zh_combat_aura_trigger'");

    LOG_INFO("server.loading", ">> 光环触发注册: spell_script_names 绑定 {} 条, spell_proc 默认行 {} 条。", bound, procs);
}

bool SpellMod::Ignore(uint32 ignoreMask, Unit* target)
{
    if (!target)
        return true;

    bool ignore = false;

    if (target->GetMap()->IsDungeon() && (ignoreMask & AURA_TRIGGER_IGNORE_DUNGEON))
        ignore = true;

    if (!target->GetMap()->IsDungeon() && (ignoreMask & AURA_TRIGGER_IGNORE_NO_DUNGEON))
        ignore = true;

    if (Creature const* creature = target->ToCreature())
        if ((creature->IsDungeonBoss() || creature->isWorldBoss()) && (ignoreMask & AURA_TRIGGER_IGNORE_BOSS))
            ignore = true;

    if (target->IsPlayer() && (ignoreMask & AURA_TRIGGER_IGNORE_PLAYER))
        ignore = true;

    if (target->IsCreature() && (ignoreMask & AURA_TRIGGER_IGNORE_UNIT))
        ignore = true;

    return ignore;
}
