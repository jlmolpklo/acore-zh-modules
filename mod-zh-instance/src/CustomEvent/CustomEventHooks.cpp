#include "CustomEvent.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

#include "Creature.h"
#include "Map.h"
#include "MotionMaster.h"
#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "ScriptedCreature.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "Unit.h"
#include "WaypointMgr.h"

// ==================================================================================================
// mod-zh-instance / B5 · 序位 47a CustomEvent(活动框架) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新核心落点                        | 级别
//   ----------------------------------------------------|----------------------------------|------
//   Map.cpp:882    sEvent->Update(this, t_diff)          | AllMapScript::OnMapUpdate         | (B)
//   GameEventMgr.cpp:1288 sEvent->Start(event_id)        | GameEventScript::OnStart          | (B)
//     (StartEvent 末尾, "在此做自定义事件处理")            |   ★ 见下 [要点 2]                  |
//   GameEventMgr.cpp:196  sEvent->Stop(event_id)         | GameEventScript::OnStop           | (B)
//     (StopEvent 开头)                                   |                                   |
//   Unit.cpp:891   killer->UpdateEventDamage(...)        | UnitScript::OnDamage              | (C)
//     (在 `if (attacker && attacker != victim)` +        |   ★ 见下 [要点 3]                  |
//      `Player* killer = attacker->GetCharmerOr...`)     |                                   |
//   Unit.cpp:10198 player->UpdateEventHeal(victim, gain) | UnitScript::OnHeal                | (C)
//     (先做图腾 → GetOwner(), 再 ToPlayer())             |   ★ 见下 [要点 3]                  |
//   Unit.cpp:16888 pl->UpdateEventKills(victim)          | PlayerScript::                     | (C)
//     :16889 killedPlr->UpdateEventKilleds(pl)          |   OnPlayerPVPKill /                |
//     :16909 killerPlr->UpdateEventKills(killedPlr)     |   OnPlayerCreatureKill /           |
//     :16910 killedPlr->UpdateEventKilleds(killerPlr)   |   OnPlayerCreatureKilledByPet /    |
//   Unit.cpp:16891/16912 sScriptMgr->OnPVPKill           |   OnPlayerKilledByCreature         |
//     :16894/16915 sScriptMgr->OnCreatureKill           |   ★ 见下 [要点 4]                  |
//   Event.cpp:94   EventPlayerScript::OnCreatureKill     | PlayerScript::OnPlayerCreatureKill |
//   Event.cpp:116  EventPlayerScript::OnPVPKill          | PlayerScript::OnPlayerPVPKill      |
//   Event.cpp:135  EventPlayerScript::OnUpdateZone       | PlayerScript::OnPlayerUpdateZone   | (A)
//   Event.cpp:151  EventPlayerScript::OnMapChanged       | PlayerScript::OnPlayerMapChanged   | (A)
//   Player.cpp:6208 sEvent->DiedTele(this)               | PlayerScript::                     | (A)
//     (`if (sEvent->DiedTele(this)) return;` 在          |   OnPlayerCanRepopAtGraveyard      |
//      RepopAtGraveyard 中段, 命中即提前返回)            |   ★ 返回值必须取反, 见 [要点 1]     |
//   Event.cpp:105  EventPlayerScript::OnUseGameObject    | **不迁移 —— 旧核心死钩子**         |  —
//                                                      (见下 [要点 5])                      |
//   MainFunc.cpp:339/343/511 三处 case                   | sEvent->RegisterToMainFunc()      | (A)
//                                                      (已在 CustomEvent.cpp 落地)          |
//   Event.cpp:170  `CreatureScript("StageTrigger")`      | CreatureScript("StageTrigger")    | (A)
//     (旧 `StageTriggerAI`)                             |   脚本名逐字保留, 见 [要点 6]       |
//   Event.cpp:239  `CreatureScript("HitSpellClone")`     | CreatureScript("HitSpellClone")   | (A)
//     (旧 `HitSpellCloneAI`)                            |   脚本名逐字保留, 见 [要点 6]       |
//
//   (A) = 语义完全等价;  (B) = 落点从"核心硬编码"改为钩子, 触发时机一致;
//   (C) = 语义等价, 但新核心把旧的一条调用拆成了多条钩子 / 参数口径不同, 需逐条对应。
//
// --------------------------------------------------------------------------------------------------
// [要点 6] 序位 47b-3 追加的两个 CreatureScript(旧 `AddSC_CustomEventScript()` 的另外两个)
//
//   它们**不属于**活动框架(`_EventId` 驱动), 而是"常驻野外玩法" ⇒ 单独一节放在本文件末尾,
//   连同 2 条已修复的旧核心缺陷 / 2 条"核对过但不修"一起说明。
//   ⚠️ 脚本名 "StageTrigger" / "HitSpellClone" 是线上 `creature_template.ScriptName` 的值,
//      改名即静默解绑(那两个 NPC 变成普通生物, 无任何报错)。
//
// --------------------------------------------------------------------------------------------------
// [要点 1] `OnPlayerCanRepopAtGraveyard` 是"最顶部 + 布尔否决"钩子, 返回值必须取反
//
//   新核心 `Player::RepopAtGraveyard()`(Player.cpp:4994) 的结构:
//       :5001  if (!sScriptMgr->OnPlayerCanRepopAtGraveyard(this)) return;   ← 唯一插手点(最顶部)
//       ...    找最近墓地 -> TeleportTo -> RemovePlayerFlag(OUT_OF_BOUNDS)
//   旧核心的插入点在**中段**(`m_deathTimer = 0` 之后、送墓地之前), 语义是
//   `if (sEvent->DiedTele(this)) return;`(命中就提前返回)。
//   ⇒ 新写法是 `return !sEvent->DiedTele(player);` —— DiedTele 返回 true(已接管) ⇒ 钩子返回
//     false ⇒ 核心不再往下走; DiedTele 返回 false(没接管) ⇒ 钩子返回 true ⇒ 放行默认流程。
//   `CALL_ENABLED_BOOLEAN_HOOKS`(ScriptMgrMacros.h)是 `for (...) { if (action) return false; }`
//   ⇒ **先注册者胜**: 本序位的钩子返回 false 时, 序位 45 InstanceDieTele 的钩子根本不会被执行。
//   这正是旧核心的顺序(`sEvent->DiedTele` 先、`sInstanceDieTele->Tele` 后) ⇒ 因此
//   `ScriptLoader.cpp` 里 `AddSC_zh_instance_customevent()` **必须排在**
//   `AddSC_zh_instance_instancedietele()` 之前(该文件已留 TODO)。
//
// --------------------------------------------------------------------------------------------------
// [要点 2] Start / Stop 的挂载点与旧核心逐字对齐(两个钩子位置都由核心给出, 无选择余地)
//
//   旧: `StartEvent` 的**最末尾** `sEvent->Start(event_id)`;
//   新: `GameEventMgr::StartEvent` 在 `if (IsActiveEvent(eventId))` 为真时分发
//       `sScriptMgr->OnGameEventStart(eventId)`(新 GameEventMgr.cpp:155 / :188 两处,
//       对应旧核心 StartEvent 的两个 return 分支, 位置等价)。
//   旧: `StopEvent` 的**最开头** `sEvent->Stop(event_id)`;
//   新: `GameEventMgr::StopEvent` 末尾 `if (!IsActiveEvent(eventId)) sScriptMgr->OnGameEventStop(...)`
//       (新 :236-237)。位置从"开头"挪到了"末尾", 但 `StopEvent` 中间那段只做
//       RemoveActiveEvent / UnApplyEvent / 清 worldstate / 清 DB 条件存档, 都不读本模块状态
//       ⇒ 语义等价(记为本序位 [已知差异 1])。
//
// --------------------------------------------------------------------------------------------------
// [要点 3] 伤害 / 治疗: 旧核心是"核心里的两行直调", 新核心拆成 UnitScript 钩子
//
//   旧 `Unit::DealDamage`(Unit.cpp:860-893):
//       if (attacker && attacker != victim)
//           if (Player* killer = attacker->GetCharmerOrOwnerPlayerOrPlayerItself())
//               ... killer->UpdateEventDamage(victim, damage);      ← 在函数**靠后**的位置
//   新 `Unit::DealDamage`(Unit.cpp:998)在**较早**的位置无条件分发
//       `sScriptMgr->OnDamage(attacker, victim, damage)`
//   ⇒ 钩子里必须自己补上旧的两层收窄(`attacker && attacker != victim` + 取 owner-player),
//     否则"宠物/图腾打人"会算不到主人头上, 而"自己打自己"会被多算。
//   ⚠️ 触发时机比旧核心早一点点(旧在成就/战场计分之后)。这中间没有任何东西会改写
//      `damage`, 且 `UpdateEventDamage` 只做累加 ⇒ 语义等价(记为 [已知差异 2])。
//   ⚠️ `damage` / `gain` 在钩子里是 `uint32&`, 而旧 `Player::UpdateEvent*` 的形参是 `float`
//      ⇒ 显式 `float(...)` 转换(与旧核心的隐式转换等价)。
//
//   旧 `Unit::DealHeal`(Unit.cpp:10180-10198):
//       Unit* unit = healer;
//       if (healer && healer->GetTypeId() == TYPEID_UNIT && healer->ToCreature()->IsTotem())
//           unit = healer->GetOwner();
//       if (!unit) return;
//       if (Player* player = unit->ToPlayer())
//           if (healer != victim) player->UpdateEventHeal(victim, gain);
//   新 `Unit::DealHeal` 在 :8072 分发 `sScriptMgr->OnHeal(healer, victim, gain)`, 而上面那段
//   "图腾 → GetOwner()" 在**其后**(:8074-8078) ⇒ 钩子里必须自己复刻这三步收窄。
//   注意 `healer != victim` 这一条(自己治疗自己不计入)也要照抄。
//
// --------------------------------------------------------------------------------------------------
// [要点 4] 击杀: 旧核心一条 `Unit::Kill` 拆成了四条新钩子, 且"计数器"与"事件推进"落点不同
//
//   旧 `Unit::Kill`(Unit.cpp:16875-16920)是两个**并列**分支:
//     ① 宠物分支(`killer->GetOwner()->ToPlayer()`, 与 `sScriptMgr->OnPVPKill/OnCreatureKill`
//        同时**还**写了 Kills/Killeds 计数器):
//          玩家受害者 ⇒ UpdateEventKills(pl, victim) + UpdateEventKilleds(killedPlr, pl)
//                       + OnPVPKill 的那套推进
//          生物受害者 ⇒ 只有 OnCreatureKill 的那套推进(**不计数**)
//     ② 玩家直杀分支: 同上, 但玩家受害者才计数。
//
//   新核心把这两条路拆成了四个钩子, 覆盖关系如下(逐条对应, 一个都不许漏):
//     * `OnPlayerPVPKill(killer, killed)`                ← 玩家直杀玩家(新 Unit.cpp:14243)
//     * `OnPlayerCreatureKill(killer, creature)`         ← 玩家直杀生物(:14245)
//     * `OnPlayerCreatureKilledByPet(owner, creature)`   ← 宠物/图腾杀生物(:14046)
//     * `OnPlayerKilledByCreature(creature, player)`     ← 生物杀玩家(:14250)
//       ⚠️ 这一条在旧核心**同时**承载"宠物杀玩家"这条路(宠物是 Creature ⇒ 走
//          `else if (killer->ToCreature())`), 所以它里面必须再判一次"这只生物是不是玩家的
//          宠物/图腾", 是才补上旧宠物分支的计数 + PVP 推进; 不是(野生怪杀人)则什么都不做
//          —— 与旧核心 `EventPlayerScript::OnPlayerKilledByCreature` 是**空实现**一致。
//       ⚠️ 宠物杀玩家时, 新核心**还会**发一次 `OnPlayerCreatureKilledByPet(owner, nullptr)`
//          (第二参是 `victim->ToCreature()`, 玩家没有 ToCreature ⇒ nullptr) ⇒ 该分支里
//          必须判 `creature != nullptr` 再推进, 否则同一个击杀会推进两次。
//
//   ⚠️ 只接 `OnPlayerCreatureKill` 会漏掉"宠物击杀"整条路(无编译错误、无运行时报错)——
//      与序位 44 Deadline 踩过的坑同源。
//
// --------------------------------------------------------------------------------------------------
// [要点 5] 旧 `EventPlayerScript::OnUseGameObject` 是**死钩子**, 不迁移
//
//   旧核心 `Event.cpp:105` 定义了它, 但全 `src/server/game/` 里**没有任何**
//   `sScriptMgr->OnUseGameObject(...)` 调用点(Grep 实测 0 命中) ⇒ 它从来没有被触发过。
//   同名的定义还出现在 `BattleIC.cpp:461` / `Scripts/GameObjectScripts.cpp:48`, 同样是死代码。
//   ⇒ 按"死代码一律原样保留(不静默启用)"的处置原则: 不迁移、不新增等价钩子, 只在此留档。
//   (新核心确实没有"玩家使用 GameObject"的玩家级钩子; 若将来要补, 最近的落点是
//    `GameObjectScript::OnLootStateChanged` 的 `GO_ACTIVATED` 状态, 但那是**另一个语义**,
//    不能当等价物用。)
//
// --------------------------------------------------------------------------------------------------
// [已知差异] 2 条(核心零改动下不可完全对齐, 均为"时机"级, 不影响可达行为)
//
//   [1] `Stop` 的分发点从 `StopEvent` 开头挪到末尾(见 [要点 2])。
//   [2] `OnDamage` / `OnHeal` 的分发点比旧核心那两行直调**略早**(见 [要点 3])。
//
// --------------------------------------------------------------------------------------------------
// [线程安全]
//
//   `AllMapScript::OnMapUpdate` 由 `MapUpdater` 的 N 个 worker 线程并行调用(每张图一个线程),
//   而 `UnitScript` / `PlayerScript` 的其余钩子跑在"玩家/单位所在地图"的更新线程上 ⇒
//   本类所有入口都只做"转发", 状态一律由 `CustomEvent` 自己的 `_stateMutex` 保护
//   (recursive, 理由见 CustomEvent.cpp 的"线程安全"节)。**本文件不持有任何状态**。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 活动的开始 / 结束(旧 GameEventMgr.cpp:196 / :1288 的两处直调)
// --------------------------------------------------------------------------------------------------
class ZhInstanceCustomEvent_GameEventScript : public GameEventScript
{
public:
    ZhInstanceCustomEvent_GameEventScript() : GameEventScript("ZhInstanceCustomEvent_GameEventScript", {
        GAMEEVENTHOOK_ON_START,
        GAMEEVENTHOOK_ON_STOP
    }) { }

    void OnStart(uint16 eventId) override
    {
        sEvent->Start(eventId);
    }

    void OnStop(uint16 eventId) override
    {
        sEvent->Stop(eventId);
    }
};

// --------------------------------------------------------------------------------------------------
// 逐图 tick(旧 Map.cpp:882 `sEvent->Update(this, t_diff)`)
// --------------------------------------------------------------------------------------------------
class ZhInstanceCustomEvent_MapScript : public AllMapScript
{
public:
    ZhInstanceCustomEvent_MapScript() : AllMapScript("ZhInstanceCustomEvent_MapScript", {
        ALLMAPHOOK_ON_MAP_UPDATE
    }) { }

    void OnMapUpdate(Map* map, uint32 diff) override
    {
        sEvent->Update(map, diff);
    }
};

// --------------------------------------------------------------------------------------------------
// 伤害 / 治疗累加(旧 Unit.cpp:891 / :10198 的两处直调)
// --------------------------------------------------------------------------------------------------
class ZhInstanceCustomEvent_UnitScript : public UnitScript
{
public:
    // ⚠️ `UnitScript` 的第二参是 `addToScripts`(不是脚本名之后的钩子集合), 钩子集合在第三位。
    ZhInstanceCustomEvent_UnitScript() : UnitScript("ZhInstanceCustomEvent_UnitScript", true, {
        UNITHOOK_ON_DAMAGE,
        UNITHOOK_ON_HEAL
    }) { }

    // 旧 Unit.cpp:860-891 的两层收窄, 逐条复刻(见 [要点 3])。
    void OnDamage(Unit* attacker, Unit* victim, uint32& damage) override
    {
        if (!attacker || attacker == victim)
            return;

        if (Player* killer = attacker->GetCharmerOrOwnerPlayerOrPlayerItself())
            sEvent->UpdateEventDamage(killer, victim, float(damage));
    }

    // 旧 Unit.cpp:10180-10198 的三步收窄, 逐条复刻(见 [要点 3])。
    void OnHeal(Unit* healer, Unit* victim, uint32& gain) override
    {
        if (!healer)
            return;

        Unit* unit = healer;

        if (healer->IsCreature() && healer->ToCreature()->IsTotem())
            unit = healer->GetOwner();

        if (!unit)
            return;

        if (Player* player = unit->ToPlayer())
            if (healer != victim)
                sEvent->UpdateEventHeal(player, victim, float(gain));
    }
};

// --------------------------------------------------------------------------------------------------
// 击杀推进 / 计数 / 换区 / 换图 / 登出 / 释放尸体
// --------------------------------------------------------------------------------------------------
class ZhInstanceCustomEvent_PlayerScript : public PlayerScript
{
public:
    // ⚠️ 枚举必须列全(铁律 10): 下面 8 个钩子里, 除 `PLAYERHOOK_ON_MAP_CHANGED` 之外的 7 个
    //    都由 `CALL_ENABLED_*HOOKS` 分发, 显式列了集合却漏掉某个 = 那个钩子静默失效
    //    (无编译错误、无运行时报错)。
    //
    // ★ `PLAYERHOOK_ON_MAP_CHANGED` 是个**例外, 且是"列不列都生效"**: 它的分发点
    //   `ScriptMgr::OnPlayerEnterMap`(AllMapScript.cpp:191-194)走的是
    //       ExecuteScript<PlayerScript>([=](PlayerScript* script) { script->OnPlayerMapChanged(player); });
    //   而 `ExecuteScript`(ScriptMgrMacros.h:55-65)是**遍历 `ScriptPointerList` 逐个调用**、
    //   **完全不看 `EnabledHooks`** ⇒ 列了不多余、不列也不会漏。
    //   (这正是 `apps/verify_module.py` 第 [3] 项对本类、以及 MapMod / Deadline 的同类写法
    //    报"多列了 PLAYERHOOK_ON_MAP_CHANGED(非致命)"的原因 —— 那个检查器的反推索引只认
    //    `CALL_ENABLED_*` 调用点, `ExecuteScript` 分发的钩子不在索引里。)
    //   这里保留它只为"读代码时一眼看出这个类关心换图", 不是功能需要。
    ZhInstanceCustomEvent_PlayerScript() : PlayerScript("ZhInstanceCustomEvent_PlayerScript", {
        PLAYERHOOK_ON_CREATURE_KILL,
        PLAYERHOOK_ON_PVP_KILL,
        PLAYERHOOK_ON_CREATURE_KILLED_BY_PET,
        PLAYERHOOK_ON_PLAYER_KILLED_BY_CREATURE,
        PLAYERHOOK_ON_UPDATE_ZONE,
        PLAYERHOOK_ON_MAP_CHANGED,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD
    }) { }

    // 旧 Unit.cpp:16904-16912(玩家直杀玩家) = 守卫 + 两句计数 + 旧
    // `Event.cpp:116-128 EventPlayerScript::OnPVPKill` 的六句推进 + Process, 逐句保留。
    void OnPlayerPVPKill(Player* killer, Player* killed) override
    {
        if (!killer || !killed)
            return;

        // 旧 Unit.cpp:16906-16907: 自己杀自己直接 return(既不计数也不推进)。
        if (killer->GetGUID() == killed->GetGUID())
            return;

        if (!sEvent->Valid())
            return;

        // ⚠️ 计数只在"玩家直杀玩家"与"宠物杀玩家"两路发生; 玩家直杀生物 / 宠物杀生物
        //    **不计数**(旧 `Unit::Kill` 的 else 分支只调 OnCreatureKill)—— 见 [要点 4]。
        sEvent->UpdateEventKills(killer, killed);
        sEvent->UpdateEventKilleds(killed, killer);

        AdvancePvPKill(killer, killed);
    }

    // 旧 Event.cpp:94-103 `EventPlayerScript::OnCreatureKill` 的四句推进, 逐句保留。
    // ⚠️ 旧核心在"玩家直杀"与"宠物击杀"两条路上都会调它 ⇒ 这里必须同时接
    //    `OnPlayerCreatureKill` 与 `OnPlayerCreatureKilledByPet`(见 [要点 4])。
    void OnPlayerCreatureKill(Player* /*killer*/, Creature* killed) override
    {
        if (!killed)
            return;

        if (!sEvent->Valid())
            return;

        AdvanceCreatureKill(killed);
    }

    // 宠物 / 图腾击杀生物(新核心为这条路单独给了一个钩子, 旧核心没有)。
    // `killed` 为 nullptr = 受害者是玩家(新核心把 `victim->ToCreature()` 直接传了进来),
    // 那条路由 `OnPlayerKilledByCreature` 负责 ⇒ 这里必须跳过, 否则重复推进。
    void OnPlayerCreatureKilledByPet(Player* /*petOwner*/, Creature* killed) override
    {
        if (!killed)
            return;

        if (!sEvent->Valid())
            return;

        AdvanceCreatureKill(killed);
    }

    // 生物杀玩家。旧核心的"宠物杀玩家"也走这条(宠物是 Creature), 所以这里要再判一次
    // "这只生物有没有玩家主人": 有 ⇒ 补上旧宠物分支的计数 + PVP 推进; 没有(野生怪) ⇒ 什么都不做
    // (旧 `EventPlayerScript::OnPlayerKilledByCreature` 是空实现)。
    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        if (!killer || !killed)
            return;

        Player* owner = killer->GetCharmerOrOwnerPlayerOrPlayerItself();

        if (!owner)
            return;

        if (!sEvent->Valid())
            return;

        // 旧 Unit.cpp:16885-16886 的"自己杀自己"守卫。
        if (owner->GetGUID() == killed->GetGUID())
            return;

        sEvent->UpdateEventKills(owner, killed);
        sEvent->UpdateEventKilleds(killed, owner);

        AdvancePvPKill(owner, killed);
    }

    // 旧 Event.cpp:135-149 `EventPlayerScript::OnUpdateZone`
    // ⚠️ 新核心的 `OnPlayerUpdateZone` 在**同 zone 的强制刷新**时也会被调用(核心调用点无条件),
    //    旧核心那句 `m_zoneUpdateId != newZone` 守卫在这里由"直接比较 newZone"天然满足
    //    —— 不需要像序位 43 MapMod 那样自管 `_lastZone`(它比的是"旧 zone", 钩子不给)。
    void OnPlayerUpdateZone(Player* player, uint32 newZone, uint32 /*newArea*/) override
    {
        if (!sEvent->InEvent(player))
            return;

        int32 zone = sEvent->GetZoneId();

        if (zone <= 0)
            return;

        if (zone == int32(newZone))
            return;

        sEvent->EventRest(player);
    }

    // 旧 Event.cpp:151-165 `EventPlayerScript::OnMapChanged`
    void OnPlayerMapChanged(Player* player) override
    {
        if (!sEvent->InEvent(player))
            return;

        int32 zone = sEvent->GetZoneId();

        if (zone >= 0)
            return;

        if (-zone == int32(player->GetMapId()))
            return;

        sEvent->EventRest(player);
    }

    // 新架构新增(旧核心没有对应物): 玩家离线时清掉逐角色状态。
    // 旧核心 `_EventData` 挂在 Player 对象上, 对象销毁即消失; 本模块是"以 guidLow 为键的表",
    // 不清就会让下一位拿到同一 guidLow 的玩家凭空继承上一份战绩/阵营。详见 .cpp 的实现注释。
    void OnPlayerLogout(Player* player) override
    {
        sEvent->OnPlayerLogout(player);
    }

    // 旧 Player.cpp:6208 `if (sEvent->DiedTele(this)) return;` —— 返回值取反, 见 [要点 1]。
    // ⚠️⚠️ 写反(直接 `return sEvent->DiedTele(player);`)会让**没在活动里**的玩家释放尸体后
    //      什么都不发生: 既不复活也不送墓地, 卡在尸体状态。
    [[nodiscard]] bool OnPlayerCanRepopAtGraveyard(Player* player) override
    {
        return !sEvent->DiedTele(player);
    }

private:
    // 旧 `EventPlayerScript::OnCreatureKill` 的四句(逐句顺序保留)。
    static void AdvanceCreatureKill(Creature* killed)
    {
        sEvent->UpdateActive(killed);
        sEvent->UpdatePhase(killed);
        sEvent->UpdateWorldState(killed);
        sEvent->Process(killed);
    }

    // 旧 `EventPlayerScript::OnPVPKill` 的六句 + Process(逐句顺序保留)。
    static void AdvancePvPKill(Player* killer, Player* killed)
    {
        sEvent->UpdateActive(killer, true);
        sEvent->UpdateActive(killed, false);
        sEvent->UpdatePhase(killer, true);
        sEvent->UpdatePhase(killed, false);
        sEvent->UpdateWorldState(killer, true);
        sEvent->UpdateWorldState(killed, false);
        sEvent->Process(killer);
    }
};

// ==================================================================================================
// 序位 47b-3: 旧 `AddSC_CustomEventScript()` 里的两个**野外 CreatureScript**
//
// 旧核心位置(都在旧 `Event.cpp` 里, 但**不属于**活动框架):
//   `StageTrigger`  —— 旧 `Event.cpp:169-231`(脚本名 "StageTrigger", 野外挑战"胜者为王")
//   `HitSpellClone` —— 旧 `Event.cpp:234-440`(脚本名 "HitSpellClone")
// 旧 `Event.cpp:442-447` 的 `AddSC_CustomEventScript()` 一并注册三个脚本:
//   `EventPlayerScript`(已在上面落地) + 上面这两个
//   ⇒ 本模块同样在 `AddSC_zh_instance_customevent()` 里注册(1:1 映射, 不另开注册函数)。
//
// ★★ 两个脚本名必须**逐字**保留: 它们是线上 `creature_template.ScriptName` 的值, 改名即静默解绑。
//
// [可达性] 两者都是 `CreatureScript` ⇒ 有对应 `ScriptName` 的生物就会走, 且:
//   · `StageTriggerAI::Reset()` / `MoveInLineOfSight()` 没有任何活动守卫;
//   · `HitSpellCloneAI::Reset()` 也没有守卫。
//   ⇒ **真在跑**, 与 47a 的活动框架(`_EventId` 驱动)完全解耦 —— 这是"常驻野外玩法"。
//
// --------------------------------------------------------------------------------------------------
// [已修复的旧核心缺陷] 2 条(判据见 MEMORY.md 红线 5: 崩溃/UB 一律修)
//
//   (1) `StageTriggerAI::SummonedCreatureDies` 的 `killer->GetName()` 在 `killer == nullptr`
//       时是**空指针解引用崩服**。可达性: 调用点 `Unit.cpp:14180` 直接把 `Unit::Kill` 的
//       `killer` 传下来, 而 `Unit::Kill(nullptr, victim)` 是核心与脚本里的**常规写法**
//       (例: `src/server/scripts/Outland/BlackTemple/boss_illidan.cpp:403`) ⇒ 生物
//       "无击杀者死亡"时 killer 就是空。修法与本模块序位 46 `Stage.cpp` 的同类修复一致:
//       用 `"未知"` 占位; 正常路径(玩家/宠物打死)文案**逐字不变**, 只把崩溃改成不崩。
//
//   (2) `HitSpellCloneAI::MoveSpline` 的三处循环用 `uint8 i` 去比 `i_path->size()`
//       (`size_t`), 且 `_i` 也是 `uint8`。⚠️ `uint8` 在 255 处**回绕**, 而循环条件是
//       `i < size()` ⇒ **航点路径节点数 > 255 时死循环, 挂住地图 worker 线程**
//       (比崩溃更糟: 不产生 crash dump, 表现为该地图整体卡死)。
//       修法: 三个循环变量与 `_i` 全部改 `size_t`。节点数 <= 255 时行为**逐位相同**。
//       (注: 这不是"顺手改风格" —— 原写法在 `-Wall` 下还有 `uint8` vs `size_t` 的
//        `-Wsign-compare` 告警, 而本仓 CI 是 `-Werror`。)
//
// --------------------------------------------------------------------------------------------------
// [核对过但判定"不修"] 2 条
//
//   (a) `HitSpellCloneAI` 构造里 `MoveInterval = 20 * IN_MILLISECONDS`(20 **毫秒**),
//       而 `MoveSpline` 的判据是 `MoveTimer >= MoveInterval` ⇒ 实际上**每个 tick 都重建一次
//       spline**(每次还会三遍遍历航点表)。
//       看起来像"本想写 20 秒"的笔误, 但: ① 改成 20 秒会**明显改变**这个 NPC 的移动节奏
//       (从"每 tick 重算"变成"每 20 秒重算一次"), 属于可见行为变化, 不是修缺陷;
//       ② 当前写法下 NPC **确实在移动**(每次从当前位置重建 spline, 仍然沿路径推进),
//       只是多算了路径 ⇒ 代价是 CPU, 不是功能缺失; ③ 作者原本想要的间隔无从得知。
//       ⇒ 登记, 逐字保留。
//   (b) `HitSpellCloneAI::CastSpell` 里旧核心用局部变量名 `SpellVec` **遮蔽**了同名成员
//       (`std::vector<const SpellInfo*>`), 两者类型还不同(`std::vector<uint32>`)。
//       这不是缺陷(局部变量只在该函数内生效, 旧核心没有误用), 但极易误读
//       ⇒ 本模块把局部变量改名 `readySpells`(**纯改名, 无行为差异**)。
//
// --------------------------------------------------------------------------------------------------
// [线程安全]
//
//   两个 AI 都跑在**地图 worker 线程**, 且一个 AI 实例只属于一个生物 ⇒ `_summons` /
//   `_spellMap` / `_spellVec` / 各计时器都是实例私有的, **不需要加锁**。
//   唯一的跨线程调用是 `sEvent->BroadcastScreenMessage`(全服广播), 那是 CustomEvent 自己的
//   线程安全接口 ⇒ 本文件不引入共享可变状态。
//
//   ⚠️ 旧核心的 `uint32 MountSpells[8]` 是**非 const 的全局数组**(旧 Event.cpp:236)。
//      本模块加 `const`(全文件只读 ⇒ 纯收紧, 无行为差异), 同时因 `const` 的命名空间作用域
//      变量在 C++ 里是**内部链接** ⇒ 顺带避免与其它模块同名符号冲突。
// ==================================================================================================

// 旧 `Event.cpp:234-236`(逐字保留宏与数值)
#define MAX_MOUNT_SPELLS 8

uint32 const MountSpells[MAX_MOUNT_SPELLS] = { 95001, 95002, 95003, 95004, 95005, 95006, 95007, 95008 };

// --------------------------------------------------------------------------------------------------
// 旧 `StageTrigger::StageTriggerAI`(旧 `Event.cpp:175-225`)
// --------------------------------------------------------------------------------------------------
class StageTriggerAI : public ScriptedAI
{
public:
    explicit StageTriggerAI(Creature* creature) : ScriptedAI(creature), _summons(me)
    {
        _stage = 1;
        _active = true;
    }

    // 旧 `StageTriggerAI::JustSummoned(Creature*)`(旧 :187-191)
    void JustSummoned(Creature* summon) override
    {
        summon->GetMotionMaster()->MoveRandom(5.0f);
        _summons.Summon(summon);
    }

    // 旧 `StageTriggerAI::Reset()`(旧 :193-198)
    // ⚠️ 本函数**没有**任何活动守卫 ⇒ 每次刷新都会把"关卡进度"归零(见文件头"可达性")。
    void Reset() override
    {
        _stage = 1;
        _active = true;
        _summons.DespawnAll();
    }

    // 旧 `StageTriggerAI::MoveInLineOfSight(Unit*)`(旧 :200-209)
    // 三处要点(逐字保留):
    //   ① **不调用**基类 `CreatureAI::MoveInLineOfSight` —— 旧核心也没调 ⇒ 这个 NPC
    //      永不进战(它是"关卡台", 不是战斗单位)。
    //   ② 参数 `who` 在旧核心**从未被使用**(判据只看"召唤物是否清空 + 是否还在挑战中")
    //      ⇒ 新核心 `-Wextra` 下未使用的具名参数是硬错误, 故注释掉参数名。
    //   ③ 判据 = "上一关的生物已清空, 且还没打到第 11 关" ⇒ 任何单位走近就开下一关。
    //      **不加**"是否玩家/是否敌对"的过滤 —— 那是发明行为。
    void MoveInLineOfSight(Unit* /*who*/) override
    {
        if (_summons.empty() && _active)
        {
            sEvent->BroadcastScreenMessage(Acore::StringFormat("[胜者为王]：第{}关开始!", _stage));
            me->SummonCreatureGroup(_stage);
        }
    }

    // 旧 `StageTriggerAI::SummonedCreatureDies(Creature*, Unit*)`(旧 :211-224)
    void SummonedCreatureDies(Creature* summon, Unit* killer) override
    {
        // ★ 已修复的旧核心缺陷 (1): 旧核心是裸的 `killer->GetName()`, killer 为空即崩服。
        //   详见本文件头 [已修复的旧核心缺陷] (1)。正常路径文案逐字不变。
        std::string killerName = killer ? killer->GetName() : std::string("未知");

        sEvent->BroadcastScreenMessage(
            Acore::StringFormat("[胜者为王]：[{}]击杀[{}]，挑战成功！",
                                killerName, summon->GetCreatureTemplate()->Name));
        _summons.Despawn(summon);

        // 旧 :218 —— 在击杀处召唤 350005(旧核心坐标是写死的字面量, 逐字保留)。
        me->SummonGameObject(350005, -13216.9, 232.457, 190.98, 1.29123, 0, 0, 0, 0, 0);

        _stage++;

        if (_stage > 10)
            _active = false;
    }

private:
    // 旧 `SummonList Summons; uint32 stage; bool active;`(旧 :183-185)
    // 私有化 + `_` 前缀 + 补初值(纯改名/收紧, 无行为差异; 构造函数里也会赋值)。
    SummonList _summons;
    uint32 _stage{1};
    bool _active{true};
};

// 旧 `StageTrigger`(旧 `Event.cpp:170-231`)
// ★ 脚本名 "StageTrigger" 逐字保留(线上 `creature_template.ScriptName`)。
class ZhInstanceStageTrigger_CreatureScript : public CreatureScript
{
public:
    ZhInstanceStageTrigger_CreatureScript() : CreatureScript("StageTrigger") { }

    CreatureAI* GetAI(Creature* creature) const override
    {
        return new StageTriggerAI(creature);
    }
};

// --------------------------------------------------------------------------------------------------
// 旧 `HitSpellClone::HitSpellCloneAI`(旧 `Event.cpp:244-434`)
//
// 机制: 这个 NPC 会"学会"打它的法术(`SpellHit` 收集), 然后每 2 秒随机放一个冷却好了的;
//       同时按航点路径巡逻(`MoveSpline`), 施法时停下(`StopOnCasting`)。
// --------------------------------------------------------------------------------------------------
class HitSpellCloneAI : public ScriptedAI
{
public:
    explicit HitSpellCloneAI(Creature* creature) : ScriptedAI(creature), _summons(me)
    {
        _moveTimer = 0;
        _spellTimer = 0;
        _moveInterval = 20 * IN_MILLISECONDS;   // ⚠️ 20 毫秒, 见文件头 [核对过但判定"不修"] (a)
    }

    // 旧 `HitSpellCloneAI::Reset()`(旧 :260-273)
    // ⚠️ `_spellMap` **不**在这里清空 —— 旧核心如此 ⇒ "学到的法术"跨刷新保留。逐字保留。
    void Reset() override
    {
        if (MAX_MOUNT_SPELLS > 1)
        {
            for (size_t i = 0; i < MAX_MOUNT_SPELLS; i++)
                me->RemoveAura(MountSpells[i]);

            me->AddAura(MountSpells[urand(0, MAX_MOUNT_SPELLS - 1)], me);
        }

        _spellVec.clear();
        MoveSpline(_moveInterval);
        _summons.DespawnAll();
    }

    // 旧 `HitSpellCloneAI::SpellHit(Unit*, const SpellInfo*)`(旧 :275-290)
    // 语义: 被打到的法术先记进 `_spellMap`(冷却表), 若是第一次见则再进 `_spellVec`(候选表)。
    void SpellHit(Unit* caster, SpellInfo const* spell) override
    {
        if (!caster)
            return;

        std::unordered_map<uint32, int32>::iterator iter = _spellMap.find(spell->Id);

        if (iter != _spellMap.end())
            return;

        _spellMap.insert(std::make_pair(spell->Id, 0));

        if (std::find(_spellVec.begin(), _spellVec.end(), spell) != _spellVec.end())
            return;

        _spellVec.push_back(spell);
    }

    // 旧 `HitSpellCloneAI::SpellCooldown()`(旧 :292-297)
    void SpellCooldown()
    {
        for (std::unordered_map<uint32, int32>::iterator iter = _spellMap.begin(); iter != _spellMap.end(); iter++)
            if (iter->second > 0)
                iter->second--;
    }

    // 旧 `HitSpellCloneAI::CastSpell(uint32)`(旧 :299-327)
    // ⚠️ 本函数名与 `Unit::CastSpell` 同名(旧核心如此) ⇒ 在本类内会遮蔽基类的 `CastSpell`
    //    重载。本类内部只用 `DoCast(...)`(来自 `UnitAI`), 不调用 `CastSpell` ⇒ 无影响。
    void CastSpell(uint32 diff)
    {
        _spellTimer += diff;

        if (_spellTimer > 2 * IN_MILLISECONDS)
        {
            _spellTimer = 0;

            // 旧核心这里叫 `SpellVec`(遮蔽同名成员) ⇒ 改名 `readySpells`, 见文件头 (b)。
            std::vector<uint32> readySpells;

            for (std::unordered_map<uint32, int32>::iterator iter = _spellMap.begin(); iter != _spellMap.end(); iter++)
                if (iter->second <= 0)
                    readySpells.push_back(iter->first);

            if (readySpells.empty())
                return;

            uint32 spellId = readySpells[urand(0, readySpells.size() - 1)];

            DoCast(spellId);

            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);

            std::unordered_map<uint32, int32>::iterator iter = _spellMap.find(spellId);

            if (iter != _spellMap.end())
                iter->second = spellInfo->GetRecoveryTime();
        }
    }

    // 旧 `HitSpellCloneAI::MoveSpline(uint32)`(旧 :329-384)
    //
    // 语义: 从当前坐标出发, 在航点表里找**最近的节点**, 然后"最近节点 → 末尾" + "从头 → 末尾"
    //       拼成一条闭合回路, 交给 `MoveSplinePath`。
    //
    // ★ 新核心的两处 API 改写(见文件头差异表):
    //   ① `WaypointPath` 的节点容器是 `Nodes`(`std::vector<WaypointNode>`), 没有 `size()`/`at()`
    //      ⇒ `i_path->size()` → `i_path->Nodes.size()`, `i_path->at(i)` → `i_path->Nodes[i]`;
    //   ② `WaypointNode` 的字段是**大写** `X` / `Y` / `Z`(旧核心是 `WaypointData*` + 小写)。
    //
    // ★ 已修复的旧核心缺陷 (2): 循环变量由 `uint8` 改 `size_t`(节点数 > 255 时旧写法死循环)。
    void MoveSpline(uint32 diff)
    {
        if (me->IsInCombat())
            return;

        _moveTimer += diff;

        if (_moveTimer >= _moveInterval)
        {
            _moveTimer = 0;

            if (WaypointPath const* i_path = sWaypointMgr->GetPath(me->GetWaypointPath()))
            {
                me->StopMoving();

                float x = me->GetPositionX();
                float y = me->GetPositionY();
                float z = me->GetPositionZ();

                Movement::PointsArray pathPoints;
                pathPoints.push_back(G3D::Vector3(x, y, z));

                size_t _i = 0;
                float _dist = 100000.0f;

                for (size_t i = 0; i < i_path->Nodes.size(); ++i)
                {
                    WaypointNode const& node = i_path->Nodes[i];

                    float dist = std::sqrt((node.X - x) * (node.X - x) +
                                           (node.Y - y) * (node.Y - y) +
                                           (node.Z - z) * (node.Z - z));

                    if (dist < _dist)
                    {
                        _dist = dist;
                        _i = i;
                    }
                }

                for (size_t i = _i; i < i_path->Nodes.size(); ++i)
                    pathPoints.push_back(G3D::Vector3(i_path->Nodes[i].X, i_path->Nodes[i].Y, i_path->Nodes[i].Z));

                for (size_t i = 0; i < i_path->Nodes.size(); ++i)
                    pathPoints.push_back(G3D::Vector3(i_path->Nodes[i].X, i_path->Nodes[i].Y, i_path->Nodes[i].Z));

                me->GetMotionMaster()->MoveSplinePath(&pathPoints);
            }
        }
    }

    // 旧 `HitSpellCloneAI::StopOnCasting()`(旧 :386-394)
    bool StopOnCasting()
    {
        if (me->HasUnitState(UNIT_STATE_CASTING))
        {
            me->StopMoving();
            return true;
        }

        return false;
    }

    // 旧 `HitSpellCloneAI::UpdateAI(uint32)`(旧 :396-406)
    void UpdateAI(uint32 diff) override
    {
        SpellCooldown();
        MoveSpline(diff);

        if (!UpdateVictim() || StopOnCasting())
            return;

        CastSpell(diff);
        DoMeleeAttackIfReady();
    }

    // 旧 `HitSpellCloneAI::AttackStart(Unit*)`(旧 :408-412)
    // 语义: 先按"远程施法者"保持 10 码距离, 再走普通 `AttackStart`(后者会覆盖移动生成器
    // ⇒ 净效果是"以 10 码为界进退")。两句的顺序不能换。
    void AttackStart(Unit* who) override
    {
        ScriptedAI::AttackStartCaster(who, 10.0f);
        ScriptedAI::AttackStart(who);
    }

    // 旧 `HitSpellCloneAI::MoveInLineOfSight(Unit*)`(旧 :419-423)
    // ⚠️ **不调用**基类(旧核心也没调) —— 这里用"敌对 + 10 码内 + 不在战斗"自建索敌。
    void MoveInLineOfSight(Unit* who) override
    {
        if (who->IsHostileTo(me) && who->GetDistance(me) < 10.0f && !me->IsInCombat())
            AttackStart(who);
    }

    // 旧 `HitSpellCloneAI::JustSummoned(Creature*)`(旧 :425-428)
    void JustSummoned(Creature* summon) override
    {
        _summons.Summon(summon);
    }

    // 旧 `HitSpellCloneAI::SummonedCreatureDies(Creature*, Unit*)`(旧 :430-433)
    // ⚠️ 旧核心这里是**空实现**。保留空 override(而不是删掉)是为了让"旧核心此处为空"
    //    这件事一眼可见 —— 否则读者会以为漏迁了。
    //
    // ⚠️ 旧核心还有一个 `void EnterCombat(Unit* victim) {}` 的**空 override**,
    //    本模块**不迁移**: 新核心把 `CreatureAI::EnterCombat` 改名为 `JustEngagedWith`
    //    (CreatureAI.h:136) ⇒ 没有同名虚函数, 写上 `override` 会编译失败, 不写 `override`
    //    则是一个**永不执行**的普通成员函数(纯死代码)。
    void SummonedCreatureDies(Creature* /*summon*/, Unit* /*killer*/) override { }

private:
    // 旧 `SummonList Summons; uint32 MoveTimer/SpellTimer/MoveInterval;
    //      std::unordered_map<uint32,int32> SpellMap; std::vector<const SpellInfo*> SpellVec;`
    // (旧 :253-258)。私有化 + `_` 前缀(纯改名), 并补上初值。
    SummonList _summons;
    uint32 _moveTimer{0};
    uint32 _spellTimer{0};
    uint32 _moveInterval{0};
    std::unordered_map<uint32, int32> _spellMap;
    std::vector<SpellInfo const*> _spellVec;
};

// 旧 `HitSpellClone`(旧 `Event.cpp:239-440`)
// ★ 脚本名 "HitSpellClone" 逐字保留(线上 `creature_template.ScriptName`)。
class ZhInstanceHitSpellClone_CreatureScript : public CreatureScript
{
public:
    ZhInstanceHitSpellClone_CreatureScript() : CreatureScript("HitSpellClone") { }

    CreatureAI* GetAI(Creature* creature) const override
    {
        return new HitSpellCloneAI(creature);
    }
};

void AddSC_zh_instance_customevent()
{
    new ZhInstanceCustomEvent_GameEventScript();
    new ZhInstanceCustomEvent_MapScript();
    new ZhInstanceCustomEvent_UnitScript();
    new ZhInstanceCustomEvent_PlayerScript();

    // 序位 47b-3: 旧 `AddSC_CustomEventScript()`(旧 Event.cpp:442-447)注册的另外两个
    // CreatureScript。⚠️ 脚本名 "StageTrigger" / "HitSpellClone" **逐字保留**
    // (线上 `creature_template.ScriptName`), 详见本节文件头。
    new ZhInstanceStageTrigger_CreatureScript();
    new ZhInstanceHitSpellClone_CreatureScript();

    // 旧 MainFunc.cpp 里硬编码的三处 case(MF_SHOW_ACTIVE_EVENTS 开活动列表 /
    // SENDER_CUSTOM_EVENT_ACTIVE=9008 报名 / SENDER_CUSTOM_EVENT_DEACTIVE=9009 刷新列表)。
    sEvent->RegisterToMainFunc();
}
