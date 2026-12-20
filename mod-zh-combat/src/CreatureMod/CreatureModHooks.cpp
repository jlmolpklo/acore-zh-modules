#include "CreatureMod.h"

#include "Creature.h"
#include "LootMgr.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SpellInfo.h"
#include "Unit.h"

// ==================================================================================================
// 生物属性调整 (CreatureMod) —— 序位 26, 核心钩子接入
//
// 旧核心把 `C_xxx` 字段的读取点插在 10 处核心代码里, 本模块按"核心零改动"改挂脚本钩子:
//
// --------------------------------------------------------------------------------------------------
// (A) 精确钩子 —— 语义完全等价
// --------------------------------------------------------------------------------------------------
//   等级        旧 Unit.cpp:14367 `Unit::SetLevel` 里 `lvl = C_Level`
//               新 AllCreatureScript::OnBeforeCreatureSelectLevel(cinfo, creature, uint8& level)
//               ✔ level 是**引用**, 且钩子在 SetLevel 之前(Creature.cpp:1506), 完全等价。
//
// --------------------------------------------------------------------------------------------------
// (B) 伤害钩子 —— 数值等价, 时机在抗性/护甲结算之前
// --------------------------------------------------------------------------------------------------
//   近战伤害    旧 Unit.cpp:1418  MeleeDamageBonusDone 里(正数覆写, 负数当倍率)
//               新 UnitScript::ModifyMeleeDamage
//   法术伤害    旧 Unit.cpp:10815 与 12278  `DoneTotalMod *= C_SpellDmgMod`
//               新 UnitScript::ModifySpellDamageTaken
//   治疗量      旧 Unit.cpp:11600  `DoneTotalMod *= C_HealMod`
//               新 UnitScript::ModifyHealReceived
//   减伤        旧 Unit.cpp:2203  `*absorb += GetDamage() * C_ReduceDmgPct / 100`
//               新 UnitScript::ModifyMeleeDamage / ModifySpellDamageTaken(受击侧)
//               ⇒ 与序位 25 同款 [已知差异]: 数值等价, 但飘字不再显示"吸收"。
//
// --------------------------------------------------------------------------------------------------
// (C) SelectLevel 之后覆写 —— 旧核心是在属性计算过程中改, 新核心改为算完后补写
// --------------------------------------------------------------------------------------------------
//   血量        旧 Creature.cpp:1211 `health = C_Health; health *= C_HpMod;`
//   攻击间隔    旧 Creature.cpp:491
//   护甲        旧 StatSystem.cpp:1096
//   抗性        旧 StatSystem.cpp:1084
//               ⇒ 全部改到 AllCreatureScript::OnCreatureSelectLevel(Creature.cpp:1555) 里补写。
//               旧核心这四项的**先后顺序**与本文件一致(血量 → 攻击间隔 → 护甲 → 抗性)。
//
// --------------------------------------------------------------------------------------------------
// 掉落与击杀
// --------------------------------------------------------------------------------------------------
//   额外掉落    旧 Unit.cpp:16651-16667 (玩家开尸体时按 C_LootId[5] 追加 FillLoot)
//               新 MiscScript::OnAfterLootTemplateProcess
//               ⇒ [已知差异] `是否加载原掉落 = false` 无法阻止已加载的原掉落(钩子是 After), 该项不生效。
//   击杀奖励    旧 CreatureKillRew::OnCreatureKill
//               新 PlayerScript::OnPlayerCreatureKill
//               ⇒ [已知差异] Rank 值 / 法宝值 两项目标模块属别的领域模块(mod-zh-chars), 不再直调,
//                 改走 framework 的 sRew 注册表(法宝值已由序位 36 Talisman 接线; Rank 值待序位 40),
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载
// --------------------------------------------------------------------------------------------------
class ZhCombatCreatureMod_WorldScript : public WorldScript
{
public:
    ZhCombatCreatureMod_WorldScript() : WorldScript("ZhCombatCreatureMod_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sCreatureMod->Load();
    }

    // ★ 2026-09-28 补回 —— 旧核心把自定义表装载统一挂在
    //   `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad`(启动 + `.reload config` 都跑),
    //   本序位原先只挂启动钩子 ⇒ 相对旧核心**少了手工重载**。现已补齐。
    //
    //   补回的前提(2026-09-20 那条"刻意不补"的顾虑已被消除):
    //     原顾虑 = `_templates` 是**刻意无锁**的, 而它的读者 `ResolveTemplate()`(线性扫描)跑在
    //       **地图线程**的生物生成路径上 ⇒ 运行期 `Load()` 里的 `clear()` = 遍历时销毁容器 = **UB**。
    //     消除方式 = 把 `_templates` 从类成员**移出**到 `CreatureMod.cpp` 匿名命名空间, 改为
    //       RCU-lite 双缓冲(`std::atomic<CreatureModTable*>` + 旧表**永不释放**的墓地 + 只串行化
    //       `Load()` 自身的装载锁) ⇒ `Load()` 不再就地 `clear()`, 而是"先填满私有表 → 最后一步
    //       `store(release)` 发布"; 读者只做一次 `acquire` load ⇒ **零阻塞、零调用方改动**。
    //     ⇒ 关键: 双缓冲让读者**完全不加锁**, 所以原顾虑里那条
    //       "`ResolveTemplate()` 在加锁前要先调 `sCF->GetMapChallengeLevel()`(会取 Challenge 自己的
    //       `_stateMutex`), 必须先取值再进锁(house style: 两把锁不嵌套)"**自然满足** —— 现在根本没有
    //       第二把锁。若当初按"在 `Load()` 里加一把锁"改, 就必须逐调用点重排取值顺序, 风险高得多。
    //     ⚠️ 另一处刻意**未**改: `_applied`(按生物 GUID 缓存的生效行)是真·运行期可变状态,
    //       仍由 `_mutex` 保护, **不变**; 重载后**刻意不清**它(与旧核心一致: 已生成生物沿用旧配置,
    //       新配置对新生效的生物生效)。理由见 `CreatureMod.cpp::Load()` 末尾。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCreatureMod->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// (A) 等级 + (C) 生成后覆写
// --------------------------------------------------------------------------------------------------
class ZhCombatCreatureMod_CreatureScript : public AllCreatureScript
{
public:
    ZhCombatCreatureMod_CreatureScript() : AllCreatureScript("ZhCombatCreatureMod_CreatureScript") { }

    void OnBeforeCreatureSelectLevel(CreatureTemplate const* /*cinfo*/, Creature* creature, uint8& level) override
    {
        sCreatureMod->ModifyLevel(creature, level);
    }

    void OnCreatureSelectLevel(CreatureTemplate const* /*cinfo*/, Creature* creature) override
    {
        sCreatureMod->ApplyOnSelectLevel(creature);
    }

    void OnCreatureRemoveWorld(Creature* creature) override
    {
        sCreatureMod->ForgetCreature(creature->GetGUID());
    }
};

// --------------------------------------------------------------------------------------------------
// (B) 伤害 / 治疗结算
// --------------------------------------------------------------------------------------------------
class ZhCombatCreatureMod_UnitScript : public UnitScript
{
public:
    ZhCombatCreatureMod_UnitScript() : UnitScript("ZhCombatCreatureMod_UnitScript", true, {
        UNITHOOK_MODIFY_MELEE_DAMAGE,
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK,
        UNITHOOK_MODIFY_HEAL_RECEIVED
    }) { }

    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override
    {
        sCreatureMod->ModifyMeleeDamage(attacker, target, damage);
        sCreatureMod->ModifyDamageTaken(target, damage);
    }

    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* /*spellInfo*/) override
    {
        sCreatureMod->ModifySpellDamage(attacker, target, damage);

        if (damage > 0)
        {
            uint32 taken = uint32(damage);
            sCreatureMod->ModifyDamageTaken(target, taken);
            damage = int32(taken);
        }
    }

    void ModifyPeriodicDamageAurasTick(Unit* target, Unit* /*attacker*/, uint32& damage,
                                       SpellInfo const* /*spellInfo*/) override
    {
        // 与序位 25 同理: DOT 每跳在施法时已算过加成, 这里只应用受击侧的减伤
        sCreatureMod->ModifyDamageTaken(target, damage);
    }

    void ModifyHealReceived(Unit* target, Unit* healer, uint32& heal, SpellInfo const* /*spellInfo*/) override
    {
        sCreatureMod->ModifyHeal(healer, target, heal);
    }
};

// --------------------------------------------------------------------------------------------------
// 击杀奖励
// --------------------------------------------------------------------------------------------------
class ZhCombatCreatureMod_KillScript : public PlayerScript
{
public:
    ZhCombatCreatureMod_KillScript() : PlayerScript("ZhCombatCreatureMod_KillScript", {
        PLAYERHOOK_ON_CREATURE_KILL
    }) { }

    void OnPlayerCreatureKill(Player* killer, Creature* killed) override
    {
        sCreatureMod->OnCreatureKill(killer, killed);
    }
};

// --------------------------------------------------------------------------------------------------
// 额外掉落
// --------------------------------------------------------------------------------------------------
class ZhCombatCreatureMod_LootScript : public MiscScript
{
public:
    ZhCombatCreatureMod_LootScript() : MiscScript("ZhCombatCreatureMod_LootScript", {
        MISCHOOK_ON_AFTER_LOOT_TEMPLATE_PROCESS
    }) { }

    void OnAfterLootTemplateProcess(Loot* loot, LootTemplate const* /*tab*/, LootStore const& store,
                                    Player* lootOwner, bool /*personal*/, bool /*noEmptyError*/,
                                    uint16 lootMode) override
    {
        sCreatureMod->OnAfterLootTemplateProcess(lootOwner, loot, store, lootMode);
    }
};

void AddSC_zh_combat_creaturemod()
{
    new ZhCombatCreatureMod_WorldScript();
    new ZhCombatCreatureMod_CreatureScript();
    new ZhCombatCreatureMod_UnitScript();
    new ZhCombatCreatureMod_KillScript();
    new ZhCombatCreatureMod_LootScript();
}
