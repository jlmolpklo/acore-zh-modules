// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-3 ArenaDuel(竞技场擂台赛) —— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/ArenaDuel/ArenaDuel.h(116 行)
//             + ArenaDuel.cpp(756 行), 实测活行 95 + 615 = 710。
//
// ★★ 与 47b-2 的两个组件**不同**, 本组件在旧核心是**真实启用的**(逐入口看守卫的结论):
//   ① 报名入口: 旧 `MiscHandler.cpp:118` 的**早派发** `sEvent->AcceptInvitation(GetPlayer(), menuId)`
//      在 `eventId == ARENA_DUEL_SIGNUP_EVENT_ID(100)` 时走 ArenaDuel 分支 —— 100 能穿过
//      `IsActiveEvent`(`game_event` 表里配了 id=100 即可) ⇒ **可达**;
//   ② 开始入口: 旧 `Event.cpp:1100` `sArenaDuel->SetState(ARENA_DUEL_STATE_START)`
//      (eventId == 101) ⇒ **可达**;
//   ③ 逐图 tick: 旧 `Map.cpp:883` `sArenaDuel->Update(this, t_diff)` —— 在 `Map::Update` 里
//      **无条件**调用(不像 `sEvent->Update` 那样先判活动) ⇒ **必然执行**;
//   ④ NPC 入口: `CreatureScript("ArenaDuelCreatureScript")` 由线上 `creature_template.ScriptName`
//      绑定 ⇒ 有该 NPC 就会走。
//   ⇒ 本组件的每一处 API 都必须按"线上在跑"对待, 与 BattleIC / UnknownBG 的"关闭态"处置
//     完全不同。
//
// --------------------------------------------------------------------------------------------------
// ★ 本组件**唯一**的关闭态: 下注(赌博)子系统
//   旧 `ArenaDuel.h:26` `#define ARENA_DUEL_GAMBLE_ENABLE false`(编译期常量) ⇒
//   `Update()` 的 SELECT 分支永远走 `else SetState(ARENA_DUEL_STATE_DUEL)`
//   ⇒ `ARENA_DUEL_STATE_GAMBLE` **不可达** ⇒ `PopGamble()` 永不执行
//   ⇒ `menuId 7779`(`ARENA_DUEL_GAMBLE_MENU_ID`)永不出现 ⇒ 下注回执
//   (`OnPlayerGossipSelectCode`)与 `AreaDuelGambleMap` 的写入**都不可达**。
//   ⇒ `EndGamble()` 虽被 `EndDuel()` 无条件调用, 但表恒空 ⇒ 首行 `total == 0` 即 return。
//   ⚠️ 该子系统还依赖**积分**(经济域, 本序位落地时仍未迁移) ⇒ 见 .cpp 的 [不可表达 1]。
//   ⇒ 处置: 逐字保留(含那个 `false` 开关), 并在 .cpp 里就地标注不可达链路与前置条件。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心的侵入面 → 本模块落点
//   [钩子] 旧 `Map.cpp:883`  `sArenaDuel->Update(this, t_diff)`  → `AllMapScript::OnMapUpdate`
//   [钩子] 旧 `ArenaDuel.cpp:663` `ArenaDuelPlayerScript::OnDuelEnd`      → `OnPlayerDuelEnd`
//   [钩子] 旧 `ArenaDuel.cpp:674` `ArenaDuelPlayerScript::OnGossipSelectCode`
//                                                            → `OnPlayerGossipSelectCode`
//   [脚本] 旧 `ArenaDuel.cpp:703` `CreatureScript("ArenaDuelCreatureScript")`
//                                                    → `CreatureScript`(脚本名**逐字保留**)
//   [接缝] 旧 `Event.cpp:864-875`(报名) / `:1098-1102`(开始) → `CustomEvent::AcceptInvitation`/`Start`
//   [装载] 旧 `DataLoader.cpp:285` `sArenaDuel->Load()` → `WorldScript::OnLoadCustomDatabaseTable`
//
// --------------------------------------------------------------------------------------------------
// ★ 数据表: 角色库 `characters_arena_duel`(英文名, 存量表)
//   旧核心只用 PreparedStatement 读写它(旧 `CharacterDatabase.cpp:598-599` 的
//   `CHAR_REP_ARENA_DUEL` / `CHAR_DEL_ARENA_DUEL`), 全仓**无 DDL** ⇒ 与序位 32
//   `character_custom_skill` / 37 `character_recruit` / 40 `account_rank` 同类:
//     **沿用英文表名与英文列名、零数据迁移**; DDL 由本模块 SQL `mod_zh_instance_characters.sql`
//     提供(2026-09-21 由 verify_exempt 改判为建表 —— 全新安装开服会报 [1146])。
//   新核心已无这两个 PreparedStatement 枚举(已 grep 确认) ⇒ 改走
//   `CharacterDatabase.Query` / `CharacterDatabase.Execute` 的裸 SQL。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心的 2 个**文件级全局量**收进单例成员(与 47b-2 UnknownBG 的处置一致):
//     `std::map<uint32, ArenaDuelTemplate> ArenaDuelMap`       → `_signupMap`
//     `std::unordered_map<uint64, int64> AreaDuelGambleMap`    → `_gambleMap`
//   理由: 旧核心把它们暴露成全局符号, 于是 `Event.cpp`(报名分支)与 `ArenaDuel.cpp`(业务)
//   各自**无锁**读写同一张表 —— 新架构下 `Update()` 跑在地图 worker 线程、
//   `AcceptInvitation()` 跑在世界会话线程 ⇒ 对 `std::map` 的并发读写是**真 UB**。
//   收进成员 + 统一走 `_stateMutex` 之后, 跨组件访问改由本类的
//   `IsSignupOpen()` / `IsSignedUp()` / `SignupIfAbsent()` 三个持锁口完成
//   (`CustomEvent::AcceptInvitation` 与 `ArenaDuelCreatureScript` 已改用它们)。
// ==================================================================================================

#ifndef MODZH_INSTANCE_ARENADUEL_H__
#define MODZH_INSTANCE_ARENADUEL_H__

#include <map>
#include <mutex>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Map;
class Player;

// --------------------------------------------------------------------------------------------------
// 旧 `ArenaDuel.h:1-26` 的常量(逐字保留宏名与数值)
//
// ⚠️ `ARENA_DUEL_GAMBLE_ENABLE` 是**编译期开关**, 旧核心把它写死为 false ⇒ 下注子系统不可达
//    (见文件头)。**本序位不把它改成 true** —— 下注的积分读写属未迁移的经济域, 一旦打开就是
//    "下注不扣积分"的静默错误行为。要打开必须先补回 `ArenaDuel.cpp` 的 [不可表达 1]。
// --------------------------------------------------------------------------------------------------
#define ARENA_DUEL_START_EVENT_ID               101
#define ARENA_DUEL_SIGNUP_EVENT_ID              100
#define ARENA_DUEL_PILLAR_ENTRY                 194587
#define ARENA_DUEL_EYE_ENTRY                    184663
#define ARENA_DUEL_MAP                          0
#define ARENA_DUEL_AREA_IN                      2177
#define ARENA_DUEL_AREA_OUT                     1741
#define ARENA_DUEL_WAIT_SECS                    10
#define ARENA_DUEL_REW_INTERVALS                60 * IN_MILLISECONDS
#define ARENA_DUEL_GAMBLE_TIME                  15 * IN_MILLISECONDS
#define ARENA_DUEL_SIGNUP_REQ_ID                1001        //_req 报名需求
#define ARENA_DUEL_PERMIN_REW_ID                1000        //_rew 每分钟奖励
#define ARENA_DUEL_END_REW_ID                   1001        //_rew 活动结束每人奖励
#define ARENA_DUEL_WIN_REW_ID                   1002        //_rew 决斗获胜奖励
#define ARENA_DUEL_LOS_REW_ID                   1003        //_rew 决斗失败奖励
#define ARENA_DUEL_CHAMPION_REW_ID              1004        //_rew 冠军奖励
#define ARENA_DUEL_LOSER_SPELL                  80900       //失败者技能
#define ARENA_DUEL_CHAMPION_SPELL               80901       //最终胜利者技能
#define ARENA_DUEL_IN_GOB                       700001      //结束中间宝箱
#define ARENA_DUEL_SEC_DEBUFF                   2000021     //每秒叠BUFF
#define ARENA_DUEL_FLAG_1                       2000022     //红队
#define ARENA_DUEL_FLAG_2                       2000023     //蓝队
#define ARENA_DUEL_FREEZE_DEBUFF                2000024     //玩家冻结
#define ARENA_DUEL_GAMBLE_MENU_ID               7779

#define ARENA_DUEL_GAMBLE_ENABLE                false

// 旧 `ArenaDuel.h:28-32`。两个字段在旧核心的每个构造点都被显式赋值(已逐处核对), 这里仍补上
// 默认值: 本结构是**按值 push/insert 进容器的 POD**, 少赋一个字段就是未初始化读(UB),
// 默认值让"将来新增字段忘了赋值"不会静默变成随机值。
struct ArenaDuelTemplate
{
    bool   selected{false};
    uint32 winNum{0};
};

// 旧 `ArenaDuel.h:36-45`
enum ArenaDuelStates
{
    ARENA_DUEL_STATE_SIGNUP,
    ARENA_DUEL_STATE_START,
    ARENA_DUEL_STATE_SELECT,
    ARENA_DUEL_STATE_GAMBLE,
    ARENA_DUEL_STATE_DUEL,
    ARENA_DUEL_STATE_WAIT,
    ARENA_DUEL_STATE_END,
};

// 旧 `ArenaDuel.h:47-51`
enum ArenaDuelGroupType
{
    ARENA_DUEL_GROUP_RED,
    ARENA_DUEL_GROUP_BLUE,
};

// 旧 `ArenaDuel.h:55-113`
class ArenaDuel
{
public:
    static ArenaDuel* instance()
    {
        static ArenaDuel instance;
        return &instance;
    }

public:
    void Load();
    void Signup(Player* pl);
    void Save(Player* pl);

    void SetState(ArenaDuelStates state);
    ArenaDuelStates GetState() const;

    void Update(Map* map, uint32 diff);

    void TelePortAll();
    void TelePort(Player* pl);
    void TeleportDueler();

    bool HasDueler();
    bool CheckDueler(Player* dueler) const;
    Player* GenerateDueler();
    void StartDuel();
    void EndDuel(Player* winner, Player* loser);

    bool IsDueler(Player* pl) const;

    void TogglePillar(Map* map);

    void InitPlayer(Player* pl);

    void PopGamble();
    void CloseGamble();
    void EndGamble(bool redwin);

    // ---- 新架构新增(取代其它组件对旧全局表的直接访问; 三者都持锁) ----
    // 旧 `Event.cpp:866` 的 `sArenaDuel->GetState() == ARENA_DUEL_STATE_SIGNUP`
    bool IsSignupOpen() const;
    // 旧 `ArenaDuel.cpp:715` 的 `ArenaDuelMap.find(pl->GetGUIDLow()) != end()`
    bool IsSignedUp(Player* pl) const;
    // 旧 `Event.cpp:868-870` 的 `if (find == end()) sArenaDuel->Signup(player);`
    // (拆成"查 + 插"两步在跨线程下会与 `Update()` 的遍历竞争 ⇒ 合成一个持锁口)
    void SignupIfAbsent(Player* pl);

private:
    ArenaDuel() = default;
    ~ArenaDuel() = default;
    ArenaDuel(ArenaDuel const&) = delete;
    ArenaDuel& operator=(ArenaDuel const&) = delete;

    // 旧 `_DUELER_1` / `_DUELER_2` 的**用时解析**(见 .cpp 的 [已修复缺陷 2])。
    // 返回 nullptr = 没人在决斗 / 已下线(旧核心这里是个可能悬垂的裸指针)。
    Player* GetDueler1() const;
    Player* GetDueler2() const;
    void    SetDueler1(Player* pl);
    void    SetDueler2(Player* pl);

    // 旧 `ArenaDuelMap` / `AreaDuelGambleMap`(见文件头"2 个文件级全局量")。
    std::map<uint32, ArenaDuelTemplate>   _signupMap;
    std::unordered_map<uint64, int64>     _gambleMap;

    // ★ 已修复的旧核心缺陷 (1): 旧核心这 11 个成员**全部没有初值**(`ArenaDuel` 没有构造函数,
    //   单例是函数内 `static` ⇒ 静态存储期 ⇒ 零初始化只对 `static` 对象成立, 而这里成员是
    //   **类成员**, 走的是默认初始化 ⇒ `_State` / `_DUELER_1` / `_DUELER_2` 等全是**不确定值**)。
    //   后果: 第一个 tick 的 `Update()` 就会读 `GetState()` 的随机值, 一旦命中
    //   `ARENA_DUEL_STATE_END` 分支就会拿随机指针去 `CheckDueler(_DUELER_1)` ⇒ 解引用野指针崩服。
    //   修复: 全部给出与旧核心"语义上的初始状态"一致的初值。
    ObjectGuid      _dueler1;                                   // 旧 `Player* _DUELER_1`
    ObjectGuid      _dueler2;                                   // 旧 `Player* _DUELER_2`
    ArenaDuelStates _state{ARENA_DUEL_STATE_SIGNUP};
    uint32          _rewTimer{0};
    uint32          _duelTimer{0};
    uint32          _duelSecs{0};
    uint32          _waitTimer{0};
    uint32          _waitSecs{ARENA_DUEL_WAIT_SECS};
    uint32          _areaCheckTimer{0};
    uint32          _pillarTimer{0};
    // ★ 已修复(2026-09-19 编译反馈): 旧核心这里是 `uint64 _DUEL_PILLAR[4]`(旧 ObjectGuid 可隐式转
    //   `uint64`)⇒ 原样搬成 `uint64` 会连锁报错: `.Clear()` 不存在(C2228)、
    //   `map->GetGameObject(uint64)` 转不成 `const ObjectGuid&`(C2664)、`= go->GetGUID()` 转不回
    //   `uint64`(C2440)。新核心的 `ObjectGuid` 本身就是 GUID 的载体 ⇒ 直接用它, 与上面的
    //   `_dueler1` / `_dueler2` 一致; `{}` 会走 `ObjectGuid()`(`_guid{0}`)⇒ 与旧 `{0,0,0,0}` 等价。
    ObjectGuid      _pillar[4]{};
    uint32          _gambleTimer{0};

    // 线程安全: 本类的状态被三类线程触碰 ——
    //   `AllMapScript::OnMapUpdate`(逐图 worker 线程, N 张图并行)、
    //   `PlayerScript::OnPlayerDuelEnd` / `OnPlayerGossipSelectCode`(战斗线程 / 世界会话线程)、
    //   `CreatureScript::OnGossipHello`(世界会话线程)、`WorldScript` 装载(启动期单线程)。
    //   且本类方法互相调用(`Signup`→`Save`、`EndDuel`→`SetState`/`CloseGamble`/`EndGamble`、
    //   `Update`→`SetState`→`PopGamble`)⇒ 按"加锁选型数边"的判据(≥1 条边)用
    //   `std::recursive_mutex`, 与 47a / 47b-1 / 47b-2 一致。
    //   ⚠️ 锁序: 只有 `CustomEvent::AcceptInvitation`(持 CustomEvent 的锁)会调本类的持锁口,
    //      而本类**从不**回调 CustomEvent ⇒ 无环, 不会死锁。
    mutable std::recursive_mutex _stateMutex;
};

#define sArenaDuel ArenaDuel::instance()

#endif // MODZH_INSTANCE_ARENADUEL_H__
