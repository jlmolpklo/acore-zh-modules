#include "CustomEvent.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Battleground.h"
#include "Chat.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "CreatureData.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GameEventMgr.h"
#include "GameObject.h"
#include "GameObjectData.h"
#include "Group.h"
#include "GroupMgr.h"
#include "GossipDef.h"
#include "Log.h"
#include "MainFunc.h"
#include "Map.h"
#include "MapMgr.h"
#include "Object.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Position.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "Scripts.h"
#include "Switch.h"
#include "Unit.h"
#include "Util.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"
#include "WorldState.h"

// 序位 47b 的子组件(同模块内的兄弟组件)。只在本文件的两个接缝处被调用:
//   `AcceptInvitation()` 的 `UKBG_EVENT_ID` / `BGIC_EVENT_ID` 分支;
//   `Start()` 里的 `sBGIC->InitParams(eventId, _Map)`。
// ⚠️ 这是"模块内组件 → 模块内组件"的调用(与 BattleIC.cpp include CustomEvent.h 同一性质),
//    不是被禁止的"领域 → 领域"跨模块调用。
#include "../BattleIC/BattleIC.h"
#include "../UnknownBG/UnknownBG.h"

// 序位 47b-3 的 ArenaDuel(擂台赛)。本文件对它只有**两处接缝**(旧核心同样如此):
//   `AcceptInvitation()` 的 `ARENA_DUEL_SIGNUP_EVENT_ID(100)` 报名分支;
//   `Start()` 里的 `ARENA_DUEL_START_EVENT_ID(101)` 开始分支。
// ⚠️ 只用到 `IsSignupOpen()` / `IsSignedUp()` / `SignupIfAbsent()` / `SetState()` 四个公开口
//    —— **不**直接触碰 `_signupMap`(旧核心正是通过文件级全局表绕过封装, 那是跨线程 UB 的根源,
//    见 ArenaDuel.h 文件头)。
#include "../ArenaDuel/ArenaDuel.h"

// ==================================================================================================
// mod-zh-instance / B5 · 序位 47 CustomEvent(活动框架) —— 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/Event.cpp(2195 行)。
// 本文件与旧实现逐函数对应。差异只有下面四类, 每处都在代码里就地注明:
//
//   (1) 旧 `Player::_EventData` 及其 6 个方法 → 本模块的 `_playerData` 一张表(见下 "字段搬迁")。
//   (2) 旧全局 `PosMap`(`_模板_坐标` 的内存副本)  → `sCustomScript->GetCoord()`
//       (B1 mod-zh-framework 序位 12 已统一装载同一张表, **不再重复装载**)。
//   (3) 旧 `sWorld->setWorldState/getWorldState/SendServerMessage` 与
//       `sWorld->SendScreenMessage`  → `sWorldState->...` / `sWorldSessionMgr->...`
//       (返回类型与参数类型按新签名显式转换, 见各处注释)。
//   (4) 配置表只读**中文分支**: 旧核心的 `sWorld->getBoolConfig(CONFIG_ZHCN_DB) ? 中文 : 英文`
//       双分支在新架构一律取中文表名(线上库真实表名), 与本模块序位 42/43/44/45/46 同款。
//
// --------------------------------------------------------------------------------------------------
// 字段搬迁: `Player::_EventData` → `_playerData`
// --------------------------------------------------------------------------------------------------
//   旧核心在 `Player.h:1411-1429` 挂了一个 `EventDataTemplate _EventData` 与 6 个方法。
//   新核心禁止改核心结构 ⇒ 本模块用 `std::unordered_map<uint32 /*guidLow*/, EventDataTemplate>`
//   自管, 对外接口逐一对位:
//       player->InEvent()                 -> sEvent->InEvent(player)
//       player->GetEventFaction()         -> sEvent->GetEventFaction(player)
//       player->GetEventData()            -> sEvent->GetEventData(player)
//       player->InitEventData(...)        -> sEvent->InitEventData(player, ...)
//       player->EventRest()               -> sEvent->EventRest(player)
//       player->UpdateEventDamage(t,d)    -> sEvent->UpdateEventDamage(player, t, d)   (其余三个同)
//       player->UpdateKillInfo(...)       -> sEvent->UpdateKillInfo(player, ...)
//
//   ★ **语义等价性证明**(为什么"表里没有这个玩家"和"旧核心里 _EventData 全 0"等价):
//     旧 `Player::_EventData` 是随 Player 对象构造的(`Player.cpp:816 InitEventData(0,0,"")`),
//     所以"非活动玩家"在旧核心里是"有一份全 0 的记录"; 而全 0 记录的唯一可观测后果是:
//        - `InEvent()` = (FactionId != 0) = false  ← 我们直接判"表里没有" = false, 一致;
//        - `GetEventFaction()`/`GetEventData()` 的读取点**全部**被 `InEvent()` 挡在前面
//          (RewAndRest / UpdateActive / UpdatePhase / UpdateWorldState / Process /
//           UpdateRevive / UpdateSafe / SendScreenMessage 无一例外),
//        - `UpdateEventDamage/Heal/Kills/Killeds` 是**累加**型写入, 而 `InitEventData`
//          在入活动时把它清零 ⇒ 活动开始前累加的值永远读不到。
//     ⇒ 本模块的"懒创建 + 缺席即 false"与旧行为**在全部可观测路径上一致**。
//     (对应地: UpdateEventDamage 等四个累加函数在"表里没有该玩家"时直接 return, 见其实现。)
//
//   ★ `InitEventData` 里那句 `setFaction(FactionId)` → 新核心的 `Player::SetFaction()`(首字母大写)。
//   ★ `EventRest` 里那句 `setFactionForRace(getRace())` → 新核心**没有** `setFactionForRace`,
//     等价的"恢复角色本族阵营"接口是 `Unit::RestoreFaction()`(Unit.h:855)。
//
// --------------------------------------------------------------------------------------------------
// 线程安全: 为什么用 `std::recursive_mutex`
// --------------------------------------------------------------------------------------------------
//   旧核心是单线程假设(整个 `Event` 无锁)。新核心 `MapUpdater` 会并行跑多个 `Map::Update`,
//   而 `AllMapScript::OnMapUpdate` 就在其中 ⇒ `CustomEvent::Update` 可能与玩家线程的
//   `AcceptInvitation` / 击杀钩子并发。本类的可变表(尤其 `_playerData` / `_PlayersMap` /
//   `_SpawnVec` / `_AltVec`)必须自保。
//   用 recursive(而非普通) mutex 的原因: 本类的方法**互相调用**且都在同一线程内 ——
//   `UpdateWorldState(Object*)` 调 `UpdateWorldState(ID, value)`、`UpdatePhase` 调 `Tele`,
//   `RewAndRest` 调 `GetEventData`/`CanRew`/`Tele`/`Reset`,`EventRest` 调 `InEvent`。
//   这些内部调用若用普通 mutex 就会自死锁。
//   锁的粒度只保证"单次外部调用内部看到的表自洽", **不**试图把跨调用的事务串起来
//   —— 这与旧核心"无锁但单线程串行"的观感一致, 且不会引入旧核心没有的语义。
//
// --------------------------------------------------------------------------------------------------
// 本序位(47a)的**已知中间态**: 子组件尚未落地
// --------------------------------------------------------------------------------------------------
//   旧 `AddSC_CustomEventScript()` 注册了 3 个脚本(EventPlayerScript / StageTrigger /
//   HitSpellClone), 另有 6 个独立子组件(ArenaDuel / BattleIC / UnknownBG / FixedTimeBG /
//   SACity / GurubashiChest)。本次落地 47a 只包含**活动框架**本身
//   (= EventPlayerScript 的全部钩子 + MainFunc 两条路由 + 全部 Config 表),
//   剩余子组件作为 序位 47b 跟进。因此下面三处**暂时**与旧核心不同, 均已就地标 `[47b 待接]`:
//     1) `Start()`   缺 `sBGIC->InitParams(eventId, _Map)`(旧 Event.cpp:1089);
//     2) `AcceptInvitation()` 缺 `ARENA_DUEL_SIGNUP_EVENT_ID` / `UKBG_EVENT_ID` /
//        `BGIC_EVENT_ID` 三个分支(旧 Event.cpp:864-887);
//     3) `AddSC_zh_instance_customevent()` 缺 StageTrigger / HitSpellClone 两个 CreatureScript。
//   ⚠️ 其中 `UKBG_EVENT_ID` / `BGIC_EVENT_ID` 旧值都是 **0**, 且三个分支都排在
//      `if (!sGameEventMgr->IsActiveEvent(eventId)) return true;` 之后 ⇒ 永远不可达,
//      缺失它们**不改变任何可达行为**; 真正有影响的是 `ARENA_DUEL_SIGNUP_EVENT_ID(=100)`。
//
// --------------------------------------------------------------------------------------------------
// 本序位的**不可表达项**(已在 features.txt / MIGRATION_PROGRESS.md §9.7 列照)
// --------------------------------------------------------------------------------------------------
//   A. `Event::SendAreaSpiritHealerQueryOpcode(Player*)` —— 旧核心在
//      `WorldSession::HandleAreaSpiritHealerQueryOpcode`(旧 MiscHandler.cpp:1956)里直调。
//      新核心该处理器(`MiscHandler.cpp` 的 HandleAreaSpiritHealerQueryOpcode)是自洽实现,
//      **没有**任何脚本钩子可插 ⇒ 本序位无法表达。
//      后果: 活动墓地灵魂医者的"复活倒计时"提示(`SMSG_AREA_SPIRIT_HEALER_TIME`)不再由
//      活动框架接管, 而走核心自带的逻辑。复活本身不依赖它(`UpdateRevive` 仍按 30s 复活),
//      ⇒ 玩家体验差异仅限于"读秒数字来源"。已登记为回退项, 待新核心提供钩子后补。
//   B. `Event::IsFixedTimeBgActive(BattlegroundTypeId)` —— 旧核心在
//      `WorldSession::HandleBattlemasterJoinOpcode`(旧 BattleGroundHandler.cpp:211)里直调,
//      新核心同一处理器没有钩子 ⇒ 无法表达。该项的**数据源**是 FixedTimeBG(序位 47b),
//      ⇒ 与 47b 一并结案。
//   C. `Event::GobUnk1Check(Unit*, GameObject*)` —— 旧核心在 `GameObject::CastSpell(Unit*, uint32)`
//      (旧 GameObject.cpp:1862)里直调。新核心 `GameObject::CastSpell` 没有钩子 ⇒ 无法表达。
//      注意该项依赖旧核心自定义字段 `GameObjectTemplate::unk1`(字符串列), 新核心无此列
//      ⇒ 即便有钩子也需另行补数据列, 属"跨版本数据迁移", 不在本序位范围。
//   D. 事件类型 = 战场类(`C_ET_WS/AB/EY/SA/AV/IC`)的**报名入口** —— 旧核心走
//      `WorldSession::FixedBGJoin()`(旧自定义方法, 实现见旧 BattleGroundHandler.cpp:37),
//      新核心**没有**该方法, 战场排队入口也无钩子 ⇒ 无法表达。
//      见 `AcceptInvitation()` 里 `C_ET_WS..C_ET_IC` 分支的说明。
//   E. 旧 `Player.cpp:3590-3591` 的 `if (InEvent()) setFaction(GetEventFaction());`
//      (GM 关闭时把玩家的阵营刷回活动阵营) —— 所在函数在新核心无钩子 ⇒ 无法表达。
//      影响面: 仅"活动期间开/关 GM 标志"这一条边缘路径, 且下次 `InitEventData`/`EventRest`
//      会重新对齐阵营。
//   F. 旧 `GroupHandler.cpp:337/486/509` 与 `LFGScripts.cpp:122` 里的 4 处 `player->InEvent()`
//      短路(活动期间禁止被踢出队伍 / 禁止改分配方式 / 退队时 EventRest / LFG 不销毁队伍)——
//      新核心这四个位置没有布尔否决钩子 ⇒ 无法表达。
//      影响面: 活动参与者可以主动退队/改分配方式。旧核心本来也只是"挡一下",
//      退队后 `UpdateRevive`/`SendScreenMessage` 仍按 `_PlayersMap` 工作 ⇒ 不会崩,
//      但玩家可借退队规避活动内的组队约束。已登记为回退项。
//   G. `Subgroup()` 的 `C_ET_FACTION`(自定义阵营)分支: 旧读 `Player::faction`(旧自定义字段,
//      属"自定义阵营"模块 = B7 序位 61)。新架构的中立取值口是 framework 的
//      `sReq->GetFaction(player)`(见 Requirement.h:105); 该模块未落地时它返回 0
//      ⇒ `Subgroup` 返回 0 ⇒ `Join` 报"加入失败！无法重新加入！"
//      —— 即 **C_ET_FACTION 类型的事件在 B7 之前不可用**, 与"该模块未迁移"同义。
// ==================================================================================================

namespace
{
    // ----------------------------------------------------------------------------------------------
    // 旧核心把 `GetMapIdByZone` 加在 `DBCStores.h/.cpp` 上(旧 DBCStores.cpp:684), 新核心没有。
    // 逐字复刻原实现: 在 AreaTable 里找 "zone == 0(顶层区域) 且 ID == zoneId" 的那一行,
    // 返回它所属的 mapid; 找不到返回 -1。
    //
    // ⚠️ mod-zh-combat 的 ZoneAura(序位 21)也复刻了同一份(其 ZoneAura.cpp:32)。
    //    两处**故意各自保留一份副本**, 而不是提到 base 做共享工具 —— 理由: 这个函数是
    //    "旧核心全局工具函数的等价物", 不是"跨模块业务接缝"; 提共享会把 ZoneAura 与
    //    CustomEvent 绑成一个编译单元, 违反"领域模块互不依赖"。两侧实现逐字一致,
    //    features.txt 里相互指向。
    // ----------------------------------------------------------------------------------------------
    int32 GetMapIdByZone(uint32 zoneId)
    {
        if (zoneId == 0)
            return -1;

        uint32 const numRows = sAreaTableStore.GetNumRows();

        for (uint32 id = 0; id < numRows; ++id)
        {
            AreaTableEntry const* info = sAreaTableStore.LookupEntry(id);

            if (info && info->zone == 0 && info->ID == zoneId)
                return int32(info->mapid);
        }

        return -1;
    }

    // 旧 Event.cpp:1328-1341 的排序小工具(SortMapByValue / DoSort), 逐字保留。
    typedef std::pair<std::string, uint32> PAIR;

    int DoSort(const std::pair<std::string, uint32>& x, const std::pair<std::string, uint32>& y)
    {
        return x.second > y.second;
    }

    void SortMapByValue(std::unordered_map<std::string, uint32>& tMap,
                        std::vector<std::pair<std::string, uint32>>& tVector)
    {
        for (std::unordered_map<std::string, uint32>::iterator curr = tMap.begin(); curr != tMap.end(); curr++)
            tVector.push_back(std::make_pair(curr->first, curr->second));

        std::sort(tVector.begin(), tVector.end(), DoSort);
    }

    uint32 LowGuidOf(Player* player)
    {
        return player ? uint32(player->GetGUID().GetCounter()) : 0;
    }

    uint32 LowGuidOf(Object* obj)
    {
        return obj ? uint32(obj->GetGUID().GetCounter()) : 0;
    }
}

// ==================================================================================================
// 旧 `Player::UpdateEventDamage|Heal|Kills|Killeds`(旧 Event.cpp:28-60) → 本模块方法
// --------------------------------------------------------------------------------------------------
// 四处判据**逐字保留**, 包括 `IsCivilian()`(打平民不计伤害)这条容易被抄漏的分支。
// 表里没有该玩家 ⇒ 直接 return(等价性证明见文件头"字段搬迁")。
// ==================================================================================================

void CustomEvent::UpdateEventDamage(Player* player, Unit* target, float damage)
{
    if (!player)
        return;

    if (!target || target->GetGUID() == player->GetGUID() ||
        (target->GetTypeId() == TYPEID_UNIT && target->ToCreature()->IsCivilian()))
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _playerData.find(LowGuidOf(player));

    if (itr != _playerData.end())
        itr->second.Damage += damage;
}

void CustomEvent::UpdateEventHeal(Player* player, Unit* target, float heal)
{
    if (!player)
        return;

    if (!target || target->GetTypeId() != TYPEID_PLAYER || target->GetGUID() == player->GetGUID())
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _playerData.find(LowGuidOf(player));

    if (itr != _playerData.end())
        itr->second.Heal += heal;
}

void CustomEvent::UpdateEventKills(Player* player, Unit* target)
{
    if (!player)
        return;

    if (!target || target->GetGUID() == player->GetGUID())
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _playerData.find(LowGuidOf(player));

    if (itr == _playerData.end())
        return;

    itr->second.Kills++;
    UpdateKillInfo(player, true);
}

void CustomEvent::UpdateEventKilleds(Player* player, Unit* target)
{
    if (!player)
        return;

    if (!target || target->GetGUID() == player->GetGUID())
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _playerData.find(LowGuidOf(player));

    if (itr == _playerData.end())
        return;

    itr->second.Killeds++;
    UpdateKillInfo(player, false);
}

// 旧 `Event::UpdateKillInfo(Player*, bool)`(旧 Event.h:302-312, 原来在头文件里内联)。
// 旧实现里 `_KillInfoMap` 的键是 `player->GetEventFaction()` ⇒ 这里改成显式传玩家。
void CustomEvent::UpdateKillInfo(Player* player, bool kill)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _KillInfoMap.find(GetEventFaction(player));

    if (itr != _KillInfoMap.end())
    {
        if (kill)
            itr->second.Kills++;
        else
            itr->second.Killeds++;
    }
}

// 旧 `Player::InitEventData(uint32, EventFactionId, std::string)`(旧 Event.cpp:62-74)。
void CustomEvent::InitEventData(Player* player, uint32 eventId, EventFactionId factionId,
                                std::string const& factionName)
{
    if (!player)
        return;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);

        EventDataTemplate& data = _playerData[LowGuidOf(player)];
        data.EventId     = eventId;
        data.FactionId   = factionId;
        data.FactionName = factionName;
        data.Damage      = 0.0f;
        data.Heal        = 0.0f;
        data.Kills       = 0;
        data.Killeds     = 0;
    }

    // 旧 `setFaction(FactionId)` → 新 `Unit::SetFaction(uint32)`(Unit.h:854)。
    // 注意顺序: 旧核心先写字段再改阵营; 这里保持一致(字段已写完才 SetFaction)。
    if (factionId != 0)
        player->SetFaction(factionId);
}

// 旧 `Player::EventRest()`(旧 Event.cpp:76-87)。
void CustomEvent::EventRest(Player* player)
{
    if (!player)
        return;

    if (!InEvent(player))
        return;

    {
        std::lock_guard<std::recursive_mutex> guard(_stateMutex);
        // 旧 `_EventData = { 0, "", 0, 0, 0, 0, 0 };` —— 整条清零。
        // 本模块用"删除该键"表达同一状态(FactionId 归 0 ⇒ InEvent() 变 false)。
        _playerData.erase(LowGuidOf(player));
    }

    // 旧 `setFactionForRace(getRace())` —— 新核心没有该接口, 等价物是
    // `Unit::RestoreFaction()`(把单位阵营刷回种族/队伍默认)。
    player->RestoreFaction();
    player->UpdateMaxHealth();
    player->UninviteFromGroup();

    if (player->GetGroup())
        player->RemoveFromGroup();
}

// 旧 `Event::CanRew(Player*)`(旧 Event.cpp:449-460)。
bool CustomEvent::CanRew(Player* pl)
{
    if (!pl)
        return false;

    EventDataTemplate EventData = GetEventData(pl);

    if (EventData.Damage >= _DamageForRew ||
        EventData.Heal >= _HealForRew ||
        EventData.Kills >= _KillsForRew ||
        EventData.Killeds >= _KilledForRew)
        return true;

    return false;
}

// ==================================================================================================
// 旧 `Event::Reset()`(旧 Event.cpp:487-535)
// --------------------------------------------------------------------------------------------------
// `_HealerMap` 旧值是 `uint64`, 本模块是 `ObjectGuid` ⇒ 取卫生者用 `_Map->GetCreature(ObjectGuid)`。
// 多了一层 `_Map` 非空判断(旧核心这里直接 `_Map->GetCreature`, `Reset` 只在有图时被调到;
// 但本模块的 `Reset` 也会被 `Stop()` 的战场分支调到, 那里 `_Map` 可能是空 ⇒ 必须挡)。
// ==================================================================================================
void CustomEvent::Reset()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (_Map)
        for (auto itr = _HealerMap.begin(); itr != _HealerMap.end(); itr++)
            if (Creature* healer = _Map->GetCreature(itr->second))
                healer->RemoveFromWorld();

    _HealerMap.clear();

    _EventId = 0;
    _EventName = "";
    _EventType = C_ET_NONE;
    _GroupType = C_GT_RANDOM_PLAYER;
    _RejoinType = C_RT_REDIS_GROUP;
    _NoticeText = "";
    _GossipText = "";
    _ZoneId = 0;
    _Map = nullptr;
    _Phase = 1;
    _RandomAH = urand(0, 100) > 50 ? false : true;
    _WinRewId = 0;
    _LosRewId = 0;
    _DamageForRew = 0;
    _HealForRew = 0;
    _KillsForRew = 0;
    _KilledForRew = 0;
    _GroupMap.clear();
    _FactionVec.clear();
    _PlayersMap.clear();
    _KillInfoMap.clear();
    _FactionNameMap.clear();
    _StartPosMap.clear();
    _StopPosMap.clear();
    _StopVec.clear();
    _AltVec.clear();
    _AltFactionVec.clear();
    _AltedVec.clear();
    _PhaseFactionVec.clear();
    _PhaseVec.clear();
    _UpdateSafeTimer = 0;
    _UpdateReviveTimer = 0;
    _SoulVisual = false;
    _DelayStartCall = false;
    _DelayStopCall = false;
    _UpdateDelayNotice = 0;
    _WinFaction = 0;
    _WorldStateVec.clear();
    _WorldStateFactionVec.clear();
    _SpawnVec.clear();
    _UpdateSpawnTimer = 0;
}

// ==================================================================================================
// 旧 `Event::InitParams(uint32)`(旧 Event.cpp:537-849)
// --------------------------------------------------------------------------------------------------
// 10 张 `_事件*` 表的列序与 sql/base/mod_zh_instance_world.sql 的 CREATE TABLE 逐字一致
// (apps/verify_module.py 第 [6] 项双向核对)。
// 英文表分支(`_event` / `_event_team` / ...)不迁移 —— 与序位 42-46 同款: 新架构一律读中文表。
// ==================================================================================================
void CustomEvent::InitParams(uint32 eventId)
{
    if (eventId < 100)
        return;

    QueryResult result;

    if (result = WorldDatabase.Query(
        //      0           1           2           3   4       5           6
        "SELECT `事件名称`,`弹窗提示文本`,`菜单提示文本`,`区域ID`,`事件类型`,`组队类型`,`重新加入类型`,"
        //      7           8           9                   10              11              12
        "`胜利奖励模板ID`,`失败奖励模板ID`,`获得奖励最小伤害值`,`获得奖励最小治疗值`,`获得奖励最小击杀数`,`获得奖励最小被杀数` "
        "FROM `_事件` WHERE `事件ID` = '{}'", eventId))
    {
        Reset();

        Field* fields = result->Fetch();
        _EventId = eventId;
        _EventName = fields[0].Get<std::string>();
        _NoticeText = fields[1].Get<std::string>();
        _GossipText = fields[2].Get<std::string>();

        // ⚠️ 旧核心是 `const char* type = fields[4].GetCString();` —— 指针指向 Field 内部缓冲区。
        //    新核心的 `Field` 没有 `GetCString()`, 只有模板 `Get<T>()`; 若写成
        //    `fields[4].Get<std::string>().c_str()` 会拿到**临时 std::string 的悬空指针**。
        //    所以这里必须先落到具名局部变量再取 `c_str()`。下面三处(事件类型/组队类型/
        //    重新加入类型)都是同一处理。
        std::string typeStr = fields[4].Get<std::string>();
        const char* type = typeStr.c_str();

        if (type && *type != '\0')
        {
            if (strcmp(type, "战场 - 战歌") == 0)
                _EventType = C_ET_WS;
            else if (strcmp(type, "战场 - 阿拉希") == 0)
                _EventType = C_ET_AB;
            else if (strcmp(type, "战场 - 风暴之眼") == 0)
                _EventType = C_ET_EY;
            else if (strcmp(type, "战场 - 远古海滩") == 0)
                _EventType = C_ET_SA;
            else if (strcmp(type, "战场 - 奥山") == 0)
                _EventType = C_ET_AV;
            else if (strcmp(type, "战场 - 征服之岛") == 0)
                _EventType = C_ET_IC;
            else if (strcmp(type, "仅传送") == 0)
                _EventType = C_ET_TELE;
            else if (strcmp(type, "对线") == 0)
                _EventType = C_ET_LINE;
            else if (strcmp(type, "自定义阵营") == 0)
                _EventType = C_ET_FACTION;
            else if (strcmp(type, "公会") == 0)
                _EventType = C_ET_GUILD;
            else if (strcmp(type, "单人") == 0)
                _EventType = C_ET_SINGLE;
        }

        if (_EventType < C_ET_TELE)
            return;

        _ZoneId = fields[3].Get<int32>();

        if (_ZoneId < 0)
            _Map = sMapMgr->FindMap(uint32(abs(_ZoneId)), 0);
        else
        {
            int32 map = GetMapIdByZone(uint32(_ZoneId));

            if (map >= 0)
                _Map = sMapMgr->FindMap(uint32(map), 0);
        }

        std::string groupTypeStr = fields[5].Get<std::string>();
        type = groupTypeStr.c_str();

        if (type && *type != '\0')
        {
            if (strcmp(type, "对线 - 全部阵营1") == 0)
                _GroupType = C_GT_ONE_ALL;
            else if (strcmp(type, "对线 - 联盟阵营1BL阵营2") == 0)
                _GroupType = C_GT_ONE_A;
            else if (strcmp(type, "对线 - 联盟部落随机") == 0)
                _GroupType = C_GT_RANDOM_A_H;
            else if (strcmp(type, "对线 - 玩家随机") == 0)
                _GroupType = C_GT_RANDOM_PLAYER;
        }

        std::string rejoinTypeStr = fields[6].Get<std::string>();
        type = rejoinTypeStr.c_str();

        if (type && *type != '\0')
        {
            if (strcmp(type, "重新加入 - 禁止") == 0)
                _RejoinType = C_RT_BANED;
            else if (strcmp(type, "重新加入- 之前队伍") == 0)
                _RejoinType = C_RT_KEEP_GROUP;
            else if (strcmp(type, "重新加入 - 系统分配") == 0)
                _RejoinType = C_RT_REDIS_GROUP;
        }

        _WinRewId     = fields[7].Get<uint32>();
        _LosRewId     = fields[8].Get<uint32>();
        _DamageForRew = fields[9].Get<uint32>();
        _HealForRew   = fields[10].Get<uint32>();
        _KillsForRew  = fields[11].Get<uint32>();
        _KilledForRew = fields[12].Get<uint32>();
    }
    else
        return;

    if (result = WorldDatabase.Query(
        //      0       1       2                   3
        "SELECT `队伍ID`,`队伍名称`,`事件开始传送坐标ID`,`事件结束传送坐标ID` "
        "FROM `_事件_队伍配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventFactionId faction    = fields[0].Get<uint32>();
            _FactionVec.push_back(faction);
            _FactionNameMap[faction]  = fields[1].Get<std::string>();
            _StartPosMap[faction]     = fields[2].Get<uint32>();
            _StopPosMap[faction]      = fields[3].Get<uint32>();
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
        //      0           1   2       3
        "SELECT `结束类型`,`队伍ID`,`参数`,`权重值` FROM `_事件_结束条件配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventStopTemplate Temp;

            std::string stopTypeStr = fields[0].Get<std::string>();
            const char* type = stopTypeStr.c_str();

            if (strcmp(type, "击杀生物 - guid") == 0)
                Temp.StopType = TYPEID_UNIT;
            else if (strcmp(type, "摧毁物体 - guid") == 0)
                Temp.StopType = TYPEID_GAMEOBJECT;
            else if (strcmp(type, "击杀玩家 - 数量") == 0)
                Temp.StopType = TYPEID_PLAYER;

            Temp.Faction = fields[1].Get<uint32>();
            Temp.Param   = fields[2].Get<uint32>();
            Temp.Weight  = fields[3].Get<uint32>();
            _StopVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
        //          0               1               2
        "SELECT `生物或物体GUID`,`生物或物体激活后FLAG`,`激活时提示文本`,"
        //   3=ID1 4=数量1 5=ID2 6=数量2 7=ID3 8=数量3 9=ID4 10=数量4 11=ID5 12=数量5
        "`需击杀生物或摧毁物体ID1`,`数量1`,`需击杀生物或摧毁物体ID2`,`数量2`,`需击杀生物或摧毁物体ID3`,`数量3`,"
        "`需击杀生物或摧毁物体ID4`,`数量4`,`需击杀生物或摧毁物体ID5`,`数量5` "
        "FROM `_事件_生物或物体激活条件配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventAltTemplate Temp;
            Temp.GUID       = fields[0].Get<int64>();
            Temp.AltFlag    = fields[1].Get<uint32>();
            Temp.NoticeText = fields[2].Get<std::string>();

            for (size_t i = 0; i < ALT_GUID_MAX; i++)
            {
                Temp.TargetEntry[i]     = fields[3 + i * 2].Get<int64>();
                Temp.TargetCount[i]     = fields[4 + i * 2].Get<uint32>();
                Temp.TargetKillCount[i] = 0;
            }

            _AltVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
        //      0               1       2       3
        "SELECT `生物或物体GUID`,`队伍ID`,`击杀玩家数`,`玩家被杀数` "
        "FROM `_事件_生物或物体激活条件队伍配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventAltFactionTemplate Temp;
            Temp.GUID     = fields[0].Get<int64>();
            Temp.Faction  = fields[1].Get<uint32>();
            Temp.Kills    = fields[2].Get<uint32>();
            Temp.Killeds  = fields[3].Get<uint32>();
            _AltFactionVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
        //      0       1
        "SELECT `阶段ID`,`阶段结束需击杀生物或摧毁物体GUID` FROM `_事件_阶段生物或物体配置` "
        "WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventPhaseTemplate Temp;
            Temp.Phase    = fields[0].Get<uint8>();
            Temp.StopGUID = fields[1].Get<int64>();
            _PhaseVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
        //   0=阶段ID 1=队伍ID 2=墓地坐标ID 3=墓地保护区范围 4=墓地灵魂医者ID
        //   5=阶段结束需击杀玩家数 6=阶段结束需玩家被杀数 7=阶段结束集体传送坐标ID
        //   8=进入墓地保护区提示文本 9=阶段结束提示文本
        "SELECT `阶段ID`,`队伍ID`,`墓地坐标ID`,`墓地保护区范围`,`墓地灵魂医者ID`,`阶段结束需击杀玩家数`,"
        "`阶段结束需玩家被杀数`,`阶段结束集体传送坐标ID`,`进入墓地保护区提示文本`,`阶段结束提示文本` "
        "FROM `_事件_阶段队伍配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventPhaseFactionTemplate Temp;
            Temp.Phase              = fields[0].Get<uint8>();
            Temp.Faction            = fields[1].Get<uint32>();
            Temp.GraveyardPos       = fields[2].Get<uint32>();
            Temp.GraveyardSafe      = fields[3].Get<uint32>();
            Temp.GraveyardHealer    = fields[4].Get<uint32>();
            Temp.StopPlayerKills    = fields[5].Get<uint32>();
            Temp.StopPlayerKilleds  = fields[6].Get<uint32>();
            Temp.StopTelePos        = fields[7].Get<uint32>();
            Temp.GraveyardSafeNotice = fields[8].Get<std::string>();
            Temp.StopNotice         = fields[9].Get<std::string>();
            _PhaseFactionVec.push_back(Temp);
        } while (result->NextRow());

        SummonSoulHealer();
    }

    if (result = WorldDatabase.Query(
        //   0=世界状态ID 1=世界状态初始值 2=需击杀ID1 3=增减值1 4=需击杀ID2 5=增减值2
        //   6=需击杀ID3 7=增减值3 8=世界状态达到该值时提示 9=提示文本
        "SELECT `世界状态ID`,`世界状态初始值`,`更新世界状态需要击杀生物或摧毁物体ID1`,`更新世界状态增减值1`,"
        "`更新世界状态需要击杀生物或摧毁物体ID2`,`更新世界状态增减值2`,`更新世界状态需要击杀生物或摧毁物体ID3`,"
        "`更新世界状态增减值3`,`世界状态达到该值时提示`,`提示文本` "
        "FROM `_事件_世界状态配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventWorldStateTemplate Temp;
            Temp.ID = fields[0].Get<uint32>();
            Temp.InitValue = fields[1].Get<int32>();

            for (size_t i = 0; i < WORLDSTATE_ENTRY_MAX; i++)
            {
                Temp.Entry[i] = fields[2 + i * 2].Get<int64>();
                Temp.Step[i]  = fields[3 + i * 2].Get<int32>();
            }

            Temp.NoticeValue = fields[8].Get<int32>();
            Temp.Notice      = fields[9].Get<std::string>();
            _WorldStateVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
        //      0           1       2           3                   4                   5
        "SELECT `世界状态ID`,`队伍ID`,`击杀或被杀`,`更新世界状态增减值`,`世界状态达到该值时提示`,`提示文本` "
        "FROM `_事件_世界状态队伍配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventWorldStateFactionTemplate Temp;
            Temp.ID          = fields[0].Get<uint32>();
            Temp.Faction     = fields[1].Get<uint32>();
            Temp.Kill        = fields[2].Get<bool>();
            Temp.Step        = fields[3].Get<int32>();
            Temp.NoticeValue = fields[4].Get<int32>();
            Temp.Notice      = fields[5].Get<std::string>();
            _WorldStateFactionVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
        //                  0       1       2       3           4
        "SELECT `刷新生物或物体ID`,`阶段ID`,`刷新时间`,`刷新位置坐标ID`,`持续时间`,"
        //5             6       7       8       9       10
        "`提示时间1`,`提示文本1`,`提示时间2`,`提示文本2`,`提示时间3`,`提示文本3` "
        "FROM `_事件_生物或物体刷新配置` WHERE `事件ID` = '{}'", eventId))
    {
        do
        {
            Field* fields = result->Fetch();
            EventSpawnTemplate Temp;
            Temp.Entry     = fields[0].Get<int64>();
            Temp.Phase     = fields[1].Get<uint32>();
            Temp.SpawnTime = fields[2].Get<uint32>();
            Temp.PosId     = fields[3].Get<uint32>();
            Temp.Duration  = fields[4].Get<uint32>();

            for (size_t i = 0; i < MAX_SPAWNNOTICE_COUNT; i++)
            {
                // ⚠️ 旧核心这两行是 `fields[5 + i * 2].GetInt32()` / `fields[6 + i * 2].GetString()`,
                //    而 `NoticeTime` 是 `uint32`。取负值时会绕成一个巨大的正数 ⇒ 那个提示时间
                //    永远不可能命中(`SpawnTime` 递减到 0 就召唤了)。逐字保留该行为(不"顺手修正"),
                //    因为线上配置若真填了负数, 行为差异会立刻可见; 保持原样 = 保持线上观感。
                Temp.NoticeTime[i] = fields[5 + i * 2].Get<int32>();
                Temp.SpawnNotice[i] = fields[6 + i * 2].Get<std::string>();
            }

            _SpawnVec.push_back(Temp);
        } while (result->NextRow());
    }
}

// ==================================================================================================
// 旧 `Event::AcceptInvitation(Player*, uint32)`(旧 Event.cpp:851-922)
// --------------------------------------------------------------------------------------------------
// `menuId` 是 `MainFunc` 侧的 `eventId + 1000000`(见 `RegisterToMainFunc` 与旧 MainFunc.cpp:339)。
// ⚠️ `AddEventList` 塞进 gossip 条目的 action 是**裸 eventId**, 加 1000000 的动作由这里(旧)/ 由
//    `RegisterToMainFunc` 的 lambda(新)完成 —— 两端必须一致。
// ==================================================================================================
bool CustomEvent::AcceptInvitation(Player* player, uint32 menuId)
{
    if (!player)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (menuId < 1000000)
        return false;

    uint32 eventId = menuId - 1000000;

    // 旧 `player->GetSession()->SendNotification(...)` → 新核心等价物在 ChatHandler 上
    // (与序位 42 的 `ChatHandler(player->GetSession()).SendNotification("{}", ...)` 同款)。
    if (!sGameEventMgr->IsActiveEvent(uint16(eventId)))
    {
        ChatHandler(player->GetSession()).SendNotification("{}", "该活动已经结束！");
        return true;
    }

    // 旧 `Event.cpp:877-887` 的两个子组件报名分支(死亡寻宝 / 吃鸡战场)。
    // ⚠️ 两者都排在上面那句 `IsActiveEvent(eventId)` 之后, 而 `UKBG_EVENT_ID == 0` 与
    //    `BGIC_EVENT_ID == 0`(CustomEvent.h:59 / :64)⇒ `IsActiveEvent(0)` 恒 false
    //    (`game_event` 表的 id 从 1 开始)⇒ 下面两个分支**线上不可达**。
    //    逐字保留(不删)的理由: 它们是"运营把常量改成真实事件号即可启用"的唯一入口,
    //    删掉就再也接不回来 —— 但**不要**因此把它们当成"已启用功能"。
    if (eventId == UKBG_EVENT_ID)
    {
        sUkBG->AddPlayer(player);
        return true;
    }

    if (eventId == BGIC_EVENT_ID)
    {
        sBGIC->AddPlayer(player);
        return true;
    }

    // 旧 `Event.cpp:864-875` 的擂台赛报名分支(ArenaDuel 子组件, 序位 47b-3 已回填)。
    //
    // ⚠️ `ARENA_DUEL_SIGNUP_EVENT_ID == 100` ⇒ 这一支**可达**(`IsActiveEvent(100)` 只看
    //    `game_event` 表里配没配 id=100 ⇒ 运营配了就通)。
    //
    // 与旧核心的两处**有意**差异(其余逐字等价):
    //   ① 旧 `sArenaDuel->GetState() == ARENA_DUEL_STATE_SIGNUP` → `sArenaDuel->IsSignupOpen()`
    //      旧 `ArenaDuelMap.find(player->GetGUIDLow()) == ArenaDuelMap.end()` → `!IsSignedUp(player)`
    //      + `SignupIfAbsent(player)`: 旧核心直读**文件级全局表**(`Event.cpp` 世界会话线程 vs
    //      `ArenaDuel::Update` 地图 worker 线程,**无锁并发读写 `std::map` = 真 UB**)。
    //      新架构把"查 + 插"合成一个持锁口, 消除竞态。
    //   ② 旧 `player->GetSession()->SendNotification("...")` → `ChatHandler(...)`(新核心
    //      `WorldSession` 没有 `SendNotification`; 参数必须显式给 `{}` 占位符)。
    if (eventId == ARENA_DUEL_SIGNUP_EVENT_ID)
    {
        if (sArenaDuel->IsSignupOpen())
        {
            // 旧核心是"查不到才 Signup", 但**无论查没查到都**发那条"报名成功"提示 ⇒ 逐字保留
            // (重复点报名也会再提示一次, 这是旧行为)。
            sArenaDuel->SignupIfAbsent(player);
            player->GetSession()->SendAreaTriggerMessage("报名成功，擂台赛即将开始，请保持在线！");
        }
        else
            ChatHandler(player->GetSession()).SendNotification("{}", "报名已经截止！");

        return true;
    }

    switch (_EventType)
    {
        case C_ET_NONE:
            break;
        // ★ 不可表达(见文件头"不可表达项" D): 旧核心这 6 个分支都调
        //   `player->GetSession()->FixedBGJoin(<战场类型>)`, 而 `FixedBGJoin` 是旧**自定义核心**
        //   才有的 `WorldSession` 方法(实现见旧 BattleGroundHandler.cpp:37), 新核心不存在;
        //   战场排队入口(`HandleBattlemasterJoinOpcode`)也没有脚本钩子 ⇒ 无法表达。
        //   因此保留分支与日志(便于定位"配置了战场类事件但点上去没反应"), 但不做事。
        //   ⚠️ 这是**行为差异**: 线上若配了"事件类型 = 战场 - xxx", 该事件的报名按钮将无效。
        case C_ET_WS:
        case C_ET_AB:
        case C_ET_EY:
        case C_ET_SA:
        case C_ET_AV:
        case C_ET_IC:
            LOG_DEBUG("server.loading",
                      "CustomEvent: 事件[{}]的事件类型是战场类, 战场报名入口在新核心无可插入点(FixedBGJoin 已移除), 本次点击不产生效果。",
                      _EventId);
            break;
        case C_ET_TELE:
            Tele(player, _StartPosMap[player->GetTeamId()]);
            break;
        case C_ET_LINE:
        case C_ET_FACTION:
        case C_ET_GUILD:
            Join(player);
            break;
        case C_ET_SINGLE:
            // 旧核心的 switch 里**没有** C_ET_SINGLE 分支(`单人`会被 `InitParams` 解析成
            // C_ET_SINGLE, 但 `AcceptInvitation` 落到 switch 的 default = 什么都不做)。
            // 逐字保留: `单人` 类型的事件报名后不会 `Join`。
            //
            // ⚠️ 用户可见后果: 玩家点了报名, 菜单关了, 但没被拉进活动(也没有任何提示)。
            //    这只是"看上去什么都没发生", 不会崩、不会卡状态。
            //    两侧都不打日志, 保持与旧核心一致的静默。
            break;
        default:
            break;
    }

    return true;
}

// ==================================================================================================
// 旧 `Event::AddEventList(Player*, Object*, bool)`(旧 Event.cpp:924-964)
// --------------------------------------------------------------------------------------------------
// 新核心 gossip 写法: `ADD_GOSSIP_ITEM` → `AddGossipItemFor`; `ClearMenus` → `ClearGossipMenuFor`;
// `SEND_GOSSIP_MENU` → `SendGossipMenuFor`(与序位 42 同款)。
// 旧签名的第 3 参 `isBG` 在**整个旧核心里从未被传入非默认值**, 且函数体内也没用到 ⇒ 不迁移。
// ==================================================================================================
void CustomEvent::AddEventList(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    ClearGossipMenuFor(player);

    GameEventMgr::GameEventDataMap const& events = sGameEventMgr->GetEventMap();

    // 第一轮: 已激活的(绿字)
    for (auto itr = events.begin(); itr != events.end(); itr++)
    {
        if (itr->EventId <= 70)
            continue;

        if (sGameEventMgr->IsActiveEvent(uint16(itr->EventId)))
        {
            std::ostringstream oss;
            oss << itr->Description;
            oss << "\n|cFF33CC00[已激活，距离结束 - ";
            oss << SecTimeString(sGameEventMgr->NextCheck(uint16(itr->EventId)), true);
            oss << "]|r";
            // 旧 `ADD_GOSSIP_ITEM(0, ...)` —— 图标 0 即 GOSSIP_ICON_CHAT。
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_CUSTOM_EVENT_ACTIVE, itr->EventId);
        }
    }

    // 第二轮: 未激活的(灰字)。刻意分两轮(而不是一轮 if/else), 保证"激活的永远排在未激活的前面"
    // —— 旧核心如此, 与 `GetEventMap()` 的遍历顺序无关。
    for (auto itr = events.begin(); itr != events.end(); itr++)
    {
        if (itr->EventId <= 70)
            continue;

        if (!sGameEventMgr->IsActiveEvent(uint16(itr->EventId)))
        {
            std::ostringstream oss;
            oss << itr->Description;
            oss << "\n|cFF666666[未激活，距离开始 - ";
            oss << SecTimeString(sGameEventMgr->NextCheck(uint16(itr->EventId)), true);
            oss << "]|r";
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_CUSTOM_EVENT_DEACTIVE, itr->EventId);
        }
    }

    SendGossipMenuFor(player, uint32(DEFAULT_GOSSIP_MESSAGE), obj->GetGUID());
}

// ==================================================================================================
// 旧 `Event::GetTelePos(uint32, ...)`(旧 Event.cpp:965-977) —— 改走 framework 的共享坐标表
// --------------------------------------------------------------------------------------------------
// 旧语义: `PosMap` 里查不到 posId 时**保持入参不变**(调用方负责先填 0)。逐字保留该语义。
// ==================================================================================================
void CustomEvent::GetTelePos(uint32 posId, uint32& map, float& x, float& y, float& z, float& o)
{
    CoordTemplate coord;

    if (sCustomScript->GetCoord(posId, coord))
    {
        map = coord.MapId;
        x   = coord.X;
        y   = coord.Y;
        z   = coord.Z;
        o   = coord.O;
    }
}

// 旧 `Event::GetDistance(Player*, uint32)`(旧 Event.cpp:1304-1313)。
float CustomEvent::GetDistance(Player* player, uint32 pos)
{
    CoordTemplate coord;

    if (sCustomScript->GetCoord(pos, coord))
        if (coord.MapId == player->GetMapId())
            return player->GetDistance(coord.X, coord.Y, coord.Z);

    return 1000.0f;
}

// 旧 `Event::Tele(Player*, uint32)`(旧 Event.cpp:1315-1321)。
void CustomEvent::Tele(Player* player, uint32 pos)
{
    CoordTemplate coord;

    if (sCustomScript->GetCoord(pos, coord))
        player->TeleportTo(coord.MapId, coord.X, coord.Y, coord.Z, coord.O);
}

// 旧 `Event::TeleToGraveyard(Player*)`(旧 Event.cpp:1323-1326)。
void CustomEvent::TeleToGraveyard(Player* player)
{
    Tele(player, GetPhaseGraveyardPos(GetEventFaction(player)));
}

// ==================================================================================================
// 旧 `Event::IpCheck(Player*)`(旧 Event.cpp:998-1019)
// --------------------------------------------------------------------------------------------------
// `sWorld->GetAllSessions()` → `sWorldSessionMgr->GetAllSessions()`;
// `ObjectAccessor::FindPlayerInOrOutOfWorld(MAKE_NEW_GUID(low,0,HIGHGUID_PLAYER))`
//   → `ObjectAccessor::FindPlayerByLowGUID(low)`(本项目统一替换, 见 mod-zh-chars/features.txt)。
// ==================================================================================================
bool CustomEvent::IpCheck(Player* player)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    uint32 count = 0;

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
        if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
            if (strcmp(pl->GetSession()->GetRemoteAddress().c_str(),
                       player->GetSession()->GetRemoteAddress().c_str()) == 0)
                count++;

    uint32 max = uint32(sSwitch->GetValue(ST_EVENT_PLAYERS));

    if (count > max)
    {
        std::ostringstream oss;
        oss << "加入活动的玩家数量已达到上限，加入失败！" << count << "/" << max;
        ChatHandler(player->GetSession()).SendNotification("{}", oss.str());
        return false;
    }
    else
        return true;
}

// ==================================================================================================
// 旧 `Event::Start(uint32)`(旧 Event.cpp:1055-1136)
// --------------------------------------------------------------------------------------------------
// ★ 去掉的两块(不迁移, 原因见文件头):
//   1. `EVENT_ID_QUICK_RESPONSE`(70) → `sQuickResponse->Anounce()`
//   2. `EVENT_ID_FAKE_PLAYER_LOGIN_OR_LOGOUT|UPDATE_ZONE|LEVEL_UP`(72/71/73) → `sFakePlayers->...()`
//   这四个 id 在旧核心是"借 game_event 的 Start 钩子当调度器"用的; 新架构下抢答 / 假人
//   两个模块**各自**订阅 `GameEventScript::OnStart` 即可(它们读的是同一批 id) —— 若本模块继续
//   转发, 就需要跨模块 #include, 违反架构红线。**功能不丢**: 只是分发点从"这里"改到"各自模块"。
// ==================================================================================================
void CustomEvent::Start(uint32 eventId)
{
    // 旧核心在此转发抢答(70)/假人(71/72/73), 新架构交给各自模块的 GameEventScript, 见文件头。
    if (eventId == EVENT_ID_QUICK_RESPONSE || eventId == EVENT_ID_FAKE_PLAYER_UPDATE_ZONE_ID ||
        eventId == EVENT_ID_FAKE_PLAYER_LOGIN_OR_LOGOUT || eventId == EVENT_ID_FAKE_PLAYER_LEVEL_UP)
        return;

    if (eventId < 100)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    InitParams(eventId);

    // 旧 `Event.cpp:1089` `sBGIC->InitParams(eventId, _Map);`(吃鸡战场, 子组件 47b-2)
    // ⚠️ 旧核心对**每一个**事件都调它(不只是吃鸡事件)⇒ 这里也**不能**加条件。
    //    它内部首行是 `if (eventId != BGIC_EVENT_ID) return;`(`BGIC_EVENT_ID == 0`)⇒ 线上恒为空操作。
    sBGIC->InitParams(eventId, _Map);

    if (_EventType == C_ET_NONE)
        return;

    std::ostringstream oss;
    oss << _EventName << "开始！";
    sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, oss.str());

    // 旧 `Event.cpp:1098-1102` 的擂台赛开始分支(ArenaDuel 子组件, 序位 47b-3 已回填):
    //     if (eventId == ARENA_DUEL_START_EVENT_ID) { sArenaDuel->SetState(ARENA_DUEL_STATE_START); return; }
    //
    // ⚠️ `ARENA_DUEL_START_EVENT_ID == 101` ⇒ **可达**(`eventId < 100` 已在函数开头 return)。
    // ⚠️⚠️ 位置**不能挪**: 必须在 `ReviveAll(true)` **之前**(旧核心顺序如此)。
    //    擂台赛自己管复活(`SetState(START)` → `Update()` 里 `TelePortAll` + 逐个 `InitPlayer`),
    //    若让它先走 `ReviveAll(true)`, 那些没报名的人也会被原地复活 —— 与旧行为不同。
    // ⚠️ `return` 是**必须**的: 擂台赛事件不参与后面的 `StartCall` / `InitWorldState` /
    //    分组提示那一整套流程(旧核心就是直接 return)。
    if (eventId == ARENA_DUEL_START_EVENT_ID)
    {
        sArenaDuel->SetState(ARENA_DUEL_STATE_START);
        return;
    }

    ReviveAll(true);

    if (_EventType < C_ET_LINE)
    {
        StartCall();
        return;
    }

    _DelayStartCall = true;

    // 旧 Event.cpp:1114-1115 `if (_EventId == BGIC_EVENT_ID) return;`(吃鸡, 47b)。
    // BGIC_EVENT_ID 旧值 = 0, 而此处 `_EventId` 必然 >= 100 ⇒ 该分支在旧核心即不可达。

    InitWorldState();

    oss.str("");
    oss << _EventName;

    switch (_RejoinType)
    {
        case C_RT_BANED:
            oss << "重新加入活动将被禁止！";
            break;
        case C_RT_KEEP_GROUP:
            oss << "重新加入活动不会改变分组！";
            break;
        case C_RT_REDIS_GROUP:
            oss << "重新加入活动时，系统会重新分组！";
            break;
    }

    sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, oss.str());
}

// 旧 `Event::GetWeightLeft(EventFactionId)`(旧 Event.cpp:1138-1164)。
int32 CustomEvent::GetWeightLeft(EventFactionId faction)
{
    bool exist = false;

    uint32 Weight = 0;

    for (auto itr = _StopVec.begin(); itr != _StopVec.end(); itr++)
    {
        if (faction != itr->Faction)
            continue;

        exist = true;

        if (itr->StopType == TYPEID_PLAYER)
            Weight += itr->Param * itr->Weight;
        else if (itr->Param != 0)
            Weight += itr->Weight;
    }

    if (!exist)
        return 0;

    if (Weight == 0)
        return -1;

    return int32(Weight);
}

// ==================================================================================================
// 旧 `Event::Stop(uint32)`(旧 Event.cpp:1166-1212)
// ==================================================================================================
void CustomEvent::Stop(uint32 eventId)
{
    // 旧核心在此转发抢答(70)的 `sQuickResponse->Reward()`, 新架构交给该模块自己的
    // GameEventScript::OnStop, 见 `Start()` 上方说明。
    if (eventId == EVENT_ID_QUICK_RESPONSE)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (eventId != 0 && _EventId != eventId)
        return;

    if (_EventType >= C_ET_WS && _EventType <= C_ET_IC)
    {
        Reset();
        return;
    }

    if (!Valid())
        return;

    // 旧 Event.cpp:1187-1191 `if (_EventId == BGIC_EVENT_ID) { sBGIC->Stop(); return; }`(吃鸡, 47b)。
    // BGIC_EVENT_ID 旧值 = 0, 而此处 `Valid()` 成立要求 `_EventId != 0` ⇒ 该分支不可达。

    int32 w = 100000;

    for (auto itr = _FactionVec.begin(); itr != _FactionVec.end(); itr++)
    {
        int32 weight = GetWeightLeft(*itr);

        if (weight < w)
        {
            w = weight;
            _WinFaction = *itr;
        }
    }

    auto itr = _FactionNameMap.find(_WinFaction);

    if (itr != _FactionNameMap.end())
        SendScreenMessage(_EventName + itr->second + "获胜！");

    ReviveAll(false);
    _DelayStopCall = true;
}

// ==================================================================================================
// 旧 `Event::UpdateActive(Object*, bool)`(旧 Event.cpp:1214-1302)
// --------------------------------------------------------------------------------------------------
// 旧: `ObjectAccessor::GetObjectInWorld(MAKE_NEW_GUID(dbGuid, entry, HIGHGUID_UNIT), (Creature*)NULL)`
//     —— 一个"全局按 DB guid 找已生成实例"的自定义核心接口。
// 新: `ObjectAccessor::GetSpawnedCreatureByDBGUID(mapId, dbGuid)`(ObjectAccessor.h:82)。
//     ⚠️ 新版多要一个 mapId —— 但 DB guid 对应的生成点**只可能出现在它自己的地图上**
//     (`SpawnData::mapid`), 所以 `sObjectMgr->GetCreatureData(dbGuid)->mapid` 传进去是
//     **精确等价**的, 不是"缩到某一张图"的近似。GameObject 侧同理。
// ==================================================================================================
void CustomEvent::UpdateActive(Object* obj, bool kill)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (_AltVec.empty())
        return;

    uint32 targetEntry = obj->GetEntry();
    TypeID typeId = obj->GetTypeId();

    switch (typeId)
    {
        case TYPEID_UNIT:
            for (auto itr = _AltVec.begin(); itr != _AltVec.end(); itr++)
                for (size_t i = 0; i < ALT_GUID_MAX; i++)
                    if (int64(targetEntry) == itr->TargetEntry[i] && itr->TargetCount[i] != itr->TargetKillCount[i])
                    {
                        itr->TargetKillCount[i]++;
                        SendScreenMessage("击杀[" +
                                          std::string(sObjectMgr->GetCreatureTemplate(obj->GetEntry())->Name) +
                                          "] " + std::to_string(itr->TargetKillCount[i]) + " / " +
                                          std::to_string(itr->TargetCount[i]));
                    }
            break;
        case TYPEID_GAMEOBJECT:
            for (auto itr = _AltVec.begin(); itr != _AltVec.end(); itr++)
                for (size_t i = 0; i < ALT_GUID_MAX; i++)
                    if (int64(targetEntry) == -itr->TargetEntry[i] && itr->TargetCount[i] != itr->TargetKillCount[i])
                    {
                        itr->TargetKillCount[i]++;
                        SendScreenMessage("摧毁[" + sObjectMgr->GetGameObjectTemplate(obj->GetEntry())->name +
                                          "] " + std::to_string(itr->TargetKillCount[i]) + "/" +
                                          std::to_string(itr->TargetCount[i]));
                    }
            break;
        case TYPEID_PLAYER:
            for (auto itr = _AltFactionVec.begin(); itr != _AltFactionVec.end(); itr++)
            {
                if (itr->Faction == GetEventFaction(obj->ToPlayer()))
                {
                    if (itr->Kills > 0 && kill)
                        itr->Kills--;
                    if (itr->Killeds > 0 && !kill)
                        itr->Killeds--;
                }
            }
            break;
        default:
            break;
    }

    for (auto itr = _AltVec.begin(); itr != _AltVec.end(); itr++)
    {
        int64 GUID = itr->GUID;

        if (std::find(_AltedVec.begin(), _AltedVec.end(), GUID) != _AltedVec.end())
            continue;

        bool check1 = true;

        for (size_t i = 0; i < ALT_GUID_MAX; i++)
            if (itr->TargetCount[i] != itr->TargetKillCount[i])
                check1 = false;

        bool check2 = true;

        if (check1)
            for (auto i = _AltFactionVec.begin(); i != _AltFactionVec.end(); i++)
                if (i->GUID == GUID)
                    if (i->Kills != 0 || i->Killeds != 0)
                        check2 = false;

        if (check1 && check2)
        {
            _AltedVec.push_back(GUID);

            if (GUID > 0)
            {
                if (CreatureData const* data = sObjectMgr->GetCreatureData(uint32(GUID)))
                    if (Creature* c = ObjectAccessor::GetSpawnedCreatureByDBGUID(data->mapid, uint64(GUID)))
                    {
                        c->SetUInt32Value(UNIT_FIELD_FLAGS, itr->AltFlag);
                        SendScreenMessage(itr->NoticeText);
                    }
            }
            else
            {
                if (GameObjectData const* data = sObjectMgr->GetGameObjectData(uint32(-GUID)))
                    if (GameObject* g = ObjectAccessor::GetSpawnedGameObjectByDBGUID(data->mapid, uint64(-GUID)))
                    {
                        g->SetUInt32Value(GAMEOBJECT_FLAGS, itr->AltFlag);
                        SendScreenMessage(itr->NoticeText);
                    }
            }
        }
    }
}

// ==================================================================================================
// 旧 `Event::Rewrite / RewAndRest()`(旧 Event.cpp:1343-1460)
// ==================================================================================================
void CustomEvent::RewAndRest()
{
    std::unordered_map<std::string, uint32> KillsMap;
    std::unordered_map<std::string, uint32> KilledsMap;
    std::unordered_map<std::string, uint32> DamageMap;
    std::unordered_map<std::string, uint32> HealMap;

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
    {
        if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
        {
            if (!InEvent(pl))
                continue;

            EventDataTemplate data = GetEventData(pl);

            std::string name = sCF->GetNameLink(pl);
            KillsMap[name]   = data.Kills;
            KilledsMap[name] = data.Killeds;
            DamageMap[name]  = uint32(data.Damage);
            HealMap[name]    = uint32(data.Heal);
        }
    }

    std::ostringstream oss;

    std::vector<std::pair<std::string, uint32>> tVector;
    uint32 count;

    oss << "|cffFF0000击杀排行|r\n";
    count = 0;
    tVector.clear();
    SortMapByValue(KillsMap, tVector);

    for (uint32 i = 0; i < tVector.size(); i++)
    {
        if (count > 3)
            continue;
        count++;
        oss << "|cFFF49B00" << tVector[i].first << "|r - " << tVector[i].second << "\n";
    }

    // 旧核心在这里有一段被注释掉的"被杀排行", 逐字保留"不输出"。

    oss << "\n\n";
    oss << "|cffFF0000伤害排行|r\n";
    count = 0;
    tVector.clear();
    SortMapByValue(DamageMap, tVector);

    for (uint32 i = 0; i < tVector.size(); i++)
    {
        if (count > 3)
            continue;
        count++;
        oss << "|cFFF49B00" << tVector[i].first << "|r - " << tVector[i].second << "\n";
    }

    oss << "\n\n";
    oss << "|cffFF0000治疗排行|r\n";
    count = 0;
    tVector.clear();
    SortMapByValue(HealMap, tVector);

    for (uint32 i = 0; i < tVector.size(); i++)
    {
        if (count > 3)
            continue;
        count++;
        oss << "|cFFF49B00" << tVector[i].first << "|r - " << tVector[i].second << "\n";
    }

    oss << "\n\n";

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
    {
        if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
        {
            if (!InEvent(pl))
                continue;

            EventDataTemplate data = GetEventData(pl);

            std::ostringstream oss1;
            oss1 << "|cffFF0000你的个人战绩|r" << "\n";
            oss1 << "|cFFF49B00击杀|r - " << data.Kills << "\n";
            oss1 << "|cFFF49B00被杀|r - " << data.Killeds << "\n";
            oss1 << "|cFFF49B00伤害|r - " << data.Damage << "\n";
            oss1 << "|cFFF49B00治疗|r - " << data.Heal << "\n";

            sCF->SendAcceptOrCancel(pl, 0, oss.str() + oss1.str());

            if (CanRew(pl))
            {
                if (GetEventFaction(pl) == _WinFaction)
                    sRew->Rew(pl, _WinRewId);
                else
                    sRew->Rew(pl, _LosRewId);
            }

            auto i = _StopPosMap.find(GetEventFaction(pl));

            if (i != _StopPosMap.end())
                Tele(pl, i->second);

            EventRest(pl);
        }
    }

    Reset();
}

// ==================================================================================================
// 旧 `Event::Update(Map*, uint32)`(旧 Event.cpp:1462-1502) —— 由 AllMapScript::OnMapUpdate 驱动
// --------------------------------------------------------------------------------------------------
// ⚠️ 首行的 `&&` / `||` 优先级是旧核心原样(`(_EventType < C_ET_LINE && !map) || !_Map || ...`),
//    逐字保留不改写成加括号的"更清晰"版本 —— 改写会改变 `_EventType < C_ET_LINE` 事件的判定。
// ==================================================================================================
void CustomEvent::Update(Map* map, uint32 diff)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (_EventType < C_ET_LINE && !map || !_Map || map->GetId() != _Map->GetId())
        return;

    // 旧 Event.cpp:1467-1468 `if (_EventId == BGIC_EVENT_ID) sBGIC->UpdateSpawn(diff);`(吃鸡, 47b)。
    // 该行在旧核心只在"有活动且 _EventId == 0"时成立, 而上一条 return 已保证 `_Map != nullptr`
    // (即已装载某个 eventId >= 100 的活动) ⇒ 不可达。

    // 延迟召唤
    if (_DelayStartCall)
    {
        _UpdateDelayNotice += diff;

        if (_UpdateDelayNotice > 500)
        {
            _UpdateDelayNotice = 0;
            _DelayStartCall = false;
            StartCall();
        }
    }

    // 旧 Event.cpp:1483-1484 `if (_EventId == BGIC_EVENT_ID) return;`(吃鸡, 47b) ⇒ 同前, 不可达。

    // 延迟奖励并重置
    if (_DelayStopCall)
    {
        _UpdateDelayNotice += diff;

        if (_UpdateDelayNotice > 500)
        {
            _UpdateDelayNotice = 0;
            _DelayStopCall = false;
            RewAndRest();
        }
    }

    UpdateRevive(diff);
    UpdateSafe(diff);
    UpdateSpawn(diff);
}

// ==================================================================================================
// 旧 `Event::UpdateSpawn(uint32)`(旧 Event.cpp:1504-1543)
// --------------------------------------------------------------------------------------------------
// ⚠️ 这里有一个**从旧核心继承下来的行为**: `_UpdateSpawnTimer` 只在"跨过 1 秒"时归零,
//    所以真正的刷新精度是 1 秒(公告时间也是按"秒"递减比较)。
// ⚠️ 召唤接口: 旧 `Map::SummonCreature(entry, pos, 0, ms)` → 新签名第 3 参是
//    `SummonPropertiesEntry const*` ⇒ 传 `nullptr`(旧写的 0 就是空指针)。
// ==================================================================================================
void CustomEvent::UpdateSpawn(uint32 diff)
{
    _UpdateSpawnTimer += diff;

    if (_UpdateSpawnTimer < IN_MILLISECONDS)
        return;

    _UpdateSpawnTimer = 0;

    for (auto itr = _SpawnVec.begin(); itr != _SpawnVec.end(); itr++)
    {
        if (itr->SpawnTime == 0 || (itr->Phase != 0 && itr->Phase != _Phase))
            continue;

        itr->SpawnTime -= 1;

        for (size_t i = 0; i < MAX_SPAWNNOTICE_COUNT; i++)
            if (itr->SpawnTime == itr->NoticeTime[i])
                SendScreenMessage(itr->SpawnNotice[i]);

        if (itr->SpawnTime == 0)
        {
            uint32 map = 0;
            float x = 0;
            float y = 0;
            float z = 0;
            float o = 0;

            GetTelePos(itr->PosId, map, x, y, z, o);

            Position pos;
            pos.Relocate(x, y, z, o);

            if (itr->Entry > 0)
                _Map->SummonCreature(uint32(itr->Entry), pos, nullptr, itr->Duration * IN_MILLISECONDS);
            else
                _Map->SummonGameObject(uint32(-itr->Entry), x, y, z, o, 0.0f, 0.0f, 0.0f, 0.0f, itr->Duration);
        }
    }
}

// ==================================================================================================
// 旧 `Event::UpdateRevive(uint32)`(旧 Event.cpp:1545-1605)
// --------------------------------------------------------------------------------------------------
// ★ 旧函数上半段(29500ms 的"灵魂视觉"分支)是被 `/*...*/` 整段注释掉的, 逐字保留"不实现"。
// ★ `sObjectAccessor->ConvertCorpseForPlayer(guid)` → 新核心已无该接口, 等价物是
//   `Player::SpawnCorpseBones()`(把玩家尸体转成骨头, 与 `ReviveAll` 用的是同一条路)。
// ==================================================================================================
void CustomEvent::UpdateRevive(uint32 diff)
{
    _UpdateReviveTimer += diff;

    // 旧核心此处有一整段被注释掉的 `_SoulVisual` 逻辑(29500ms 提示), 原样不迁移。

    if (_UpdateReviveTimer > 30000)
    {
        _UpdateReviveTimer = 0;
        _SoulVisual = false;

        for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
        {
            if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
            {
                if (!InEvent(pl))
                    continue;

                if (pl->IsAlive())
                    continue;

                if (GetDistance(pl, GetPhaseGraveyardPos(GetEventFaction(pl))) < 20.0f)
                {
                    // ⚠️ 新核心 `WorldSession::SendAreaTriggerMessage(char const* fmt, Args&&...)` 走的是
                    //    `Acore::StringFormat`(即 `{}` 占位符), **不是** printf 的 `%s`。
                    //    旧核心写的是 `"%s拿出你的勇气，继续战斗！", _EventName.c_str()`。
                    //    逐字照抄会让玩家看到字面的 "%s" ⇒ 必须按新格式改写。
                    pl->GetSession()->SendAreaTriggerMessage("{}拿出你的勇气，继续战斗！", _EventName);
                    pl->CastSpell(pl, 24171, true);
                    pl->ResurrectPlayer(1.0f);
                    pl->CastSpell(pl, 6962, true);
                    pl->CastSpell(pl, SPELL_SPIRIT_HEAL_MANA, true);
                    pl->SpawnCorpseBones();
                }
            }
        }
    }
}

// ==================================================================================================
// 旧 `Event::UpdateSafe(uint32)`(旧 Event.cpp:1607-1637)
// --------------------------------------------------------------------------------------------------
// ⚠️ 这段依赖阶段墓地与 `GetDistance`, 与旧行为一致: 只有"进入**敌方**墓地保护区"才被拉回。
// ==================================================================================================
void CustomEvent::UpdateSafe(uint32 diff)
{
    _UpdateSafeTimer += diff;

    if (_UpdateSafeTimer > 1000)
    {
        _UpdateSafeTimer = 0;

        for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
        {
            if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
            {
                if (InEvent(pl) && pl->IsAlive())
                {
                    for (auto i = _PhaseFactionVec.begin(); i != _PhaseFactionVec.end(); i++)
                    {
                        if (i->Phase == _Phase)
                        {
                            if (i->Faction != GetEventFaction(pl) &&
                                GetDistance(pl, i->GraveyardPos) < i->GraveyardSafe)
                            {
                                TeleToGraveyard(pl);
                                ChatHandler(pl->GetSession()).SendNotification("{}", i->GraveyardSafeNotice);
                                break;
                            }
                        }
                    }
                }
            }
        }
    }
}

// 旧 `Event::GetFactionMembers(EventFactionId)`(旧 Event.cpp:1639-1648)。
uint32 CustomEvent::GetFactionMembers(EventFactionId faction)
{
    uint32 count = 0;

    for (auto iter = _PlayersMap.begin(); iter != _PlayersMap.end(); iter++)
        if (faction == iter->second)
            count++;

    return count;
}

// 旧 `Event::ReviveAll(bool)`(旧 Event.cpp:1650-1665)。
void CustomEvent::ReviveAll(bool start)
{
    // ⚠️ 该 typedef 在新核心**嵌在 `WorldSessionMgr` 类体内**(WorldSessionMgr.h:64) ⇒ 必须写全限定。
    //    旧核心是全局 `SessionMap`(WorldSession.h), 迁移时只换了 `sWorld->` 前缀、漏了类型限定 ——
    //    会连带报 C2065/C2143/C4430/C2440/C2653/C2146/C2059 一大串(C++ 把它当"假定为 int")。
    WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();

    for (WorldSessionMgr::SessionMap::const_iterator iter = smap.begin(); iter != smap.end(); ++iter)
        if (Player* player = iter->second->GetPlayer())
        {
            if (player->IsAlive())
                continue;

            if (start || !start && InEvent(player))
            {
                player->ResurrectPlayer(1.0f);
                player->SpawnCorpseBones();
            }
        }
}

// ==================================================================================================
// 旧 `Event::StartCall()`(旧 Event.cpp:1667-1691)
// --------------------------------------------------------------------------------------------------
// 旧核心手搓一个 `SMSG_GOSSIP_MESSAGE`(而不是走 `SEND_GOSSIP_MENU`), 逐字保留。
// ⚠️ 第 1 个字段是**裸 uint64 的玩家 GUID**(不是 packed guid) ⇒ 这里必须显式写
//    `GetRawValue()`, 不能用 `data << player->GetGUID()`(后者在新核心走的是
//    ByteBuffer 的 ObjectGuid 重载, 语义不同)。这是最容易静默写错的一处。
// ==================================================================================================
void CustomEvent::StartCall()
{
    if (_NoticeText.empty())
        return;

    uint32 menuId = _EventId + 1000000;

    WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();

    for (WorldSessionMgr::SessionMap::const_iterator iter = smap.begin(); iter != smap.end(); ++iter)
        if (Player* player = iter->second->GetPlayer())
        {
            WorldPacket data(SMSG_GOSSIP_MESSAGE, 100);
            data << uint64(player->GetGUID().GetRawValue());
            data << uint32(menuId);
            data << uint32(1);
            data << uint32(1);
            data << uint32(1);
            data << uint8(1);
            data << uint8(0);
            data << uint32(0);
            data << "";
            data << _NoticeText;
            player->GetSession()->SendPacket(&data);
        }
}

// ==================================================================================================
// 旧 `Event::Join(Player*)`(旧 Event.cpp:1693-1766)
// --------------------------------------------------------------------------------------------------
// `pl->InitEventData(...)` → `InitEventData(pl, ...)`; `pl->InEvent()` → `InEvent(pl)`。
// 组队部分: `group->GetLowGUID()` → `group->GetGUID().GetCounter()`(新核心无 GetLowGUID)。
// ==================================================================================================
void CustomEvent::Join(Player* pl)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (!Valid())
    {
        ChatHandler(pl->GetSession()).PSendSysMessage("加入失败！活动已经结束！");
        return;
    }

    // 超过 IP 限制
    if (!IpCheck(pl))
        return;

    // 已经在事件中
    if (InEvent(pl))
    {
        ChatHandler(pl->GetSession()).PSendSysMessage("{}加入失败！你已经加入活动！", _EventName);
        return;
    }

    EventFactionId faction = Subgroup(pl);

    if (faction == 0)
    {
        ChatHandler(pl->GetSession()).PSendSysMessage("{}加入失败！无法重新加入！", _EventName);
        return;
    }

    if (pl->isDead())
    {
        pl->ResurrectPlayer(1.0f);
        pl->SpawnCorpseBones();
    }

    pl->UpdateMaxHealth();
    pl->UninviteFromGroup();

    if (pl->GetGroup())
        pl->RemoveFromGroup();

    InitEventData(pl, _EventId, faction, _FactionNameMap[faction]);
    _PlayersMap[LowGuidOf(pl)] = faction;

    bool groupExist = false;

    for (auto iter = _GroupMap.begin(); iter != _GroupMap.end(); iter++)
    {
        if (Group* group = sGroupMgr->GetGroupByGUID(iter->first))
        {
            if (!group->IsFull() && iter->second == faction)
            {
                group->AddMember(pl);
                groupExist = true;
                break;
            }
        }
    }

    if (!groupExist)
    {
        Group* group = new Group;
        group->Create(pl);
        group->ConvertToRaid();
        sGroupMgr->AddGroup(group);
        _GroupMap[uint32(group->GetGUID().GetCounter())] = faction;
    }

    auto itr = _StartPosMap.find(faction);

    if (itr != _StartPosMap.end())
        Tele(pl, itr->second);
}

// ==================================================================================================
// 旧 `Event::Subgroup(Player*)`(旧 Event.cpp:1768-1830)
// ==================================================================================================
EventFactionId CustomEvent::Subgroup(Player* pl)
{
    auto iter = _PlayersMap.find(LowGuidOf(pl));

    if (iter != _PlayersMap.end())
    {
        if (_RejoinType == C_RT_BANED)
            return 0;
        else if (_RejoinType == C_RT_KEEP_GROUP)
            return iter->second;
    }

    if (_EventType == C_ET_LINE)
    {
        switch (_GroupType)
        {
            case C_GT_ONE_ALL:
                return 1;
            case C_GT_ONE_A:
                if (pl->GetTeamId() == TEAM_ALLIANCE)
                    return 1;
                else
                    return 2;
            case C_GT_ONE_H:
                if (pl->GetTeamId() == TEAM_ALLIANCE)
                    return 2;
                else
                    return 1;
            case C_GT_RANDOM_A_H:
                if (_RandomAH)
                {
                    if (pl->GetTeamId() == TEAM_ALLIANCE)
                        return 1;
                    else
                        return 2;
                }
                else
                {
                    if (pl->GetTeamId() == TEAM_ALLIANCE)
                        return 2;
                    else
                        return 1;
                }
            case C_GT_RANDOM_PLAYER:
            {
                if (GetFactionMembers(1) > GetFactionMembers(2))
                    return 2;
                else
                    return 1;
            }
            default:
                break;
        }
    }
    // ★ 旧读 `pl->faction`(旧自定义字段, 属"自定义阵营"模块)。
    //   ✅ **2026-09-20 B7 序位 61 Faction 已落地**: 它通过 framework 的
    //      `sReq->RegisterFactionReader(...)` 注册了同一份注册值 ⇒ 本行**不改一行代码**即生效
    //      (`Requirement.cpp:933 GetFaction` 转调它)。注册方与三处消费方的说明见
    //      `modules/mod-zh-pvp/src/Faction/Faction.h` 的"★ 跨模块出口"。
    //   (此前该模块未落地时 `GetFaction` 返回 0 ⇒ `Subgroup` 返回 0 ⇒ `Join` 报"加入失败！
    //    无法重新加入！"; 本序位 features.txt 的 [不可表达项 G] 即此事的登记处。)
    else if (_EventType == C_ET_FACTION)
        return EventFactionId(uint32(sReq->GetFaction(pl)));
    else if (_EventType == C_ET_GUILD)
        return EventFactionId(pl->GetGuildId());

    return 0;
}

// ==================================================================================================
// 旧 `Event::UpdatePhase(Object*, bool)`(旧 Event.cpp:1832-1956)
// ==================================================================================================
void CustomEvent::UpdatePhase(Object* obj, bool kill)
{
    bool nextphaseexsit = false;

    for (auto itr = _PhaseFactionVec.begin(); itr != _PhaseFactionVec.end(); itr++)
    {
        if (itr->Phase == (_Phase + 1))
        {
            nextphaseexsit = true;
            break;
        }
    }

    if (!nextphaseexsit)
        return;

    uint32 guid = LowGuidOf(obj);
    TypeID typeId = obj->GetTypeId();

    switch (typeId)
    {
        case TYPEID_UNIT:
        {
            for (auto itr = _PhaseVec.begin(); itr != _PhaseVec.end(); itr++)
            {
                if (itr->Phase == _Phase)
                {
                    if (itr->StopGUID == int64(guid) && itr->StopGUID > 0)
                        itr->StopGUID = 0;
                }
            }
        }
        break;
        case TYPEID_PLAYER:
        {
            for (auto itr = _PhaseFactionVec.begin(); itr != _PhaseFactionVec.end(); itr++)
            {
                if (itr->Phase == _Phase && GetEventFaction(obj->ToPlayer()) == itr->Faction)
                {
                    if (itr->StopPlayerKills > 0 && kill)
                        itr->StopPlayerKills--;

                    if (itr->StopPlayerKilleds > 0 && !kill)
                        itr->StopPlayerKilleds--;
                }
            }
        }
        break;
        case TYPEID_GAMEOBJECT:
        {
            for (auto itr = _PhaseVec.begin(); itr != _PhaseVec.end(); itr++)
            {
                if (itr->Phase == _Phase)
                {
                    if (-itr->StopGUID == int64(guid) && itr->StopGUID < 0)
                        itr->StopGUID = 0;
                }
            }
        }
        break;
        default:
            break;
    }

    for (auto itr = _PhaseVec.begin(); itr != _PhaseVec.end(); itr++)
        if (itr->Phase == _Phase)
            if (itr->StopGUID != 0)
                return;

    for (auto itr = _PhaseFactionVec.begin(); itr != _PhaseFactionVec.end(); itr++)
        if (itr->Phase == _Phase && itr->StopPlayerKilleds == 0 && itr->StopPlayerKills == 0)
        {
            for (auto itr2 = _PlayersMap.begin(); itr2 != _PlayersMap.end(); itr2++)
            {
                if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr2->first))
                {
                    if (!InEvent(pl))
                        continue;

                    for (auto i = _PhaseFactionVec.begin(); i != _PhaseFactionVec.end(); i++)
                        if (_Phase == i->Phase && GetEventFaction(pl) == i->Faction)
                        {
                            if (!i->StopNotice.empty())
                            {
                                WorldPacket data;
                                ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                                             nullptr, nullptr, i->StopNotice);

                                if (WorldSession* ss = pl->GetSession())
                                    ss->SendPacket(&data);
                            }

                            Tele(pl, i->StopTelePos);
                        }
                }
            }

            _Phase++;
            SummonSoulHealer();
            return;
        }

    // 旧核心在此还有一整段被注释掉的"阶段结束提示"实现, 逐字保留"不实现"。
}

// 旧 `Event::UpdateWorldState(uint32, uint32)`(旧 Event.cpp:1958-1963)。
void CustomEvent::UpdateWorldState(uint32 ID, uint32 value)
{
    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
        if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
            pl->SendUpdateWorldState(ID, value);
}

// ==================================================================================================
// 旧 `Event::InitWorldState()`(旧 Event.cpp:1966-1977)
// --------------------------------------------------------------------------------------------------
// `sWorld->setWorldState(itr->ID, itr->InitValue)` → `sWorldState->setWorldState(uint32, uint64)`。
// ⚠️ `InitValue` 是 `int32`: 旧核心由 int32 隐式提升到 uint64(负数会**符号扩展**成一个极大的
//    正数)。这里写成 `uint64(int64(...))` **显式**做同一件事, 不加 abs、不截断 —— 与旧一致。
// ==================================================================================================
void CustomEvent::InitWorldState()
{
    for (auto itr = _WorldStateVec.begin(); itr != _WorldStateVec.end(); itr++)
    {
        sWorldState->setWorldState(itr->ID, uint64(int64(itr->InitValue)));

        WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();

        for (WorldSessionMgr::SessionMap::const_iterator i = smap.begin(); i != smap.end(); ++i)
            if (Player* pl = i->second->GetPlayer())
                pl->SendUpdateWorldState(itr->ID, uint32(itr->InitValue));
    }
}

// ==================================================================================================
// 旧 `Event::UpdateWorldState(Object*, bool)`(旧 Event.cpp:1979-2052)
// --------------------------------------------------------------------------------------------------
// ⚠️ 旧核心写的是 `if (itr->Step == 0) continue;` —— 而 `Step` 是 `int32[3]` 数组, 退化成指针后
//    与 0 比较**恒为假** ⇒ 这个 `continue` 从来没有生效过(旧核心的隐性 bug)。
//    本迁移按"逐字保留既有行为"处理: **不做**这个 continue。features.txt 已留档。
//    (若日后要按字面意图修, 应写成 `Step[0]==0 && Step[1]==0 && Step[2]==0`。)
// ==================================================================================================
void CustomEvent::UpdateWorldState(Object* obj, bool kill)
{
    int64 entry = obj->GetEntry();
    TypeID typeId = obj->GetTypeId();

    switch (typeId)
    {
        case TYPEID_UNIT:
        {
            for (auto itr = _WorldStateVec.begin(); itr != _WorldStateVec.end(); itr++)
            {
                for (size_t i = 0; i < WORLDSTATE_ENTRY_MAX; i++)
                {
                    if (entry == itr->Entry[i])
                    {
                        // 旧 `if (itr->Step == 0) continue;` —— 见函数头说明, 不迁移(恒为假)。

                        uint64 value = sWorldState->getWorldState(itr->ID);
                        value += uint64(int64(itr->Step[i]));
                        sWorldState->setWorldState(itr->ID, value);
                        UpdateWorldState(itr->ID, uint32(value));

                        if (value == uint64(int64(itr->NoticeValue)) || itr->NoticeValue == 0)
                            SendScreenMessage(itr->Notice);
                    }
                }
            }
        }
        break;
        case TYPEID_GAMEOBJECT:
        {
            entry = -entry;

            for (auto itr = _WorldStateVec.begin(); itr != _WorldStateVec.end(); itr++)
            {
                for (size_t i = 0; i < WORLDSTATE_ENTRY_MAX; i++)
                {
                    if (entry == itr->Entry[i])
                    {
                        uint64 value = sWorldState->getWorldState(itr->ID);
                        value += uint64(int64(itr->Step[i]));
                        sWorldState->setWorldState(itr->ID, value);
                        UpdateWorldState(itr->ID, uint32(value));

                        if (value == uint64(int64(itr->NoticeValue)) || itr->NoticeValue == 0)
                            SendScreenMessage(itr->Notice);
                    }
                }
            }
        }
        break;
        case TYPEID_PLAYER:
        {
            for (auto itr = _WorldStateFactionVec.begin(); itr != _WorldStateFactionVec.end(); itr++)
            {
                if (itr->Faction == GetEventFaction(obj->ToPlayer()) && kill == itr->Kill)
                {
                    uint64 value = sWorldState->getWorldState(itr->ID);
                    value += uint64(int64(itr->Step));
                    sWorldState->setWorldState(itr->ID, value);
                    UpdateWorldState(itr->ID, uint32(value));

                    if (value == uint64(int64(itr->NoticeValue)) || itr->NoticeValue == 0)
                        SendScreenMessage(itr->Notice);
                }
            }
        }
        break;
        default:
            break;
    }
}

// ==================================================================================================
// 旧 `Event::Process(Object*)`(旧 Event.cpp:2054-2097)
// --------------------------------------------------------------------------------------------------
// `sGameEventMgr->StopEvent(_EventId, false, true)` → 新签名只有 `(uint16, bool overwrite = false)`。
// 旧第 3 参 `custom = true` 的作用是"停完之后按 `occurence` 手工重排下次开始时间, 然后 return"。
// 新核心的 `GameEventMgr::Update` 用 `GameEventData::NextStart` 统一负责重排(`Occurence`
// 与 `Length` 都有), 且旧核心用来算这个值的 `originStartTime` 字段在新核心**已不存在**
// ⇒ 手工重排既没必要也不可表达, 直接调 `StopEvent(id)`(等价于旧核心 `custom = true` 时
// "不碰 state / 不删存档"那一半语义: 因为 `overwrite = false` 且这些自定义事件
// `state == GAMEEVENT_NORMAL` ⇒ `serverwide_evt` 为假 ⇒ 两个分支都不进)。
// ==================================================================================================
void CustomEvent::Process(Object* obj)
{
    uint32 guid = LowGuidOf(obj);

    switch (obj->GetTypeId())
    {
        case TYPEID_UNIT:
            for (auto itr = _StopVec.begin(); itr != _StopVec.end(); itr++)
                if (guid == itr->Param && itr->StopType == TYPEID_UNIT)
                    itr->Param = 0;
            break;
        case TYPEID_GAMEOBJECT:
            for (auto itr = _StopVec.begin(); itr != _StopVec.end(); itr++)
                if (guid == itr->Param && itr->StopType == TYPEID_GAMEOBJECT)
                    itr->Param = 0;
            break;
        case TYPEID_PLAYER:
            for (auto itr = _StopVec.begin(); itr != _StopVec.end(); itr++)
                if (itr->StopType == TYPEID_PLAYER && itr->Faction == GetEventFaction(obj->ToPlayer()))
                    if (itr->Param > 0)
                        itr->Param--;
            break;
        default:
            break;
    }

    for (auto itr = _StopVec.begin(); itr != _StopVec.end(); itr++)
    {
        EventFactionId faction = itr->Faction;

        bool stop = true;

        for (auto i = _StopVec.begin(); i != _StopVec.end(); i++)
            if (faction == i->Faction)
                if (itr->Param != 0)
                    stop = false;

        if (stop)
        {
            sGameEventMgr->StopEvent(uint16(_EventId));
            return;
        }
    }
}

// ==================================================================================================
// 旧 `Event::DiedTele(Player*)`(旧 Event.cpp:2099-2108)
// --------------------------------------------------------------------------------------------------
// 落点: `PlayerScript::OnPlayerCanRepopAtGraveyard`(布尔否决钩子)。
// ⚠️ 与 B5 序位 45 InstanceDieTele 的**顺序约束**见 InstanceDieTeleHooks.cpp ★ 2 /
//    ScriptLoader.cpp: 旧核心顺序是 `sEvent->DiedTele` → `sInstanceDieTele->Tele`,
//    两个都是"命中即 return true 吃掉机会" ⇒ `AddSC_zh_instance_customevent()` 必须注册在
//    `AddSC_zh_instance_instancedietele()` **之前**。
// ⚠️ 返回语义: 旧 `Player::BuildPlayerRepop` 里是 `if (sEvent->DiedTele(this)) return;`
//    ⇒ 本函数返回 true = "已接管, 核心不要再往下走"。
// ==================================================================================================
bool CustomEvent::DiedTele(Player* player)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (InEvent(player))
    {
        Tele(player, GetPhaseGraveyardPos(GetEventFaction(player)));
        return true;
    }

    return false;
}

// ==================================================================================================
// 旧 `Event::SummonSoulHealer()`(旧 Event.cpp:2130-2167)
// --------------------------------------------------------------------------------------------------
// 新核心替换点:
//   `healer->setFaction(...)`        → `Unit::SetFaction(...)`(首字母大写)
//   `healer->setDeathState(DEAD)`    → `setDeathState(DeathState::Dead)`(新核心是强类型枚举)
//   `SetUInt64Value(UNIT_FIELD_CHANNEL_OBJECT, guid)` → `SetGuidValue(...)`(新核心的 GUID 字段
//        统一走 `SetGuidValue`, 与 `Battleground.cpp:1686` 的写法一致)
//   `SetFloatValue(UNIT_MOD_CAST_SPEED, 1.0f)` 不变
// ⚠️ 召唤时长 60 分钟(旧 `60 * 60 * IN_MILLISECONDS`)逐字保留 —— 这正是"每次阶段切换/事件开始
//    都要先清旧卫生者再重召"的原因(见函数开头的清理循环)。
// ==================================================================================================
void CustomEvent::SummonSoulHealer()
{
    if (!_Map)
        return;

    for (auto itr = _HealerMap.begin(); itr != _HealerMap.end(); itr++)
        if (Creature* healer = _Map->GetCreature(itr->second))
            healer->RemoveFromWorld();

    _HealerMap.clear();

    for (auto itr = _PhaseFactionVec.begin(); itr != _PhaseFactionVec.end(); itr++)
    {
        if (itr->Phase != _Phase)
            continue;

        uint32 map = 0;
        float x = 0;
        float y = 0;
        float z = 0;
        float o = 0;

        GetTelePos(itr->GraveyardPos, map, x, y, z, o);

        Position pos;
        pos.Relocate(x, y, z, o);

        if (Creature* healer = _Map->SummonCreature(itr->GraveyardHealer, pos, nullptr, 60 * 60 * IN_MILLISECONDS))
        {
            _HealerMap[itr->Faction] = healer->GetGUID();
            healer->SetFaction(itr->Faction);
            healer->setDeathState(DeathState::Dead);
            healer->SetGuidValue(UNIT_FIELD_CHANNEL_OBJECT, healer->GetGUID());
            healer->SetUInt32Value(UNIT_CHANNEL_SPELL, SPELL_SPIRIT_HEAL_CHANNEL);
            healer->SetFloatValue(UNIT_MOD_CAST_SPEED, 1.0f);
        }
    }
}

// ==================================================================================================
// 旧 `Event::SendScreenMessage(std::string, EventFactionId, bool)`(旧 Event.cpp:2169-2195)
// --------------------------------------------------------------------------------------------------
// 只发给**活动参与者**(`_PlayersMap`), 与 `BroadcastScreenMessage`(全服)区分开。
// ==================================================================================================
void CustomEvent::SendScreenMessage(std::string text, EventFactionId faction, bool onlydead)
{
    if (text.empty())
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                 nullptr, nullptr, text);

    for (auto itr = _PlayersMap.begin(); itr != _PlayersMap.end(); itr++)
    {
        if (Player* pl = ObjectAccessor::FindPlayerByLowGUID(itr->first))
        {
            if (!InEvent(pl))
                continue;

            if (faction == 0 || faction == GetEventFaction(pl))
            {
                if (pl->IsAlive() && onlydead)
                    continue;

                if (WorldSession* ss = pl->GetSession())
                    ss->SendPacket(&data);
            }
        }
    }
}

// ==================================================================================================
// 旧 `World::SendScreenMessage(std::string)`(旧 World.cpp 的自定义方法) —— 全服中央刷屏
// --------------------------------------------------------------------------------------------------
// 等价复刻: 组一个 `CHAT_MSG_RAID_BOSS_EMOTE / LANG_UNIVERSAL` 的聊天包, 空发送者, 全服广播。
// (与 mod-zh-chars Reincarnation 的 `BroadcastScreenMessage` 同一写法; 该模块也复刻了一份副本,
//  理由同上 —— 这是"旧核心全局工具的等价物", 不是跨模块业务接缝。)
// ==================================================================================================
void CustomEvent::BroadcastScreenMessage(std::string const& text) const
{
    if (text.empty())
        return;

    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                 static_cast<WorldObject const*>(nullptr),
                                 static_cast<WorldObject const*>(nullptr), text);
    sWorldSessionMgr->SendGlobalMessage(&data);
}

// ==================================================================================================
// 旧 `Player::_EventData` 的读写口 —— 见文件头"字段搬迁"
// ==================================================================================================
bool CustomEvent::InEvent(Player* player)
{
    if (!player)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _playerData.find(LowGuidOf(player));

    return itr != _playerData.end() && itr->second.FactionId != 0;
}

EventFactionId CustomEvent::GetEventFaction(Player* player)
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _playerData.find(LowGuidOf(player));

    return itr != _playerData.end() ? itr->second.FactionId : 0;
}

EventDataTemplate CustomEvent::GetEventData(Player* player)
{
    if (!player)
        return EventDataTemplate();

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _playerData.find(LowGuidOf(player));

    return itr != _playerData.end() ? itr->second : EventDataTemplate();
}

// 新架构新增(旧核心没有对应物): 玩家离线时把逐角色状态清掉。
//
// 为什么必须做: 旧核心 `_EventData` 挂在 Player 对象上, 对象销毁就自然消失; 本模块是
// "以 guidLow 为键的表" ⇒ 玩家下线后不清, 下一位拿到同一 guidLow 的玩家会**凭空继承**
// 上一份战绩/阵营(而且 `InEvent()` 会直接返回 true, 连活动都进不去)。
// 与 Challenge 序位 46 的 `_pendingLv`、ZoneAura 序位 21 的自管表同款处理。
//
// ⚠️ 这里**只清逐角色数据**, 不动 `_PlayersMap`(活动参与者名单): 旧核心玩家离线后仍在
//    `_PlayersMap` 里(靠 `FindPlayer` 返回 nullptr 自然跳过), 名单要到 `RewAndRest`
//    才整体清空 ⇒ 保持同一语义, 离线玩家不会从名单里"消失"掉。
void CustomEvent::OnPlayerLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);
    _playerData.erase(LowGuidOf(player));
}

// ==================================================================================================
// 旧 MainFunc.cpp 里硬编码的三处 case → 注册表(见 mod-zh-instance/features.txt 序位 47)
// --------------------------------------------------------------------------------------------------
//   旧 MainFunc.cpp:510   case MF_SHOW_ACTIVE_EVENTS   -> sMF->RegisterHandler(MF_SHOW_ACTIVE_EVENTS)
//   旧 MainFunc.cpp:338   case SENDER_CUSTOM_EVENT_ACTIVE(=9008)
//        `sEvent->AcceptInvitation(pl, action + 1000000); CloseMenu(pl); return;`
//   旧 MainFunc.cpp:342   case SENDER_CUSTOM_EVENT_DEACTIVE(=9009)
//        `sEvent->AddEventList(pl, obj); return;`
//
// ⚠️ 旧 `MainFunc::DoAction` 开头就 `ClearMenu(pl)`, 而新架构把"已注册的 sender"提到
//    **最前面**分发(还没清菜单) ⇒ 9008 这条必须自己补一次 `ClearMenu`,
//    否则旧菜单项会残留在面板上(与序位 39/40/41/42 同款处理)。
//    9009 那条**不需要**补: `AddEventList` 自己第一行就 `ClearGossipMenuFor(player)`,
//    且它的语义就是"重新下发整张列表"(旧核心同样如此)。
// ==================================================================================================
void CustomEvent::RegisterToMainFunc()
{
    sMF->RegisterHandler(MF_SHOW_ACTIVE_EVENTS, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sEvent->AddEventList(pl, obj);
    }, "活动列表");

    sMF->RegisterSender(SENDER_CUSTOM_EVENT_ACTIVE, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 action)
    {
        sMF->ClearMenu(pl);
        sEvent->AcceptInvitation(pl, action + 1000000);
        sMF->CloseMenu(pl);
    }, "活动列表");

    sMF->RegisterSender(SENDER_CUSTOM_EVENT_DEACTIVE, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sEvent->AddEventList(pl, obj);
    }, "活动列表");
}
