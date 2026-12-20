#ifndef MODZH_CUSTOM_COMBATBALANCE_H__
#define MODZH_CUSTOM_COMBATBALANCE_H__

#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_set>
#include <vector>

#include "Define.h"

class Player;
class SpellInfo;
class Unit;

// ==================================================================================================
// 急速平衡 (CombatBalance) —— mod-zh-custom 第一个功能
//
// 痛点: 急速等级对法系是"全额收益"(施法时间与 GCD 随 UNIT_MOD_CAST_SPEED 缩放,
//       Unit::GetSpellCastTime), 对物理却只加速白字平砍(m_modAttackSpeedPct -> m_attackTimer),
//       技能(黄字)不吃急速 ⇒ 急速堆高后物理"白字占比畸高、技能占比偏低"。
//
// 方案 (零核心改动, 全部在伤害结算钩子上**无状态**完成 —— 不维护光环、不与核心属性重算竞争):
//   [B] 物理技能补偿: DmgClass ∈ {MELEE, RANGED} 的技能伤害, 按"过剩急速"(超出阈值的部分)
//       获得一个受上限约束的伤害加成 —— 把喂给白字的那截急速, 部分折算回技能伤害。
//   [C] 法系软上限: DmgClass = MAGIC 的技能伤害, 在急速评级超过软上限后按保留比例折算,
//       使急速等级对法系 DPS 的贡献在阈值后不再线性增长(施法/循环仍变快, 手感不变)。
//
// 钩子落点(为什么一个钩子能同时覆盖物理与法系):
//   Unit::CalculateSpellDamageTaken 在 DmgClass 分派**之前**调用
//   UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN ⇒ MELEE/RANGED/MAGIC 全类法术直伤都流经该钩子;
//   DOT 跳伤走 UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK, 同一套逻辑。
//   白字平砍走 UNITHOOK_MODIFY_MELEE_DAMAGE, 本功能**刻意不接** —— 白字正是要抑制的对象。
//   治疗走 ModifyHealReceived, 本功能**不接** ⇒ 神圣骑/奶萨/奶德完全不受法系软上限影响。
//
// 急速读数取**评级(Rating)来源**: GetRatingBonusValue(CR_HASTE_MELEE / RANGED / SPELL),
// 即"急速等级"本身 —— 嗜血/激怒等光环急速不参与补偿与上限(与"急速等级过高"的痛点对齐)。
//
// 混合职业(萨满/骑士/德鲁伊)无需任何按职业/专精的判断: 过滤发生在**技能本身**的 DmgClass 上
//   ⇒ 平衡德的星火(MAGIC)不碰, 野德的撕碎(MELEE)补偿; 元素萨的闪电箭(MAGIC)不碰,
//     增强萨的风暴打击(MELEE)补偿 —— 自动成立。
//
// 名单兜底(世界库表 _平衡_急速技能名单): 少数吃攻击强度但 DmgClass 未标 MELEE/RANGED 的技能
//   (部分流血等)走白名单强制按物理补偿; 特殊机制技能走黑名单明确排除。
// ==================================================================================================
class CombatBalance
{
public:
    static CombatBalance* instance()
    {
        static CombatBalance instance;
        return &instance;
    }

    void Load();

    // 伤害结算钩子入口 (直伤 int32 / DOT 跳伤 uint32; 仅玩家攻击者生效)
    void ModifySpellDamage(Unit* /*target*/, Unit* attacker, int32& damage, SpellInfo const* spellInfo);
    void ModifyPeriodicDamage(Unit* /*target*/, Unit* attacker, uint32& damage, SpellInfo const* spellInfo);

private:
    CombatBalance() = default;

    template <typename T>
    void ApplyBalance(Player* caster, SpellInfo const* spellInfo, T& damage);

    // ---- 配置缓存(原子, 伤害热路径零锁) —— Load() 里由 sSwitch 解析后发布 ----
    std::atomic<bool>   _enabled{ false };
    std::atomic<uint32> _physThresholdPct{ 30 };    // [B] 起算阈值: 急速超过该百分比才补偿
    std::atomic<uint32> _physRatePermille{ 500 };   // [B] 每 1% 过剩急速 -> 伤害加成的千分比
    std::atomic<uint32> _physCapPct{ 20 };          // [B] 伤害加成上限(%), 防超模
    std::atomic<uint32> _casterCapPct{ 30 };        // [C] 软上限阈值: 急速超过该百分比才折算
    std::atomic<uint32> _casterKeepPct{ 50 };       // [C] 超出部分保留的百分比

    // ---- 名单表(RCU-lite: 原子换指针 + 旧表永不释放, 与 base Switch / combat ZoneAura 同款;
    //      读者全部在地图线程, 读路径只做一次 acquire load, 零阻塞零竞争) ----
    struct NameTables
    {
        std::unordered_set<uint32> whitelist;   // 强制按物理补偿
        std::unordered_set<uint32> blacklist;   // 明确排除
    };

    std::mutex _loadMutex;
    std::atomic<NameTables const*> _tables{ nullptr };
    std::vector<std::unique_ptr<NameTables const>> _graveyard;

    bool IsWhitelisted(uint32 spellId) const;
    bool IsBlacklisted(uint32 spellId) const;
};

#define sCombatBalance CombatBalance::instance()

#endif // MODZH_CUSTOM_COMBATBALANCE_H__
