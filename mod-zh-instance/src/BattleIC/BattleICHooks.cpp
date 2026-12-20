// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-2 BattleIC(吃鸡战场) —— 钩子接线层
//
// 旧核心对应: 旧 `BattleIC.cpp:451-568`
//   - `BGICPlayerScript`(PlayerScript, 脚本名 "BGICPlayerScript")
//   - `spell_bgic_shoot`(SpellScriptLoader, 脚本名 "spell_bgic_shoot")
//   - `AddSC_BGICScript()`(旧 `ScriptLoader.cpp:218` 声明 / `:956` 调用)
//
// [要点 1] 三个钩子的落点与"空实现"的处理
//   旧 `BGICPlayerScript` 声明了 6 个回调, 其中 3 个是**空实现**(`OnCreatureKill(Player*, Creature*)`
//   / `OnUseGameObject` / `OnUpdateZone(Player*, uint32, uint32)` —— 函数体里只有一个空行)。
//   本模块**不**注册这三个空实现: 空 override 不产生任何行为, 却会让 `enabledHooks` 多三条无用项,
//   反而给"漏列钩子"这类排查添噪声。真正有内容的三个是:
//     `OnPVPKill` → `sBGIC->OnPVPKill` + `CheckStop`(旧 `:466-470`)
//     `OnPlayerKilledByCreature` → `sBGIC->OnCreatureKill`(旧 `:472-475`)
//     `OnMapChanged` → `sBGIC->RemovePlayer`(旧 `:482-485`)
//
// [要点 2] 本脚本**没有**布尔否决型钩子 ⇒ 与其它序位的注册顺序无关
//   (`CALL_ENABLED_HOOKS` 是"全跑一遍"; 只有 `CALL_ENABLED_BOOLEAN_HOOKS` 才"先注册者胜")。
//   因此 `AddSC_zh_instance_battleic()` 放在 `Addmod_zh_instanceScripts()` 的哪里都可以。
//
// [要点 3] 脚本名: 只有 `spell_script_names.script_name` 与 `creature_template.ScriptName`
//   才是**数据库绑定**, PlayerScript 的名字只用于日志 ⇒ 按本模块惯例改名为
//   `ZhInstanceBattleIC_PlayerScript`。但 `spell_bgic_shoot` **必须逐字保留**(见下)。
// ==================================================================================================

#include "BattleIC.h"

#include <string>

#include "Chat.h"
#include "Creature.h"
#include "Object.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "SpellScript.h"

// --------------------------------------------------------------------------------------------------
// 旧 `BGICPlayerScript`
// --------------------------------------------------------------------------------------------------
class ZhInstanceBattleIC_PlayerScript : public PlayerScript
{
public:
    ZhInstanceBattleIC_PlayerScript() : PlayerScript("ZhInstanceBattleIC_PlayerScript", {
        PLAYERHOOK_ON_PVP_KILL,
        PLAYERHOOK_ON_PLAYER_KILLED_BY_CREATURE,
        PLAYERHOOK_ON_MAP_CHANGED
    }) { }

    void OnPlayerPVPKill(Player* killer, Player* killed) override
    {
        sBGIC->OnPVPKill(killer, killed);
        sBGIC->CheckStop();
    }

    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        sBGIC->OnCreatureKill(killer, killed);
    }

    void OnPlayerMapChanged(Player* player) override
    {
        sBGIC->RemovePlayer(player);
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `spell_bgic_shoot`
//
// ★ 脚本名必须**逐字**保留: 它是线上 `spell_script_names.script_name` 的值, 改名即静默解绑。
//   新核心已经没有 `SpellScriptLoader` 了(见 AGENTS.md: 用 `RegisterSpellScript`), 而
//   `RegisterSpellScript(X)` 取的脚本名就是 `#X` ⇒ 把类名直接取作 `spell_bgic_shoot` 即可
//   (旧核心是 `SpellScriptLoader("spell_bgic_shoot")` + 一个内层 SpellScript, 名字同源)。
//
// ⚠️ 本脚本的"业务逻辑"在旧核心里就是**空的**: 唯一动作是给施法者打一行调试文本 "2"。
//    真正想做的事全在被注释掉的那段里(随机化落点 + 改写 `m_targets`)。逐字保留这份"空逻辑",
//    只修掉会崩服的路径 —— 见下面的缺陷 (4)。
// --------------------------------------------------------------------------------------------------
class spell_bgic_shoot : public SpellScript
{
    PrepareSpellScript(spell_bgic_shoot);

    SpellCastResult Cast()
    {
        Unit* caster = GetCaster();

        // ★ 已修复的旧核心缺陷 (4): `spell_bgic_shoot::Cast()` 的三处空指针解引用
        //   旧行为(旧 `BattleIC.cpp:504-539`):
        //     ① `caster` 未判空、且未判是不是玩家 ⇒ 生物施法时 `caster->ToPlayer()` 返回 nullptr,
        //        后面 `ChatHandler(nullptr)` 是 UB;
        //     ② `GetSpell()->m_targets.GetDstPos()` 未判空, 而 `GetDstPos()` 在"没有目标点"时
        //        返回 nullptr ⇒ 直接 `->GetPositionX()` 崩;
        //     ③ `Creature* victim = caster->FindNearestCreature(3, 100);` 之后**不判空**就用
        //        `victim->GetPositionX()` —— creature entry 3 在标准库里不存在 ⇒
        //        `FindNearestCreature(3, 100)` 几乎恒返回 nullptr ⇒ **只要这个 spell 被施放就崩服**。
        //   修复: 三个前置条件任一不满足就直接 `return SPELL_CAST_OK`(不改变施法结果, 只摘掉崩溃路径)。
        //   影响面: 修复前后**可达的行为完全一样**(旧路径要么崩、要么只打一行 "2"), 所以这是纯收益。
        //   回退: 去掉下面三个 if。
        if (!caster || !caster->IsPlayer())
            return SPELL_CAST_OK;

        WorldLocation const* dst = GetSpell()->m_targets.GetDstPos();

        if (!dst)
            return SPELL_CAST_OK;

        Creature* victim = caster->FindNearestCreature(3, 100);

        if (!victim)
            return SPELL_CAST_OK;

        // 旧核心在这里取了 `float x/y/z = dst->GetPositionX/Y/Z()` 三个局部量, 但**全程没有被读取**
        // (只在上面那段被注释掉的实现里用过) ⇒ 本模块不声明它们: 声明了会触发 `-Werror` 下的
        // `-Wunused-variable`(铁律: "迁移时多写的变量直接删")。

        Position srcPos;
        srcPos.m_positionX = caster->GetPositionX();
        srcPos.m_positionY = caster->GetPositionY();
        srcPos.m_positionZ = caster->GetPositionZ();

        Position victimPos;
        victimPos.m_positionX = victim->GetPositionX();
        victimPos.m_positionY = victim->GetPositionY();
        victimPos.m_positionZ = victim->GetPositionZ();

        // 旧核心写法是 `if ((&srcPos)->HasInArc(1.0f, (&victimPos)))` —— 语义与下面一致, 只是取了地址。
        if (srcPos.HasInArc(1.0f, &victimPos))
            // ⚠️ 必须显式传 `std::string_view`: 否则会命中 `PSendSysMessage(char const* fmt, Args&&...)`
            //    变参重载, 把文案当成格式串解析(与 47a 记下的 `SendNotification` 是同一个坑)。
            ChatHandler(caster->ToPlayer()->GetSession()).PSendSysMessage(std::string_view("2"));

        return SPELL_CAST_OK;
    }

    void ChangeDest(SpellEffIndex effIndex)
    {
        PreventHitDefaultEffect(effIndex);
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_bgic_shoot::Cast);
        OnEffectHit += SpellEffectFn(spell_bgic_shoot::ChangeDest, EFFECT_0, SPELL_EFFECT_TRIGGER_MISSILE);
    }

    // 旧核心还有一个 `bool Load() { _x = _y = _z = 0.0f; return true; }` 与三个 `float _x/_y/_z` 成员
    // —— 那三个成员只在 Load 里被赋值、从未被读取(读取点全在被注释掉的实现里) ⇒ 不迁移。
    // 行为等价: `Load()` 恒返回 true(基类默认实现就是 `return true`), 去掉它不改变任何东西。
};

void AddSC_zh_instance_battleic()
{
    new ZhInstanceBattleIC_PlayerScript();

    // `RegisterSpellScript(X)` 内部 `new GenericSpellAndAuraScriptLoader<X, ...>(#X, ...)`,
    // 脚本名即 `#X` = "spell_bgic_shoot"(逐字保留线上绑定)。
    RegisterSpellScript(spell_bgic_shoot);
}
