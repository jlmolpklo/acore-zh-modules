#include "SpellMod.h"

#include "Battlefield.h"
#include "BattlefieldMgr.h"
#include "DBCStores.h"
#include "Map.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "SpellScript.h"
#include "SpellScriptLoader.h"
#include "Unit.h"

// ==================================================================================================
// 技能调整 (SpellMod) —— 序位 27, 核心钩子接入
//
// 旧核心把 6 处补丁直接插进核心函数体内部, 新核心按"核心零改动"路线改挂脚本钩子。
// 落点总表见 SpellMod.h 顶部; 下面逐条说明与旧实现的差异。
//
// --------------------------------------------------------------------------------------------------
// (A) 有精确钩子 —— 语义完全等价
// --------------------------------------------------------------------------------------------------
//   配置装载         旧 SpellMgr.cpp:3273  sSpellMod->Load()
//                    新 WorldScript::OnLoadCustomDatabaseTable                    ✔
//
//   SpellInfo 覆写   旧 SpellMgr.cpp:6460-6572(主表 procChance/冷却/周期 + 3 张光环表)
//                    新 GlobalScript::OnLoadSpellCustomAttr(SpellInfo*)
//                    ✔ 调用点就在 `SpellMgr::LoadSpellInfoCustomAttributes` 的逐法术循环末尾
//                      (SpellMgr.cpp:3845), 与旧核心是同一阶段、同一个 SpellInfo 对象。
//
//   技能禁用/需求    旧 Spell.cpp:3423    Enable
//                    新 AllSpellScript::CanPrepare                              ✔
//
//   学习/遗忘命令组  旧 Player.cpp:4656 / 4678
//                    新 PlayerScript::OnPlayerLearnSpell / OnPlayerForgotSpell  ✔
//                    (两者都在 learnSpell / removeSpell 内部, 与旧位置一致)
//
//   换区收回光环     旧 SpellModPlayerScripts::OnUpdateZone
//                    新 PlayerScript::OnPlayerUpdateZone                        ✔
//
// --------------------------------------------------------------------------------------------------
// (B) 有等价钩子 —— 数值等价, 施加时机不同
// --------------------------------------------------------------------------------------------------
// [已知差异 1] 伤害倍率 GetDmgMod
//   旧: Unit.cpp:13835 `CalculateSpellDamage()` 里, 乘在 `SpellEffectInfo::CalcValue()` 的**返回值**上
//       —— 即"基础值 × 倍率, 之后再加法术强度/攻强加成"。
//   新: UnitScript::ModifySpellDamageTaken, 乘在**已经算完加成与减免的最终伤害**上。
//   ⇒ 当倍率 != 1 时两者数值**不同**: 旧 = 基础×倍率 + 加成; 新 = (基础 + 加成) × 倍率。
//     新方案对"倍率 > 1 的技能"伤害更高, 对"倍率 < 1"更低。这是"零改核"下无法消除的差异 ——
//     新核心的伤害加成链(SpellDamageBonusDone)整条链上没有任何脚本钩子(已逐一核对)。
//   ⚠ 若线上 `_技能.伤害倍率` 有非 1 的配置, 上线前需实测该技能伤害。
//
// [已知差异 2] 治疗倍率 GetHealMod
//   旧: SpellInfo.cpp:500 `CalcValue()` 里, 只对
//       SPELL_EFFECT_HEALTH_LEECH / SPELL_EFFECT_HEAL / SPELL_AURA_PERIODIC_HEAL / PERIODIC_LEECH
//       这四类效果乘倍率(即"治疗类效果的基础值")。
//   新: UnitScript::ModifyHealReceived, 对**最终治疗量**乘倍率, 且不区分效果类型。
//   ⇒ 差异同 [已知差异 1](乘在加成前 vs 加成后); 另外新方案对"非上述四类效果但走治疗结算"
//     的路径也会乘(旧核心不会), 属于覆盖面更宽。
//
// [已知差异 3] 吸血 HealOnDamage
//   旧: Spell.cpp:2806 / 2857, 在 `Spell::DoSpellHitOnUnit` 的伤害结算里, 用 `m_spellInfo` 匹配
//       `_技能_吸血技能`, 并按 caster/target 实时血量换算。
//   新: UnitScript::ModifySpellDamageTaken(带 SpellInfo), 每次法术伤害都会过一遍:
//       · 技能吸血: 按 spellId 精确匹配, 与旧一致;
//       · 光环吸血: 逐条 roll 几率 -> 再看施法者身上有没有该光环, 判定顺序与旧核心**逐字一致**。
//   · `damage += amount`(吸血附带伤害)在旧核心是改 `damageInfo.damage`, 新实现改的是 int32 伤害
//     值, 语义一致。
//   ⚠ 注意: 本钩子只覆盖"法术造成的伤害"。旧核心的调用点同样在法术结算路径上, 故覆盖面对等。
//
// [已知差异 4] 光环叠加 `_技能_光环叠加`
//   旧: SpellAuras.cpp:949 `Aura::SetStackAmount()` 内 —— 层数**等于**配置值时, 扣掉 RemoveStacks
//       层并施放触发技能组。
//   新: UnitScript::OnAuraApply —— 该钩子在"首次上光环"与"已有光环叠层(+1)"两条路径上都会触发
//       (Unit.cpp:4668 / 4809), 与旧核心的 SetStackAmount 覆盖面基本重合。
//   ⇒ 差异: 旧核心在**任何**修改层数的路径上都会判定(含代码直接 SetStackAmount 的场合),
//     新实现只在上述两条路径判定。正常玩法(叠层)覆盖完整。
//
// [已知差异 5] 死亡触发 `_技能_光环死亡触发`
//   旧: Unit.cpp:922-963, 在 `if (health <= damage)` 的致死分支内。配置了"是否阻止死亡"时
//       先 `SetHealth(1)` 再把本次伤害归零(先判定死亡、再拉回 1 血)。
//   新: UnitScript::OnDamage(Unit.cpp:998, 在致死分支**之前**)—— 本模块自己判 `health <= damage`,
//       若命中"阻止死亡"则把伤害压到"刚好剩 1 点血"。
//   ⇒ 玩家可感知结果一致(都剩 1 血); 差异在于"致死与否"在旧核心已经由引擎判定过一轮,
//     新实现是阻止引擎进入致死流程, 因此不会触发死亡相关的其它逻辑(旧核心会短暂进入再退出)。
//
// [已知差异 6] 施法时间 / 持续时间 (`_技能.施法时间` / `_技能.持续时间`)
//   旧: 旧核心改的是 `SpellInfo::GetDuration()` / `SpellInfo::CalcCastTime()` 的**实现**
//       (旧 SpellInfo.cpp:2281 / 2296)—— getter 直接返回配置值, 不查 DBC。
//   新: 这两个函数在新核心都没有钩子 ⇒ 改为在加载期把 `SpellInfo::CastTimeEntry` /
//       `DurationEntry` 指向一个**数值相同的既有 DBC 条目**(见 SpellMod.cpp 匿名命名空间的
//       FindCastTimeEntry / FindDurationEntry), 让原函数自然算出相同结果。
//   ⇒ 两处差异:
//      (a) 若 DBC 里不存在数值完全相同的条目, 该行覆写**不生效**(打 WARN 提示运维);
//          旧核心不依赖 DBC, 任何数值都能生效。
//      (b) 旧核心只改 getter 返回值, 指针不变; 本模块改的是指针本身, 因此**所有**读该指针的
//          代码都会看到新值。已逐一核对全部消费点(写在 SpellMod.cpp 该段注释里), 其中两处
//          判空/判正分支可能翻转 —— 影响面仅限"原本无 DurationEntry 的被动技能"与
//          "原本 CastTime=0 的技能"。若线上这两类技能恰好配了施法时间/持续时间, 上线前需实测。
//
// --------------------------------------------------------------------------------------------------
// (B+) 有等价钩子 —— 判定等价, 施法时机延后一拍
// --------------------------------------------------------------------------------------------------
// [已知差异 7] 光环触发 `_技能_光环触发` (+ `_技能_数据库修改` 的第一段施放)
//   旧: Unit.cpp:9121, 在 `Unit::HandleProcTriggerSpell` 内部 —— 光环 proc 通过判定后、
//       原生触发施法之前, 直接调 `sSpellMod->AuraTrigger(...)`; 返回 true 则吞掉原生触发。
//   新: 光环脚本 spell_zh_combat_aura_trigger 的 AuraScript::OnEffectProc —— 新核心 proc 链
//       在 AuraEffect::HandleProc(SpellAuraEffects.cpp:1285) 里对所有触发中的光环效果先调
//       OnEffectProc, PreventDefaultAction() 即可阻止原生触发, 语义等价旧核心的 return true。
//       注册与 spell_proc/spell_script_names 的自动写入见 SpellMod::SyncAuraTriggerBindings。
//   ⇒ 差异(逐条):
//      (a) 施法时机: AzerothCore 明确警告不要在 proc 钩子里施放法术(SpellScript.h 注释
//          "runs mid proc-iteration and may be unsafe")。旧核心恰恰是中途施放的。本实现把
//          **判定留在钩子内**(几率 roll / 目标选择 / 冷却检查, 与旧核心同一随机序列位置),
//          **施法**经施法者 m_Events 延迟到下一更新周期(1ms)。玩家感知为"晚约一个 tick"。
//          施法瞬间目标/光环持有者若已不在世界, 则放弃该次施法(存 GUID 重查, 无悬垂指针)。
//      (b) 触发类型过滤: 旧核心只对 SPELL_AURA_PROC_TRIGGER_SPELL / _WITH_VALUE 两类效果
//          进入该段; 新核心 OnEffectProc 对所有触发中的效果都会进, 本脚本自己过滤这两类。
//      (c) proc 充能: 旧核心只在 AuraTrigger 返回 true 时消耗充能; 新核心 proc 链对配置了
//          光环触发的光环必然消耗(旧核心对配置了的光环同样必然 return true ⇒ 充能行为等价;
//          对未配置的光环两者都按原生逻辑走)。
//      (d) 旧核心第一段(`_技能_数据库修改`)可能修改 proc 循环里的 target 引用并影响后续
//          原生施法的目标选择; 新核心原生路径的目标由引擎自定, 无法注入。仅影响"某光环同时
//          配在 `_技能_数据库修改`(且 procFlags=0)又不在 `_技能_光环触发`、且原生触发继续
//          执行"这一罕见组合下的目标选择, 数值与次数不受影响。
//
// --------------------------------------------------------------------------------------------------
// (C) 无落点 —— 本文件不接线
// --------------------------------------------------------------------------------------------------
//   `_技能_目标限制`(旧 SpellInfo.cpp:854) —— 旧核心读进 SpellInfo::CusTargetMask, 而该字段
//     全库无消费点(HasCusTargetMask 零调用), 属"存而不读" ⇒ 本模块不加载该表, 行为无差异。
//
// --------------------------------------------------------------------------------------------------
// 另外 (旧 spell_gen_mount_custom 里的调试输出已删除):
//   旧脚本里有三行 `ChatHandler(target->GetSession()).PSendSysMessage("1" / "SKILL_RIDING %u" /
//   "mount %u")`, 是开发期遗留的调试打印 —— 每次上坐骑都会给玩家推三条提示。本次迁移删除,
//   属旧核心的显式缺陷, 非功能行为。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载
// --------------------------------------------------------------------------------------------------
class ZhCombatSpellMod_WorldScript : public WorldScript
{
public:
    ZhCombatSpellMod_WorldScript() : WorldScript("ZhCombatSpellMod_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sSpellMod->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`)。
    // ✅ 安全性: `SpellMod::Load()` 自身取 `_mutex`(`SpellMod.cpp:455`), 全部读者也在 `_mutex` 内。
    // ✅ 幂等性: `Load()` 末尾的 `SyncAuraTriggerBindings()`(`SpellMod.cpp:822`) 用的是
    //    `INSERT IGNORE` + `DELETE ... WHERE spell_id NOT IN (...)` ⇒ 重复执行不会产生重复行。
    // ⚠️ 生效边界: `spell_script_names` 由核心在启动期一次性读入内存
    //    (`ObjectMgr::LoadSpellScriptNames`, 见 `SpellMod.cpp:1567-1570` 的顺序注释)
    //    ⇒ 手工重载只刷新了**库里的表**, 光环脚本绑定要**下次重启**才真正生效;
    //      配置表本身(14 张表 + `account_spells`)是**即时生效**的。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sSpellMod->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// SpellInfo 自定义属性(主表的 procChance/冷却/周期 + `_技能_职业全局光环`/`_技能_主属性转换`/
// `_技能_光环百分比效果` 三张表)
// --------------------------------------------------------------------------------------------------
class ZhCombatSpellMod_GlobalScript : public GlobalScript
{
public:
    ZhCombatSpellMod_GlobalScript() : GlobalScript("ZhCombatSpellMod_GlobalScript", {
        GLOBALHOOK_ON_LOAD_SPELL_CUSTOM_ATTR
    }) { }

    void OnLoadSpellCustomAttr(SpellInfo* spell) override
    {
        sSpellMod->ApplySpellCustomAttr(spell);
    }
};

// --------------------------------------------------------------------------------------------------
// 账号共享法术 / 换区收回 / 学习遗忘命令组
// --------------------------------------------------------------------------------------------------
class ZhCombatSpellMod_PlayerScript : public PlayerScript
{
public:
    ZhCombatSpellMod_PlayerScript() : PlayerScript("ZhCombatSpellMod_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_UPDATE_ZONE,
        PLAYERHOOK_ON_LEARN_SPELL,
        PLAYERHOOK_ON_FORGOT_SPELL
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sSpellMod->LearnAccountSpell(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sSpellMod->InsertAccountSpell(player);
    }

    void OnPlayerUpdateZone(Player* player, uint32 /*newZone*/, uint32 /*newArea*/) override
    {
        sSpellMod->OnUpdateZone(player);
    }

    void OnPlayerLearnSpell(Player* player, uint32 spellId) override
    {
        sSpellMod->RunSpellCommand(player, spellId, true);
    }

    void OnPlayerForgotSpell(Player* player, uint32 spellId) override
    {
        sSpellMod->RunSpellCommand(player, spellId, false);
    }
};

// --------------------------------------------------------------------------------------------------
// 技能禁用 / 需求校验
// --------------------------------------------------------------------------------------------------
class ZhCombatSpellMod_SpellScript : public AllSpellScript
{
public:
    ZhCombatSpellMod_SpellScript() : AllSpellScript("ZhCombatSpellMod_SpellScript", {
        ALLSPELLHOOK_CAN_PREPARE
    }) { }

    bool CanPrepare(Spell* spell, SpellCastTargets const* /*targets*/, AuraEffect const* /*triggeredByAura*/) override
    {
        Player* caster = spell ? spell->GetCaster()->ToPlayer() : nullptr;

        if (!caster)
            return true;

        return sSpellMod->Enable(caster, spell->m_spellInfo->Id);
    }
};

// --------------------------------------------------------------------------------------------------
// 吸血 / 伤害倍率 / 治疗倍率 / 光环叠加 / 死亡触发
// --------------------------------------------------------------------------------------------------
class ZhCombatSpellMod_UnitScript : public UnitScript
{
public:
    ZhCombatSpellMod_UnitScript() : UnitScript("ZhCombatSpellMod_UnitScript", true, {
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_HEAL_RECEIVED,
        UNITHOOK_ON_DAMAGE,
        UNITHOOK_ON_AURA_APPLY
    }) { }

    // [已知差异 1][已知差异 3] 伤害倍率 + 吸血
    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* spellInfo) override
    {
        if (!damage || !spellInfo)
            return;

        // 倍率: 旧核心在 CalcValue 之后乘, 这里在结算之后乘(见文件头 [已知差异 1])
        float const dmgMod = sSpellMod->GetDmgMod(spellInfo->Id);
        int32 scaled = int32(float(damage) * dmgMod);

        // 吸血: 旧核心用 spellInfo 匹配, 并可反哺伤害(damage += amount)
        uint32 leeched = scaled > 0 ? uint32(scaled) : 0;

        if (leeched)
            sSpellMod->HealOnDamage(attacker, target, spellInfo, leeched);

        damage = int32(leeched);
    }

    // [已知差异 2] 治疗倍率
    void ModifyHealReceived(Unit* /*target*/, Unit* /*healer*/, uint32& heal, SpellInfo const* spellInfo) override
    {
        if (!heal || !spellInfo)
            return;

        float const healMod = sSpellMod->GetHealMod(spellInfo->Id);

        if (healMod == 1.0f)
            return;

        heal = uint32(float(heal) * healMod);
    }

    // [已知差异 5] 死亡触发
    void OnDamage(Unit* attacker, Unit* victim, uint32& damage) override
    {
        sSpellMod->TriggerAuraOnDeath(victim, attacker, damage);
    }

    // [已知差异 4] 光环叠加
    void OnAuraApply(Unit* unit, Aura* aura) override
    {
        sSpellMod->CheckAuraStackTrigger(unit, aura);
    }
};

// --------------------------------------------------------------------------------------------------
// 骑术分速(旧 spell_gen_mount_custom)
//
// ★ 类名必须保持 `spell_gen_mount_custom`: 新核心的 RegisterSpellScript(类名) 用**类名字符串**作为
//   注册名, 而法术与脚本的绑定关系存在世界库的 `spell_script_names` 表里。改名会让线上已有的
//   绑定记录全部失配(表现为坐骑换速功能静默失效)。
// --------------------------------------------------------------------------------------------------
class spell_gen_mount_custom : public SpellScript
{
    PrepareSpellScript(spell_gen_mount_custom);

    void HandleMount(SpellEffIndex effIndex)
    {
        PreventHitDefaultEffect(effIndex);

        Player* target = GetHitPlayer();

        if (!target)
            return;

        uint32 const petNumber = target->GetTemporaryUnsummonedPetNumber();
        target->SetTemporaryUnsummonedPetNumber(0);

        // 防止坐骑叠加与客户端下坐骑时的崩溃
        target->RemoveAurasByType(SPELL_AURA_MOUNTED, ObjectGuid::Empty, GetHitAura());

        // 依骑术等级与区域选择速度技能
        bool canFly = false;
        uint32 const virtualMap = GetVirtualMapForMapAndZone(target->GetMapId(), target->GetZoneId());

        if (virtualMap == 530 || (virtualMap == 571 && target->HasSpell(54197)))
            canFly = true;

        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        target->GetPosition(x, y, z);

        // 旧核心用 `GetBaseMap()->GetAreaId(x, y, z)`; 新核心没有 GetBaseMap(),
        // 改用当前地图的同一接口(多一个 phaseMask 参数), 对副本内取区域同样成立。
        uint32 const areaId = target->GetMap()->GetAreaId(target->GetPhaseMask(), x, y, z);
        AreaTableEntry const* area = sAreaTableStore.LookupEntry(areaId);
        Battlefield* battlefield = sBattlefieldMgr->GetBattlefieldToZoneId(target->GetZoneId());

        if (!area || (canFly && ((area->flags & AREA_FLAG_NO_FLY_ZONE) || (battlefield && !battlefield->CanFlyIn()))))
            canFly = false;

        uint32 mount = 0;

        if (MountSpellTemplate const* temp = sSpellMod->GetMountTemplate(GetSpellInfo()->Id))
        {
            switch (target->GetBaseSkillValue(SKILL_RIDING))
            {
                case 75:
                    mount = temp->mount60;
                    break;
                case 150:
                    mount = temp->mount100;
                    break;
                case 225:
                    if (canFly)
                        mount = temp->mount150;
                    else
                        mount = temp->mount100;
                    break;
                case 300:
                    if (canFly)
                    {
                        // 注意: 旧核心这一支取的是 mount60(不是 mount310), 属旧实现的既有写法。
                        // 按"保留旧行为"原则原样复刻 —— 改动会直接改变 310% 飞行坐骑的实测速度。
                        if (temp->mount310 && target->Has310Flyer(false))
                            mount = temp->mount60;
                        else
                            mount = temp->mount280;
                    }
                    else
                        mount = temp->mount100;
                    break;
                default:
                    break;
            }
        }

        if (mount)
        {
            PreventHitAura();
            target->CastSpell(target, mount, true);
        }

        if (petNumber)
            target->SetTemporaryUnsummonedPetNumber(petNumber);
    }

    void Register() override
    {
        OnEffectHitTarget += SpellEffectFn(spell_gen_mount_custom::HandleMount, EFFECT_2, SPELL_EFFECT_SCRIPT_EFFECT);
    }
};

// --------------------------------------------------------------------------------------------------
// 光环触发 (旧 Unit.cpp:9121, `_技能_光环触发` + `_技能_数据库修改` 第一段)
// 绑定由 SpellMod::SyncAuraTriggerBindings 在启动期写入 spell_script_names, 只挂到配置了的光环上。
// 差异见文件头 [已知差异 7]。
// --------------------------------------------------------------------------------------------------
class spell_zh_combat_aura_trigger : public AuraScript
{
    PrepareAuraScript(spell_zh_combat_aura_trigger);

    void HandleEffectProc(AuraEffect const* aurEff, ProcEventInfo& eventInfo)
    {
        // 旧核心只对这两类效果进入 HandleProcTriggerSpell(旧 Unit.cpp:15378-15458 的 dispatch),
        // 其余类型不调 AuraTrigger —— 这里保持同一过滤。
        AuraType const auraType = aurEff->GetAuraType();

        if (auraType != SPELL_AURA_PROC_TRIGGER_SPELL && auraType != SPELL_AURA_PROC_TRIGGER_SPELL_WITH_VALUE)
            return;

        // 旧核心 AuraTrigger(this, victim, ...): this = 光环持有者, victim = proc 对面单位。
        // 取值方式与新核心原生 HandleProcTriggerSpellAuraProc(SpellAuraEffects.cpp:6907)一致。
        Unit* caster = GetTarget();
        Unit* victim = caster == eventInfo.GetActor() ? eventInfo.GetActionTarget() : eventInfo.GetActor();

        Unit* target = nullptr;

        if (sSpellMod->QueueAuraTrigger(caster, victim, aurEff->GetSpellInfo(), eventInfo.GetSpellInfo(),
                                        eventInfo.GetTypeMask(), target, aurEff))
            PreventDefaultAction();     // 等价旧核心 `if (AuraTrigger(...)) return true;`
    }

    void Register() override
    {
        OnEffectProc += AuraEffectProcFn(spell_zh_combat_aura_trigger::HandleEffectProc, EFFECT_ALL, SPELL_AURA_ANY);
    }
};

void AddSC_zh_combat_spellmod()
{
    new ZhCombatSpellMod_WorldScript();
    new ZhCombatSpellMod_GlobalScript();
    new ZhCombatSpellMod_PlayerScript();
    new ZhCombatSpellMod_SpellScript();
    new ZhCombatSpellMod_UnitScript();

    RegisterSpellScript(spell_gen_mount_custom);
    RegisterSpellScript(spell_zh_combat_aura_trigger);
}
