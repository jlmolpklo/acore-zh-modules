// ==================================================================================================
// mod-zh-instance / B5 · 序位 47 CustomEvent(活动框架) —— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/Event.h(314 行)+
//             Event.cpp(2195 行); 数据库侧 10 张 `_事件*` 表(见 features.txt 序位 47)。
//
// ★ 旧核心的 "Player 自定义字段" 全部改本模块自管(见 .cpp 顶部说明):
//     `Player::_EventData`(EventId/FactionName/FactionId/Kills/Killeds/Damage/Heal)
//     以及 `Player::InEvent() / GetEventFaction() / GetEventData() / InitEventData() /
//     EventRest() / UpdateEventDamage|Heal|Kills|Killeds()`
//   ⇒ 本模块的 `_playerData` 一张表(逐角色, 带 `_stateMutex`)。
//
// ★ 旧 `Event` 类(含 `_Map` / `_Phase` / `_WorldStateVec` / `_SpawnVec` 等)在本模块内
//   仍是**单例 + 全局可变状态**。旧核心无锁(单线程假设), 新核心 `MapUpdater` 是并行的
//   ⇒ 所有对外入口统一用 `_stateMutex`(recursive)保护, 理由见 .cpp 顶部"线程安全"节。
//
// ★ 旧 `Event.h` 里三处**死代码**, 本序位逐条记录在 features.txt, 未迁移:
//     ① `Event::Leave(Player*)` —— 只有声明, 全核心无定义、无调用;
//     ② `Event::LoadPos()` + 全局 `extern PosMap` —— 同 `_模板_坐标` 已由 B1 mod-zh-framework
//        序位 12 统一装载(`sCustomScript->GetCoord()`), 本模块不重复读(见 .cpp 顶部);
//     ③ `EventListTemplate` / `EventListMap` —— 只有声明, 从不被写入、也从不被读取。
// ==================================================================================================

#ifndef MODZH_INSTANCE_CUSTOMEVENT_H__
#define MODZH_INSTANCE_CUSTOMEVENT_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"
#include "SharedDefines.h"

class Creature;
class GameObject;
class Map;
class Object;
class Player;
class Unit;

// --------------------------------------------------------------------------------------------------
// 旧 Event.h:1-27 的事件 ID 常量(逐字保留)
//
// ⚠️ 旧核心把"抢答 / 假人"三类事件也塞在 `Event::Start/Stop` 里转发给
//    `sQuickResponse` / `sFakePlayers`(属其它序位)。新架构下这两个模块**各自订阅
//    `GameEventScript::OnStart/OnStop`** 即可, 本模块不再转发(避免跨模块 #include)。
//    常量保留只为逐字对照。
// ⚠️ `UKBG_EVENT_ID` / `NARROW_EVENT_ID` / `BGIC_EVENT_ID` 旧值都是 **0**(= 线上未启用),
//    逐字保留 ⇒ `Valid()` 恒 false、`InitParams()` 首行 return, 三个子功能行为等价于关闭态。
// --------------------------------------------------------------------------------------------------
#define EVENT_ID_QUICK_RESPONSE                 70
#define EVENT_ID_FAKE_PLAYER_UPDATE_ZONE_ID     71
#define EVENT_ID_FAKE_PLAYER_LOGIN_OR_LOGOUT    72
#define EVENT_ID_FAKE_PLAYER_LEVEL_UP           73

// 大逃杀 / 死亡寻宝
#define UKBG_EVENT_ID               0
#define UKBG_LENGTH                 18000
#define UKBG_H_REWID                32
#define UKBG_M_REWID                33
#define UKBG_L_REWID                33

// 狭路相逢
#define NARROW_EVENT_ID             0
#define NARROW_EVENT_DEFENSE_POSID  2
#define NARROW_EVENT_OFFENSE_POSID  3
#define NARROW_EVENT_DEBUFF_ID      60001

// 吃鸡战场
#define BGIC_EVENT_ID           0
#define BGIC_EVENT_MAP          628
#define BGIC_SSS_REWARD_ID      1
#define BGIC_REWARD_ID          2
#define BGIC_DISPLAY_MAX        10
#define BGIC_STOP_KILLS         50

// --------------------------------------------------------------------------------------------------
// MainFunc 发送器编号 —— 逐字取自旧 FunctionCollection.h:10-11
// (`SENDER_CUSTOM_EVENT_ACTIVE 9008` / `SENDER_CUSTOM_EVENT_DEACTIVE 9009`)。
// 与 mod-zh-chars 的 Rank(9001)/Skill(7777)、本模块 ResetInstance(8888)同款: 模块自带常量,
// 不再依赖旧全局头。
// --------------------------------------------------------------------------------------------------
static constexpr uint32 SENDER_CUSTOM_EVENT_ACTIVE   = 9008;
static constexpr uint32 SENDER_CUSTOM_EVENT_DEACTIVE = 9009;

using EventFactionId = uint32;

// 旧 Player.h:1273 `struct EventDataTemplate`(逐字保留字段名与顺序)
struct EventDataTemplate
{
    uint32          EventId{0};
    std::string     FactionName;
    EventFactionId  FactionId{0};
    uint32          Kills{0};
    uint32          Killeds{0};
    float           Damage{0.0f};
    float           Heal{0.0f};
};

enum GroupTypes
{
    C_GT_ONE_ALL,
    C_GT_ONE_A,
    C_GT_ONE_H,
    C_GT_RANDOM_A_H,
    C_GT_RANDOM_PLAYER,
};

enum RejoinTypes
{
    C_RT_BANED,
    C_RT_KEEP_GROUP,
    C_RT_REDIS_GROUP,
};

enum EventTypes
{
    C_ET_NONE,
    C_ET_WS,
    C_ET_AB,
    C_ET_EY,
    C_ET_SA,
    C_ET_AV,
    C_ET_IC,
    C_ET_TELE,
    C_ET_LINE,
    C_ET_FACTION,
    C_ET_GUILD,
    C_ET_SINGLE,
};

struct EventPhaseFactionTemplate
{
    uint8       Phase{0};
    uint32      Faction{0};
    uint32      GraveyardPos{0};
    uint32      GraveyardSafe{0};
    uint32      GraveyardHealer{0};
    uint32      StopTelePos{0};
    uint32      StopPlayerKills{0};
    uint32      StopPlayerKilleds{0};
    std::string GraveyardSafeNotice;
    std::string StopNotice;
};

struct EventPhaseTemplate
{
    uint8 Phase{0};
    int64 StopGUID{0};
};

#define ALT_GUID_MAX 5

struct EventAltTemplate
{
    int64       GUID{0};
    uint32      AltFlag{0};
    std::string NoticeText;
    int64       TargetEntry[ALT_GUID_MAX] = { };
    uint32      TargetCount[ALT_GUID_MAX] = { };
    uint32      TargetKillCount[ALT_GUID_MAX] = { };
};

struct EventAltFactionTemplate
{
    int64           GUID{0};
    EventFactionId  Faction{0};
    uint32          Kills{0};
    uint32          Killeds{0};
};

struct EventStopTemplate
{
    EventFactionId  Faction{0};
    TypeID          StopType{TYPEID_UNIT};
    uint32          Param{0};
    uint32          Weight{0};
};

struct EventKillInfoTemplate
{
    uint32 Kills{0};
    uint32 Killeds{0};
};

#define WORLDSTATE_ENTRY_MAX 3

struct EventWorldStateTemplate
{
    uint32      ID{0};
    int32       InitValue{0};
    int64       Entry[WORLDSTATE_ENTRY_MAX] = { };
    int32       Step[WORLDSTATE_ENTRY_MAX] = { };
    int32       NoticeValue{0};
    std::string Notice;
};

struct EventWorldStateFactionTemplate
{
    uint32      ID{0};
    uint32      Faction{0};
    bool        Kill{false};
    int32       Step{0};
    int32       NoticeValue{0};
    std::string Notice;
};

#define MAX_SPAWNNOTICE_COUNT 3

struct EventSpawnTemplate
{
    int64       Entry{0};
    uint32      Phase{0};
    uint32      SpawnTime{0};
    uint32      PosId{0};
    uint32      Duration{0};
    uint32      NoticeTime[MAX_SPAWNNOTICE_COUNT] = { };
    std::string SpawnNotice[MAX_SPAWNNOTICE_COUNT];
};

// 旧 `EventListTemplate` / `EventListMap` 在旧核心从不被写入/读取(纯死代码) ⇒ 不迁移, 见文件头。

class CustomEvent
{
public:
    static CustomEvent* instance()
    {
        static CustomEvent instance;
        return &instance;
    }

public:
    // ---- 生命周期 ----
    void Reset();
    void InitParams(uint32 eventId);

    // ---- 由 GameEventScript 钩子驱动 ----
    void Start(uint32 eventId);
    void Stop(uint32 eventId);

    // ---- 由 PlayerScript / UnitScript / AllMapScript 钩子驱动 ----
    bool AcceptInvitation(Player* player, uint32 menuId);
    bool CanRew(Player* pl);
    void Update(Map* map, uint32 diff);
    void UpdateRevive(uint32 diff);
    void UpdateSafe(uint32 diff);
    void UpdateSpawn(uint32 diff);
    void UpdateActive(Object* obj, bool kill = false);
    void UpdatePhase(Object* obj, bool kill = false);
    void UpdateWorldState(uint32 ID, uint32 value);
    void InitWorldState();
    void UpdateWorldState(Object* obj, bool kill = false);
    void Process(Object* obj);
    bool DiedTele(Player* player);
    void SummonSoulHealer();
    void AddEventList(Player* player, Object* obj);
    void SendScreenMessage(std::string text, EventFactionId faction = 0, bool onlydead = false);
    // 旧 `World::SendScreenMessage(text)`(旧 World.cpp) —— 全服中央刷屏。
    // 与 `SendScreenMessage`(只发给活动参与者) 是两个不同的东西, 不要混用。
    void BroadcastScreenMessage(std::string const& text) const;

    // ---- 内部动作(旧同名) ----
    int32 GetWeightLeft(EventFactionId faction);
    float GetDistance(Player* player, uint32 pos);
    void Tele(Player* player, uint32 pos);
    void TeleToGraveyard(Player* player);
    void ReviveAll(bool start);
    void StartCall();
    void RewAndRest();
    void Join(Player* pl);
    EventFactionId Subgroup(Player* pl);
    uint32 GetFactionMembers(EventFactionId faction);
    bool IpCheck(Player* player);

    int32 GetZoneId() { return _ZoneId; }
    // 旧 `PosMap`(`_模板_坐标` 的内存副本)在新架构里由 B1 mod-zh-framework 序位 12 统一装载,
    // 对外接口 `sCustomScript->GetCoord(coordId, CoordTemplate&)` ⇒ 本模块**不重复装载**。
    // 旧 `Event::GetTelePos()` 因此改成薄封装(旧语义: 查不到就保持传入值不变)。
    void GetTelePos(uint32 posId, uint32& map, float& x, float& y, float& z, float& o);

    // 旧 `Event::Valid()`: `_EventId == 0 || _EventType < C_ET_LINE || _EventId == BGIC_EVENT_ID` ⇒ false
    bool Valid() { return !(_EventId == 0 || _EventType < C_ET_LINE || _EventId == BGIC_EVENT_ID); }

    // ---- 旧 `Player::_EventData` 的替代物(逐角色, 模块自管, 全部带锁) ----
    bool              InEvent(Player* player);
    EventFactionId    GetEventFaction(Player* player);
    EventDataTemplate GetEventData(Player* player);
    void              InitEventData(Player* player, uint32 eventId, EventFactionId factionId,
                                    std::string const& factionName);
    void              EventRest(Player* player);

    // ---- 旧 `Player::UpdateEvent*` 的替代物(供 UnitScript 的 OnDamage/OnHeal 与击杀钩子调用) ----
    void UpdateEventDamage(Player* player, Unit* target, float damage);
    void UpdateEventHeal(Player* player, Unit* target, float heal);
    void UpdateEventKills(Player* player, Unit* target);
    void UpdateEventKilleds(Player* player, Unit* target);
    void UpdateKillInfo(Player* player, bool kill);

    // 新架构新增(旧核心没有对应物): 玩家登出时清掉逐角色状态。
    // 旧 `_EventData` 挂在 Player 对象上, 对象销毁即消失; 本模块是"以 guidLow 为键的表",
    // 不清就会让下一位拿到同一 guidLow 的玩家凭空继承上一份战绩/阵营。
    // 由 `CustomEventHooks.cpp` 的 `PLAYERHOOK_ON_LOGOUT` 调用。
    void OnPlayerLogout(Player* player);

    // ---- MainFunc 注册(序位 47 专属落点) ----
    void RegisterToMainFunc();

public:
    // ⚠️ 下面两个内联取值口**不自带锁**: 它们都假设调用方已经持有 `_stateMutex`
    //    (本模块内所有调用点都满足 —— 要么在 `CustomEvent::` 方法体里, 要么在该类的钩子
    //    入口方法里; 见 .cpp 的"线程安全"说明)。**不要在类外直接调用**。
    uint32 GetPhaseGraveyardPos(EventFactionId faction)
    {
        for (auto itr = _PhaseFactionVec.begin(); itr != _PhaseFactionVec.end(); itr++)
            if (itr->Faction == faction && itr->Phase == _Phase)
                return itr->GraveyardPos;

        return 0;
    }

    void GetKillInfo(EventFactionId faction, uint32& Kills, uint32& Killeds)
    {
        auto itr = _KillInfoMap.find(faction);
        if (itr != _KillInfoMap.end())
        {
            Kills = itr->second.Kills;
            Killeds = itr->second.Killeds;
        }
    }

private:
    CustomEvent() = default;
    ~CustomEvent() = default;
    CustomEvent(CustomEvent const&) = delete;
    CustomEvent& operator=(CustomEvent const&) = delete;

    /*_事件*/
    uint32          _EventId{0};
    std::string     _EventName;
    EventTypes      _EventType{C_ET_NONE};
    GroupTypes      _GroupType{C_GT_RANDOM_PLAYER};
    RejoinTypes     _RejoinType{C_RT_REDIS_GROUP};
    std::string     _NoticeText;
    std::string     _GossipText;
    int32           _ZoneId{0};
    Map*            _Map{nullptr};
    uint8           _Phase{1};
    bool            _RandomAH{false};
    uint32          _WinRewId{0};
    uint32          _LosRewId{0};
    uint32          _DamageForRew{0};
    uint32          _HealForRew{0};
    uint32          _KillsForRew{0};
    uint32          _KilledForRew{0};

    // Start
    std::unordered_map<EventFactionId, std::string> _FactionNameMap;
    std::unordered_map<EventFactionId, uint32>      _StartPosMap;
    std::unordered_map<EventFactionId, uint32>      _StopPosMap;
    std::unordered_map<uint32, EventFactionId>      _GroupMap;
    std::vector<EventFactionId>                     _FactionVec;
    std::unordered_map<uint32, EventFactionId>      _PlayersMap;
    std::unordered_map<EventFactionId, EventKillInfoTemplate> _KillInfoMap;

    // Stop
    std::vector<EventStopTemplate> _StopVec;

    // Alt
    std::vector<EventAltTemplate>        _AltVec;
    std::vector<EventAltFactionTemplate> _AltFactionVec;
    std::vector<int64>                   _AltedVec;

    // Phase
    std::vector<EventPhaseFactionTemplate> _PhaseFactionVec;
    std::vector<EventPhaseTemplate>        _PhaseVec;
    // Healer
    std::unordered_map<EventFactionId, ObjectGuid> _HealerMap;

    // WorldState
    std::vector<EventWorldStateTemplate>        _WorldStateVec;
    std::vector<EventWorldStateFactionTemplate> _WorldStateFactionVec;

    // Spawn
    std::vector<EventSpawnTemplate> _SpawnVec;
    uint32                          _UpdateSpawnTimer{0};

    uint32          _UpdateSafeTimer{0};
    uint32          _UpdateReviveTimer{0};
    bool            _SoulVisual{false};

    bool            _DelayStartCall{false};
    bool            _DelayStopCall{false};
    uint32          _UpdateDelayNotice{0};
    EventFactionId  _WinFaction{0};

    // ---- 旧 `Player::_EventData` 的替代物(guidLow 索引) ----
    std::unordered_map<uint32, EventDataTemplate> _playerData;

    // 旧核心完全没有锁(单线程假设)。新核心 `MapUpdater` 并行跑 `Map::Update`,
    // 而本类的方法互相调用(如 `UpdateWorldState(obj)` 内调 `UpdateWorldState(ID, value)`,
    // `SendScreenMessage` 在遍历 `_PlayersMap` 时被调) ⇒ 用 recursive_mutex,
    // 只保证"单次调用内部看到的表是自洽的", 不试图把跨调用的事务串起来(与旧行为一致)。
    mutable std::recursive_mutex _stateMutex;
};

#define sEvent CustomEvent::instance()

#endif // MODZH_INSTANCE_CUSTOMEVENT_H__
