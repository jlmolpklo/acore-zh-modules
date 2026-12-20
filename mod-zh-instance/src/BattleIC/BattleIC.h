// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-2 BattleIC(吃鸡战场) —— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/BattleIC/BattleIC.h(63 行)
//             + BattleIC.cpp(569 行), 实测活行 55 + 383 = 438。
//
// ★★ 本组件在线上是"关闭态" —— 这是**旧核心自身**的事实, 不是迁移简化:
//   `BGIC_EVENT_ID` 旧值 = 0(`Event.h:22`, 编译期常量), 由此推出四层不可达:
//     ① `Event::Start()` 里 `if (eventId < 100) return;`(:1083) 早于 `sBGIC->InitParams(...)`(:1089)
//        ⇒ `BGIC::InitParams()` 永远拿不到 eventId == 0 ⇒ 其首行 `if (eventId != BGIC_EVENT_ID) return;`
//        恒真 ⇒ **`_Map` 永远是 nullptr**, `_PosionNpcPosVec` / `_DieLootItemMap` / 两条飞艇
//        也永远不被初始化;
//     ② `BGIC::Valid()` 的第二个条件就是 `!_Map` ⇒ **恒 false**;
//     ③ `Event::AcceptInvitation()` 的 BGIC 分支(:883)排在 `IsActiveEvent(0)`(:858) 之后 ⇒ 不可达;
//     ④ `Event::Stop()` 的 BGIC 分支(:1187)排在 `Valid()`(:1184) 之后, 而 `Valid()` 成立要求
//        `_EventId != 0`、分支成立又要求 `_EventId == 0` ⇒ 自相矛盾 ⇒ 不可达。
//   ⇒ 线上**唯一**可观测的行为是: 在 628 号地图(Isle of Conquest)上、未处于战场的玩家
//     PVP 死亡 / 被生物杀死时, 在尸体位置生成一个 entry=2849 的箱子(其余全部空转)。
//   本组件逐字迁移, 并把这个"关闭态"结论写进 features.txt 的 [已知差异]。
//
// ★ 旧核心 9 个侵入面 → 本模块落点(逐条):
//   [接缝, 47a 已留标记, 47b-2 填] Event.cpp:1089 `sBGIC->InitParams(eventId, _Map)` → CustomEvent::Start()
//   [接缝] Event.cpp:1189 `sBGIC->Stop()`                                      → CustomEvent::Stop()
//   [接缝] Event.cpp:1468 `sBGIC->UpdateSpawn(diff)`                           → CustomEvent::Update()
//   [接缝] Event.cpp:1483 `if (_EventId == BGIC_EVENT_ID) return;`             → CustomEvent::Update()
//   [接缝] Event.cpp:885  `sBGIC->AddPlayer(player)`                           → CustomEvent::AcceptInvitation()
//   [不可表达] Unit.cpp:14387 `if (sBGIC->Valid(this)) return;`(`Unit::SetHealth` 首行)
//   [不可表达] Unit.cpp:16558 `if (sBGIC->Valid(killer) || sBGIC->Valid(victim)) return;`(`Unit::Kill` 首行)
//   [不可表达] Spell.cpp:6526 `if (sBGIC->IsAllowed(m_caster, m_spellInfo->Id)) return SPELL_CAST_OK;`
//   [不可表达] 旧 `GameObject::LootExtraItems`(`GameObject.h:795` 声明 / `LootMgr.cpp:480` 消费 /
//              `Player.cpp:9853` 搬运) —— 理由见 .cpp 的"额外掉落"节
//
//   ⚠️ 前两条"不可表达"在本组件关闭态下**本就恒不生效**(`Valid()` 恒 false) ⇒ 影响面为零;
//      第三条是**双重**死代码: `Valid()` 恒 false, 且 `IsAllowed()` 函数体直接 `return false`
//      (旧注释"以下技能允许平静状态下使用"下面没有实现)。
//   ⇒ 三条"不可表达"合并成一句结论: **新核心没有"禁止改血量 / 禁止死亡 / 允许施法"的钩子,
//      但旧核心这三处侵入在线上都是空操作, 因此不迁移不改变任何可达行为。**
// ==================================================================================================

#ifndef MODZH_INSTANCE_BATTLEIC_H__
#define MODZH_INSTANCE_BATTLEIC_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"
#include "SharedDefines.h"

class Creature;
class Loot;
class Map;
class MotionTransport;
class Player;
class Unit;

// --------------------------------------------------------------------------------------------------
// 旧 `BattleIC.h:1-12` 的常量与枚举(逐字保留)
// --------------------------------------------------------------------------------------------------
#define BGIC_HEALTH_MAX 100

enum BGICNpcs
{
    BGIC_NPC_POSION = 37690,
};

enum BGICGobs
{
    BGIC_GOB_CHEST      = 1,        // 旧核心全库无使用点(留档)
    BGIC_GOB_KILL_CHEST = 2849,
};

// 旧 `BattleIC.h:14-18`
struct BGICPlayerScore
{
    uint32 kills{0};
    uint32 killeds{0};
};

// 旧 `BGIC_EVENT_ID` / `BGIC_EVENT_MAP` / `BGIC_SSS_REWARD_ID` / `BGIC_REWARD_ID` /
// `BGIC_DISPLAY_MAX` / `BGIC_STOP_KILLS` 六个常量已由 47a 落在 `../CustomEvent/CustomEvent.h`
// (逐字取自旧 `Event.h:22-27`), 本组件**复用**那份定义, 不重复定义 —— 见 .cpp 的 include。

class BGIC
{
public:
    static BGIC* instance()
    {
        static BGIC instance;
        return &instance;
    }

public:
    // ---- 由 CustomEvent 的 5 个接缝驱动(见文件头) ----
    void InitParams(uint32 eventId, Map* map);
    void Stop();
    void UpdateSpawn(uint32 diff);
    void AddPlayer(Player* pl);

    // ---- 由 PlayerScript 钩子驱动 ----
    void OnPVPKill(Player* killer, Player* victim);
    void OnCreatureKill(Creature* creature, Player* victim);
    void RemovePlayer(Player* pl);
    void CheckStop();

    // ---- 内部动作(旧同名) ----
    void Reset();
    void InitPlayer(Player* pl);
    void ResetPlayer(Player* pl);
    void TeleToShip(Player* pl);
    void SendScreenMessage(std::string text);
    void SetHealth(Player* attacker, Player* victim, int32 val);

    // 旧 `BGIC::InWar()`: "在 628 地图上且没有战场" —— 注意它**不**看 `_Map`、也**不**看 `Valid()`,
    // 所以它是本组件里**唯一**在关闭态下仍可能返回 true 的判定(见 .cpp 的"关闭态"说明)。
    bool InWar(Player* pl);

    // ⚠️ 下面两个函数在本模块内**没有调用点**: 旧核心的三个调用点全在核心文件里
    //    (`Unit::SetHealth` / `Unit::Kill` / `Spell::CheckCast`), 新架构不可表达(见文件头)。
    //    保留它们只为逐字对照与将来复核, 且它们在本组件关闭态下恒返回 false。
    bool Valid(Unit* caster);
    bool IsAllowed(Unit* caster, uint32 spellId);

private:
    BGIC() = default;
    ~BGIC() = default;
    BGIC(BGIC const&) = delete;
    BGIC& operator=(BGIC const&) = delete;

    std::vector<uint32>     _PosionNpcPosVec;
    std::vector<ObjectGuid> _PoisonNpcGUIDVec;
    std::vector<uint32>     _ChestGobPosVec;        // 旧核心只 clear、从不写入(留档)
    std::unordered_map<uint32, float> _DieLootItemMap;
    uint32                  _SpawnUpdateTimer{0};
    uint32                  _Timer{0};

    MotionTransport*        gunshipAlliance{nullptr};
    MotionTransport*        gunshipHorde{nullptr};
    Map*                    _Map{nullptr};

    // 旧 `std::unordered_map<uint64, BGICPlayerScore> _PlayersMap`(键 = 完整 GUID) ⇒
    // 本项目统一改成**低 GUID(uint32)** + `ObjectAccessor::FindPlayerByLowGUID` 解析,
    // 与 47a 的 `_playerData`、以及 mod-zh-chars 的既有写法一致(见 CustomEvent.cpp:954 的说明)。
    std::unordered_map<uint32, BGICPlayerScore> _PlayersMap;

    Creature*               _TeleportTrigger{nullptr};  // 旧核心声明但全库无使用点(留档)

    // 旧核心无锁(单线程假设)。新核心的钩子来自**不同线程**:
    //   `AllMapScript::OnMapUpdate`(逐图 worker 线程, 经 CustomEvent::Update → UpdateSpawn)、
    //   `PLAYERHOOK_ON_PVP_KILL` / `ON_PLAYER_KILLED_BY_CREATURE`(战斗线程)、
    //   gossip 的 AcceptInvitation(世界会话线程)、`ON_BEFORE_SEND_LOOT`(世界会话线程)。
    // 而本类的方法互相调用(`OnPVPKill` → `TeleToShip` / `SendScreenMessage`;
    // `AddPlayer` → `SetHealth` → `OnPVPKill` → `CheckStop` → `Stop` → `Reset`) ⇒ 用 recursive_mutex,
    // 与 47a 的 `CustomEvent::_stateMutex` 同款、同理由。
    mutable std::recursive_mutex _stateMutex;
};

#define sBGIC BGIC::instance()

#endif // MODZH_INSTANCE_BATTLEIC_H__
