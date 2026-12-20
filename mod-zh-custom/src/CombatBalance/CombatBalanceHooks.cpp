#include "CombatBalance.h"

#include "ScriptMgr.h"
#include "SpellInfo.h"
#include "Unit.h"

// ==================================================================================================
// 急速平衡 —— 核心钩子接入 (mod-zh-custom 功能 1)
//
//   钩子                                        核心调用点
//   ------------------------------------------  ------------------------------------------------
//   UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN          Unit::CalculateSpellDamageTaken (Unit.cpp:1506)
//                                               —— 在 DmgClass 分派之前调用, 全类法术直伤都经过
//   UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK  SpellAuraEffects(DOT/通道跳伤)
//
//   ⚠️ 钩子红线: 两个钩子都已在构造函数 enabledHooks 里逐条登记, 漏登记 = 静默失效。
// ==================================================================================================

class CombatBalance_UnitScript : public UnitScript
{
public:
    CombatBalance_UnitScript() : UnitScript("CombatBalance_UnitScript", true, {
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK
    }) { }

    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo) override
    {
        sCombatBalance->ModifySpellDamage(target, attacker, damage, spellInfo);
    }

    void ModifyPeriodicDamageAurasTick(Unit* target, Unit* attacker, uint32& damage,
        SpellInfo const* spellInfo) override
    {
        sCombatBalance->ModifyPeriodicDamage(target, attacker, damage, spellInfo);
    }
};

// 表装载 + 热重载。
// ⚠️ `if (reload)` 守卫**必需**: 启动时 OnAfterConfigLoad(World.cpp:297, 实参 false) 早于
//    OnLoadCustomDatabaseTable(World.cpp:376), 不加守卫会在开服时空读一遍表。
// ⚠️ 依赖: 参数读自 mod-zh-base 的 sSwitch(__通用配置) ⇒ 依赖 base 先装载(模块按字母序注册成立)。
class CombatBalance_WorldScript : public WorldScript
{
public:
    CombatBalance_WorldScript() : WorldScript("CombatBalance_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sCombatBalance->Load();
    }

    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCombatBalance->Load();
    }
};

void AddSC_zh_custom_combatbalance()
{
    new CombatBalance_UnitScript();
    new CombatBalance_WorldScript();
}
