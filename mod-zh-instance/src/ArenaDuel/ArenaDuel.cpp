// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-3 ArenaDuel(竞技场擂台赛) —— 业务层
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/ArenaDuel/ArenaDuel.cpp(756 行)
//             实测活行 615。
// 逐字复刻范围: `ArenaDuel` 单例的全部方法 + 3 张坐标表。两个脚本类(PlayerScript /
//              CreatureScript)与 4 个钩子落点见 ArenaDuelHooks.cpp。
//
// --------------------------------------------------------------------------------------------------
// 旧实现 → 新实现 的**逐条差异**(每一条都在代码里就地注明, 这里是索引)
//
//  | # | 旧核心写法 | 新写法 | 性质 |
//  |---|-----------|--------|------|
//  | 1 | sWorld->SendScreenMessage(text) | 本文件 BroadcastScreenMessage | 等价 |
//  | 2 | pl->GetSession()->SendNotification("...") | ChatHandler(session).SendNotification("{}", ...) | 等价 |
//  | 3 | SendAreaTriggerMessage("...%u...%s") | SendAreaTriggerMessage("...{}...", args) | 等价 |
//  | 4 | CharacterDatabase.PQuery(...) | CharacterDatabase.Query(...) | API 改名 |
//  | 5 | CHAR_REP/DEL_ARENA_DUEL 枚举 | 裸 SQL(新核心无这两个枚举) | ★ 见 [数据表] |
//  | 6 | sWorld->GetAllSessions() | sWorldSessionMgr->GetAllSessions() | API 改名 |
//  | 7 | ObjectAccessor::FindPlayerInOrOutOfWorld(low) | ObjectAccessor::FindConnectedPlayer(guid) | 等价(见 [判据]) |
//  | 8 | sObjectMgr->GenerateLowGuid(...) | map->GenerateLowGuid<HighGuid::GameObject>() | API 改名 |
//  | 9 | Player* _DUELER_1/_DUELER_2(裸指针长期持有) | ObjectGuid + 用时解析 | ★ 缺陷修复 (2) |
//  | 10 | DuelInfo* duel = new DuelInfo; | std::make_unique<DuelInfo>(...) | 见 [DuelInfo] |
//  | 11 | ADD_GOSSIP_ITEM* 五宏 / SEND_GOSSIP_MENU | AddGossipItemFor / SendGossipMenuFor | 等价 |
//  | 12 | CLOSE_GOSSIP_MENU | CloseGossipMenuFor | 等价 |
//  | 13 | sGameEventMgr->StopEvent(id, false, true) | sGameEventMgr->StopEvent(uint16(id), false) | ★ 已知差异 1 |
//  | 14 | sCF->GetTokenAmount / UpdateTokenAmount | **不迁移** | ★ [不可表达 1] |
//
// --------------------------------------------------------------------------------------------------
// [判据] 为什么 `FindPlayerInOrOutOfWorld` 的等价物是 `FindConnectedPlayer`
//
//   新核心 `ObjectAccessor` 的三个口实现不同(ObjectAccessor.cpp:245-260):
//     `FindPlayer(guid)`          = `HashMapHolder<Player>::Find(guid)` 之后**再判 `IsInWorld()`**;
//     `FindConnectedPlayer(guid)` = **纯** `HashMapHolder<Player>::Find(guid)`;
//     `FindPlayerByLowGUID(low)`  = 转 GUID 后调 `FindPlayer`。
//   旧 `FindPlayerInOrOutOfWorld` 的语义是"在或不在世界都给我" ⇒ 只有 `FindConnectedPlayer` 对应。
//   (本序位**不**用 `FindPlayer`: 那会额外收窄掉"正在传送/刚登录尚未入世界"的玩家,
//    而 `TelePortAll()` / `GenerateDueler()` / `HasDueler()` 三处都需要那种玩家。)
//
// --------------------------------------------------------------------------------------------------
// [DuelInfo] 新核心的 `DuelInfo` 是**完全不同的结构**, 必须逐字段重映射
//
//   旧 `Player.h:317-328`(POD, 默认构造后逐字段赋值):
//       Player* initiator; Player* opponent; time_t startTimer; time_t startTime;
//       time_t outOfBound; bool isMounted; bool istop;
//   新 `Player.h:363-373`(有构造、成员 const):
//       DuelInfo(Player* opponent, Player* initiator, bool isMounted);
//       Player* const Opponent; Player* const Initiator; bool const IsMounted;
//       DuelState State = DUEL_STATE_CHALLENGED; time_t StartTime = 0; time_t OutOfBoundsTime = 0;
//   映射(逐字段对照旧 `StartDuel()` 的两段赋值):
//       旧 `duel->initiator = _DUELER_1` + `duel->opponent = _DUELER_2` + `isMounted = false`
//         ⇒ `std::make_unique<DuelInfo>(/*opponent=*/d2, /*initiator=*/d1, false)`
//       旧 `duel2->initiator = _DUELER_1` + `duel2->opponent = _DUELER_1` + `isMounted = false`
//         ⇒ `std::make_unique<DuelInfo>(/*opponent=*/d1, /*initiator=*/d1, false)`
//       (注意第二段旧代码的 `opponent` 就是 `_DUELER_1` —— 那是**对的**: `Opponent` 是
//        "持有这份 DuelInfo 的玩家的对手", 对 d2 而言对手就是 d1。不是笔误, 逐字保留。)
//   旧 `startTime = 0` / `startTimer = 0`:
//       `StartTime` 的默认值就是 0 ⇒ 不用写。
//       `startTimer = 0` 在新核心由 `State` 承担 —— 见下面的 [State 的取舍]。
//
//   ★ [State 的取舍] 新核心把旧 `startTime`/`startTimer` 两个字段合并成了 `State`, 而**两处**
//     判据的"旧含义"不同:
//       · 敌意/可攻击判定(新 `Unit.cpp:7115` / `:10804`)要求 `State == DUEL_STATE_IN_PROGRESS`;
//         旧核心对应处(旧 `Unit.cpp:9373` / `:12932`)要求 `duel->startTime != 0`;
//       · 潜行可见性(新 `Player.cpp:11635` `IsAlwaysDetectableFor`)要求 `State != CHALLENGED`;
//         旧核心对应处**没有任何判据**。
//     旧 `StartDuel()` 把 `startTime` 与 `startTimer` **都置 0** ⇒ 旧行为 = "不敌意、不可攻击";
//     而"总是可见"这一条旧核心也**没有**开。
//     新核心只有一个 `State` 旋钮 ⇒ **无法同时满足两者**。本序位选**默认的
//     `DUEL_STATE_CHALLENGED`**(即不写这一行): 敌意/可攻击判定与旧核心一致(这是有实际影响的一条),
//     代价是 `IsAlwaysDetectableFor` 的"对手总是可见"被打开 —— 登记为 [已知差异 2]。
//
// --------------------------------------------------------------------------------------------------
// [数据表] 角色库 `characters_arena_duel` —— 存量表, 沿用英文名(DDL 见 mod_zh_instance_characters.sql)
//
//   旧核心对它的**全部**接触点(已全仓 grep):
//       旧 `CharacterDatabase.cpp:598` `CHAR_REP_ARENA_DUEL` = `REPLACE INTO characters_arena_duel
//                                     (guid, selected, winnum) VALUES (?, ?, ?)`
//       旧 `CharacterDatabase.cpp:599` `CHAR_DEL_ARENA_DUEL` = `TRUNCATE TABLE characters_arena_duel`
//       旧 `ArenaDuel.cpp:53`           `SELECT guid,selected,winnum FROM characters_arena_duel`
//   **全仓没有任何 DDL** ⇒ 不知道真实列类型/主键(与序位 32 `character_custom_skill` /
//   37 `character_recruit` / 40 `account_rank` 同类处置)。
//   ⇒ 沿用英文表名与英文列名、零数据迁移。DDL 由本模块 SQL `mod_zh_instance_characters.sql`
//     提供 —— 2026-09-21 由"登记 verify_exempt 不建表"改判为**建表**(原因: 全新安装开服必报 [1146])。
//
// --------------------------------------------------------------------------------------------------
// [已知差异] 2 条(零核心改动下不可完全对齐)
//
//   [1] `sGameEventMgr->StopEvent(id, false, true)` → `StopEvent(id, false)`。
//       旧核心的第三参 `custom`(旧 `GameEventMgr.h:108` / 实现 `:194-222`)在 `true` 时会
//       把 `data.start` 重写成"下一个自然发生的时刻"然后 **return**, 即"手动停掉但不打乱排期"。
//       新核心的 `StopEvent(uint16, bool overwrite = false)`(GameEventMgr.h:120)**没有**这个参数。
//       影响面: 只影响 `game_event` 表里 100 / 101 两行的 `start`/`end` 排期字段, 不影响
//       "活动停止"本身(RemoveActiveEvent / UnApplyEvent / worldstate 清零 / OnGameEventStop
//       全部照常发生)。⇒ 运营若发现"停一次后下一轮不再自动开始", 需手工校正这两行的排期。
//   [2] `Player::IsAlwaysDetectableFor` 的假决斗对手"总是可见"(见上 [State 的取舍])。
//
// --------------------------------------------------------------------------------------------------
// [不可表达] 1 条
//
//   [1] 积分(赌博下注/派奖): 旧 `sCF->GetTokenAmount(pl)` / `sCF->UpdateTokenAmount(pl, n, ...)`。
//       新架构把积分划归**经济域**(见 `mod-zh-framework/features.txt:99` /
//       `mod-zh-base/features.txt:151`), 本序位落地时经济域仍 **inactive**
//       ⇒ `mod-zh-instance` 侧**没有**可用的积分读写口(框架只提供了消费侧的
//       `sReq->RegisterTokenReader(...)` 与发奖侧的 `sRew->RegisterTokenRewarder(...)`,
//       两者都不是"给指定玩家加任意数量积分"的直接调用)。
//       ⇒ 本序位**不发明**临时积分接口, 两处调用就地标 `[不可表达 1]` 并留 `LOG_WARN`,
//         同时 `ARENA_DUEL_GAMBLE_ENABLE` 保持旧核心的 `false`(见 .h 文件头)
//         —— 打开它之前必须先补回这两处, 否则就是"下注不扣积分"的静默错误行为。
//
// --------------------------------------------------------------------------------------------------
// [已修复的旧核心缺陷] 3 条(判据见 MEMORY.md 红线 5: 崩溃/UB 一律修)
//
//   (1) 11 个成员**全部没有初值** ⇒ 首次 `Update()` 读未初始化的 `_State`/`_DUELER_*`。
//       详见 ArenaDuel.h 里成员声明处的说明。
//   (2) `Player* _DUELER_1/_DUELER_2` 是**裸指针长期持有**, 玩家下线/换图后悬垂
//       (违反 AGENTS.md "don't store a raw Player* past the current call/tick" 与
//       MEMORY.md 的同类红线) ⇒ 改 `ObjectGuid` + `FindConnectedPlayer` 用时解析。
//       ⚠️ 这不是"纸面问题": `Update()` 每个 tick 都会对 `_DUELER_1/_DUELER_2` 做
//       `CheckDueler()`(内部 `dueler->IsInWorld()`)与 `AddAura`, 而决斗双方在
//       `ARENA_DUEL_STATE_DUEL` 下可以随时下线。
//   (3) `StartDuel()` 里 `_DUELER_1->duel = duel;` 覆盖旧值时**泄漏**上一份 `DuelInfo`
//       (裸 `new`, 全文件无 `delete`)。新核心的 `Player::duel` 是 `std::unique_ptr`
//       ⇒ 赋值即自动释放, 泄漏消失。**不需要额外代码**, 仅在此留痕。
//
//   ⚠️ 另外**核对过但判定"不是缺陷"**的两处, 避免后人重复怀疑:
//     · `Reward::Rew(player, rewId)` 在 `rewId == 0` 时首行就 return(`Reward.cpp:106-107`)
//       ⇒ 旧核心对败者也调 `sRew->Rew(loser, ARENA_DUEL_LOS_REW_ID)` 没问题。
//     · 决斗结束后双方 `Player::duel` 会被清空 —— 由核心 `Player::DuelComplete` 末尾的
//       `duel.reset(nullptr)`(Player.cpp:6727-6728)完成。⚠️ **绝不能在 `EndDuel()` 里自己清**:
//       `EndDuel()` 是从 `OnPlayerDuelEnd` 钩子进来的, 而该钩子的调用点
//       (Player.cpp:6619)在 `DuelComplete` 的**中段**, 其后还有 6671-6710 一大段要解引用
//       `duel->Initiator` / `duel->StartTime` / `duel->Opponent` ⇒ 提前清 = 必然空指针崩服。
//
// --------------------------------------------------------------------------------------------------
// [线程安全]
//
//   `Update()` 由 `AllMapScript::OnMapUpdate` 在**逐图 worker 线程**上调用(N 张图并行, 见 47a
//   的同类说明); 报名/开始接缝(`CustomEvent::AcceptInvitation` / `Start`)跑在世界会话线程;
//   NPC gossip 跑在世界会话线程; `Load()` 跑在启动期。本类的每个公开入口都在
//   `_stateMutex`(recursive, 理由见 .h)之内, 内部互相调用靠递归锁放行。
//   ⚠️ 锁序: 只有 `CustomEvent::AcceptInvitation`(已持 CustomEvent 的锁)会调本类持锁口,
//      而本类**从不**回调 CustomEvent ⇒ 无环。
// ==================================================================================================

#include "ArenaDuel.h"

#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>

#include "Chat.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "DatabaseEnv.h"
// ⚠️ 新核心**没有** `DuelInfo.h` —— `struct DuelInfo` 直接定义在 `Player.h:363-373`
//    (旧核心同样定义在 `Player.h:317`, 全仓从来没有过这个头文件)。
//    所以这里**不能**写 `#include "DuelInfo.h"`, 由下面的 "Player.h" 提供。
#include "GameEventMgr.h"
#include "GameObject.h"
#include "GossipDef.h"
#include "Log.h"
#include "Map.h"
#include "Object.h"
#include "ObjectAccessor.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "QueryResult.h"
#include "SpellHistory.h"
#include "Random.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "Unit.h"
#include "UpdateFields.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 旧 `ArenaDuel.cpp:10-45` 的 4 张坐标表(逐字保留, 含顺序)
// ==================================================================================================
WorldLocation ARENA_DUEL_CIRCLE_LOCATIONS[10] =
{
    WorldLocation(0, -13258.1, 257.313, 33.241, 0.376306),
    WorldLocation(0, -13260.6, 286.052, 33.346, 6.05081),
    WorldLocation(0, -13254.4, 302.142, 33.6155, 5.78377),
    WorldLocation(0, -13215.1, 328.655, 33.2434, 5.06514),
    WorldLocation(0, -13178.9, 321.976, 33.2434, 4.26796),
    WorldLocation(0, -13152.9, 295.351, 33.3038, 3.46685),
    WorldLocation(0, -13150.8, 262.599, 33.2429, 3.01524),
    WorldLocation(0, -13158.4, 241.41, 33.2958, 2.544),
    WorldLocation(0, -13180.7, 222.091, 33.2439, 2.18664),
    WorldLocation(0, -13199.7, 217.598, 33.2417, 1.83321),
};

WorldLocation ARENA_DUEL_MID_LOCATIONS[2] =
{
    WorldLocation(0, -13191.5, 303.531, 21.8581, 4.17468),
    WorldLocation(0, -13220.2, 246.299, 21.8581, 0.87599),
};

WorldLocation ARENA_DUEL_PILLAR_LOCATIONS[4] =
{
    WorldLocation(0, -13210.4, 262.851, 18.4, 1.16667),
    WorldLocation(0, -13197.5, 290.454, 18.4, 4.33035),
    WorldLocation(0, -13219.8, 284.421, 18.4, 5.82800),
    WorldLocation(0, -13189.0, 268.273, 18.4, 2.69405),
};

WorldLocation ARENA_DUEL_EYE_LOCATIONS[4] =
{
    WorldLocation(0, -13207.7, 287.798, 21.8574, 4.95382),
    WorldLocation(0, -13191.5, 279.775, 21.8574, 3.41052),
    WorldLocation(0, -13199.9, 264.983, 21.8574, 1.94182),
    WorldLocation(0, -13217.4, 272.533, 21.8574, 0.390663),
};

namespace
{
    // ----------------------------------------------------------------------------------------------
    // 旧 `World::SendScreenMessage(std::string)`(旧核心自加方法) —— 全服中央刷屏
    //
    // 等价复刻: 组一个 `CHAT_MSG_RAID_BOSS_EMOTE / LANG_UNIVERSAL` 的聊天包, 空发送者, 全服广播。
    // (与 47a `CustomEvent::BroadcastScreenMessage`、47b-2 `UnknownBG::BroadcastScreenMessage`
    //  逐字同款 —— 这是"旧核心全局工具的等价物", **不是**跨模块业务接缝, 故各处各留一份。)
    // ----------------------------------------------------------------------------------------------
    void BroadcastScreenMessage(std::string const& text)
    {
        if (text.empty())
            return;

        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                     static_cast<WorldObject const*>(nullptr),
                                     static_cast<WorldObject const*>(nullptr), text);
        sWorldSessionMgr->SendGlobalMessage(&data);
    }

    // 旧 `pl->GetSession()->SendNotification("...")` 的等价物(见 .h 文件头差异表 #2)。
    void SendNotification(Player* player, char const* text)
    {
        if (!player)
            return;

        ChatHandler(player->GetSession()).SendNotification("{}", text);
    }

    // 旧 `ObjectAccessor::FindPlayerInOrOutOfWorld(MAKE_NEW_GUID(low, 0, HIGHGUID_PLAYER))`
    // 的等价物 —— 见文件头 [判据]。
    Player* FindPlayerInOrOutOfWorld(uint32 lowGuid)
    {
        return ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(lowGuid));
    }
}

// ==================================================================================================
// 旧 `_DUELER_1` / `_DUELER_2` 的用时解析(★ 缺陷修复 (2), 见文件头)
// ==================================================================================================
Player* ArenaDuel::GetDueler1() const
{
    if (_dueler1.IsEmpty())
        return nullptr;

    return ObjectAccessor::FindConnectedPlayer(_dueler1);
}

Player* ArenaDuel::GetDueler2() const
{
    if (_dueler2.IsEmpty())
        return nullptr;

    return ObjectAccessor::FindConnectedPlayer(_dueler2);
}

void ArenaDuel::SetDueler1(Player* pl)
{
    _dueler1 = pl ? pl->GetGUID() : ObjectGuid::Empty;
}

void ArenaDuel::SetDueler2(Player* pl)
{
    _dueler2 = pl ? pl->GetGUID() : ObjectGuid::Empty;
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:50-66` `ArenaDuel::Load()`
// --------------------------------------------------------------------------------------------------
// 旧调用点: 旧 `DataLoader.cpp:285`(在 `OnAfterConfigLoad` 里)。新落点见 ArenaDuelHooks.cpp 的
// `WorldScript::OnLoadCustomDatabaseTable`(与本模块其它序位一致)。
// 本函数只读**角色库**存量表, 不依赖 `GetItemTemplate`/`GetSpellInfo` ⇒ 挂哪个钩子都不会"表恒空"。
// ==================================================================================================
void ArenaDuel::Load()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    _signupMap.clear();

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT guid, selected, winnum FROM characters_arena_duel"))
    {
        do
        {
            Field* fields = result->Fetch();

            ArenaDuelTemplate temp;
            temp.selected = fields[1].Get<bool>();
            temp.winNum    = fields[2].Get<uint32>();

            _signupMap.insert(std::make_pair(fields[0].Get<uint32>(), temp));
        } while (result->NextRow());
    }
    else
    {
        // ⚠️ 更正(2026-09-22): 本分支**只在"表存在但 0 行"时才会走到** ——
        //   旧注释写的"走到这个分支 = 模块 SQL 没导入"是**错的**: 表不存在时
        //   `MySQLConnection::_Query` 在 `mysql_query` 失败后调 `_HandleMySQLErrno`,
        //   `ER_NO_SUCH_TABLE` 落到 `case ER_NO_SUCH_TABLE`(MySQLConnection.cpp:628-635)
        //   ⇒ **LOG_FATAL + ABORT() 直接终止进程** ⇒ worldserver 起不来, 根本走不到这里。
        //   ⇒ 本表**必须存在**(DDL 已并入 `mod_zh_instance_characters.sql` 的「存量表」段)。
        LOG_INFO("server.loading", ">> `characters_arena_duel` 表内无数据, 序位 47b-3 的擂台赛报名记录不生效。");
    }

    LOG_INFO("server.loading", ">> 已装载竞技场擂台赛报名表(序位 47b-3): {} 条。", _signupMap.size());
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:68-79` `ArenaDuel::Save(Player*)`
// --------------------------------------------------------------------------------------------------
// 旧 `CHAR_REP_ARENA_DUEL` = `REPLACE INTO characters_arena_duel (guid, selected, winnum) VALUES (?,?,?)`
// ⇒ 语义是 REPLACE(幂等覆盖), 逐字保留。表名/列名沿用英文存量表(见文件头 [数据表])。
// ⚠️ `selected` 是 `bool`: `Acore::StringFormat` 会把 `bool` 打成 `true`/`false`, 必须显式转 int。
// ==================================================================================================
void ArenaDuel::Save(Player* pl)
{
    if (!pl)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    auto itr = _signupMap.find(pl->GetGUID().GetCounter());
    if (itr == _signupMap.end())
        return;

    CharacterDatabase.Execute(Acore::StringFormat(
        "REPLACE INTO `characters_arena_duel` (`guid`, `selected`, `winnum`) VALUES ({}, {}, {})",
        pl->GetGUID().GetCounter(),
        uint32(itr->second.selected ? 1 : 0),
        itr->second.winNum));
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:81-89` `ArenaDuel::Signup(Player*)`
// ==================================================================================================
void ArenaDuel::Signup(Player* pl)
{
    if (!pl)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    ArenaDuelTemplate temp;
    temp.selected = false;
    temp.winNum   = 0;

    // 旧核心用 `insert`(已存在则不覆盖) —— 逐字保留。
    _signupMap.insert(std::make_pair(pl->GetGUID().GetCounter(), temp));

    Save(pl);
}

// ==================================================================================================
// 新架构新增的三个持锁口(取代其它组件对旧全局表的直接访问, 见 .h 文件头)
// ==================================================================================================
bool ArenaDuel::IsSignupOpen() const
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);
    return _state == ARENA_DUEL_STATE_SIGNUP;
}

bool ArenaDuel::IsSignedUp(Player* pl) const
{
    if (!pl)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);
    return _signupMap.find(pl->GetGUID().GetCounter()) != _signupMap.end();
}

void ArenaDuel::SignupIfAbsent(Player* pl)
{
    if (!pl)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (_signupMap.find(pl->GetGUID().GetCounter()) == _signupMap.end())
        Signup(pl);
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:91-104` `ArenaDuel::InitPlayer(Player*)`
// ==================================================================================================
void ArenaDuel::InitPlayer(Player* pl)
{
    // 旧核心此处不判空(调用点保证非空)。这里补上: 新架构下 `_dueler1/_dueler2` 是**用时解析**的,
    // 解析结果可能为 nullptr(玩家在两次取值之间下线) ⇒ 必须判。
    if (!pl)
        return;

    pl->GetSpellHistory()->ResetAllCooldowns();

    if (!pl->IsAlive())
    {
        pl->ResurrectPlayer(1.0f);
        pl->SpawnCorpseBones();
    }

    pl->RemoveAura(ARENA_DUEL_SEC_DEBUFF);
    pl->RemoveAura(ARENA_DUEL_FLAG_1);
    pl->RemoveAura(ARENA_DUEL_FLAG_2);
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:106-116` `ArenaDuel::TelePortAll()`
// ==================================================================================================
void ArenaDuel::TelePortAll()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    // 旧核心那句 `//std::random_shuffle(ArenaDuelMap.begin(), ArenaDuelMap.end());` 是注释, 保留原样。
    for (auto itr = _signupMap.begin(); itr != _signupMap.end(); ++itr)
        if (Player* pl = FindPlayerInOrOutOfWorld(itr->first))
        {
            InitPlayer(pl);
            TelePort(pl);
        }
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:118-121` `ArenaDuel::TelePort(Player*)`
// ==================================================================================================
void ArenaDuel::TelePort(Player* pl)
{
    if (!pl)
        return;

    pl->TeleportTo(ARENA_DUEL_CIRCLE_LOCATIONS[urand(0, 9)]);
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:123-129` `ArenaDuel::TeleportDueler()`
// ==================================================================================================
void ArenaDuel::TeleportDueler()
{
    Player* d1 = GetDueler1();
    Player* d2 = GetDueler2();

    // 旧核心此处不判空; 唯一调用点(`Update()` 的 SELECT 分支)刚做过 `CheckDueler` 两项。
    // 新架构下取值是"用时解析" ⇒ 补判(解析失败即放弃本次传送, 下一次 tick 会重走 SELECT 分支)。
    if (!d1 || !d2)
        return;

    InitPlayer(d1);
    InitPlayer(d2);
    d1->TeleportTo(ARENA_DUEL_MID_LOCATIONS[0]);
    d2->TeleportTo(ARENA_DUEL_MID_LOCATIONS[1]);
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:131-142` `ArenaDuel::GenerateDueler()`
// ==================================================================================================
Player* ArenaDuel::GenerateDueler()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    for (auto itr = _signupMap.begin(); itr != _signupMap.end(); ++itr)
        if (!itr->second.selected)
            if (Player* pl = FindPlayerInOrOutOfWorld(itr->first))
            {
                itr->second.selected = true;
                return pl;
            }

    return nullptr;
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:144-151` `ArenaDuel::HasDueler()`
// ==================================================================================================
bool ArenaDuel::HasDueler()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    for (auto itr = _signupMap.begin(); itr != _signupMap.end(); ++itr)
        if (!itr->second.selected && FindPlayerInOrOutOfWorld(itr->first))
            return true;

    return false;
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:153-162` `ArenaDuel::IsDueler(Player*)`
// ==================================================================================================
bool ArenaDuel::IsDueler(Player* pl) const
{
    if (!pl)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    Player* d1 = GetDueler1();
    Player* d2 = GetDueler2();

    if (CheckDueler(d1) && d1->GetGUID() == pl->GetGUID())
        return true;

    if (CheckDueler(d2) && d2->GetGUID() == pl->GetGUID())
        return true;

    return false;
}

// 旧 `ArenaDuel.h:78-84`(头文件内联)
bool ArenaDuel::CheckDueler(Player* dueler) const
{
    if (!dueler || !dueler->IsInWorld() || dueler->GetMapId() != ARENA_DUEL_MAP)
        return false;

    return true;
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:164-211` `ArenaDuel::StartDuel()`
// --------------------------------------------------------------------------------------------------
// 这是"把核心的决斗状态机借来当擂台赛裁判"的关键一步:
//   ① 在场地中点造一个 `entry=21680` 的决斗旗(带 7266 法术), 挂到 `_DUELER_1` 名下;
//   ② 给双方挂上 `Player::duel`(假决斗, `State` 保持默认 CHALLENGED ⇒ 不改变敌意, 见文件头);
//   ③ 双方 `PLAYER_DUEL_ARBITER` 指向那面旗。
//   ⇒ 之后任一方被打到 1 HP 时, 核心 `Unit::DealDamage`(Unit.cpp:1149-1159)会把伤害截断并调
//      `DuelComplete(DUEL_WON)` ⇒ `sScriptMgr->OnPlayerDuelEnd` ⇒ 本模块的 `EndDuel()`。
//   ⇒ 决斗结束后的 `Player::duel` 清理由核心 `DuelComplete` 末尾完成(见文件头 [已修复缺陷] 末尾的
//      ⚠️ —— **不要**在这里或 `EndDuel()` 里自己清)。
// ==================================================================================================
void ArenaDuel::StartDuel()
{
    Player* d1 = GetDueler1();
    Player* d2 = GetDueler2();

    if (!d1 || !d2)
        return;

    // CREATE DUEL FLAG OBJECT
    uint32 gameobject_id = 21680;
    GameObject* pGameObj = new GameObject();

    Map* map = d1->GetMap();

    if (!pGameObj->Create(map->GenerateLowGuid<HighGuid::GameObject>(), gameobject_id,
        map, d1->GetPhaseMask(),
        ARENA_DUEL_MID_LOCATIONS[0].GetPositionX() +
            (ARENA_DUEL_MID_LOCATIONS[1].GetPositionX() - ARENA_DUEL_MID_LOCATIONS[0].GetPositionX()) / 2,
        ARENA_DUEL_MID_LOCATIONS[0].GetPositionY() +
            (ARENA_DUEL_MID_LOCATIONS[1].GetPositionY() - ARENA_DUEL_MID_LOCATIONS[0].GetPositionY()) / 2,
        ARENA_DUEL_MID_LOCATIONS[0].GetPositionZ(),
        ARENA_DUEL_MID_LOCATIONS[0].GetOrientation(), G3D::Quat(), 0, GO_STATE_READY))
    {
        delete pGameObj;
        return;
    }

    pGameObj->SetUInt32Value(GAMEOBJECT_FACTION, d1->GetFaction());
    pGameObj->SetUInt32Value(GAMEOBJECT_LEVEL, d1->GetLevel() + 1);
    pGameObj->SetRespawnTime(0);
    pGameObj->SetSpellId(7266);

    d1->AddGameObject(pGameObj);
    map->AddToMap(pGameObj, true);
    //END

    // create duel-info
    // 旧核心是 `DuelInfo* duel = new DuelInfo; duel->initiator = ...; ...; _DUELER_1->duel = duel;`
    // (裸 new + 直接赋值 ⇒ 覆盖旧值时泄漏)。新核心 `Player::duel` 是 `std::unique_ptr<DuelInfo>`,
    // 构造参数顺序为 `(opponent, initiator, isMounted)` —— 逐字段映射见文件头 [DuelInfo]。
    d1->duel = std::make_unique<DuelInfo>(d2, d1, false);
    d2->duel = std::make_unique<DuelInfo>(d1, d1, false);

    // ⚠️ 旧核心写的是 `SetUInt64Value(PLAYER_DUEL_ARBITER, pGameObj->GetGUID())` —— 旧核心的
    //    `ObjectGuid` 有到 `uint64` 的隐式转换, 新核心**没有** ⇒ 原样搬过来报 C2664。
    //    新核心的对应写法是**类型化助手 `SetGuidValue`**(AGENTS.md: 用类型化助手, 不用裸 flag 访问) ——
    //    核心自己那段一模一样的"造决斗旗物体"代码就是这么写的(SpellEffects.cpp:4186-4187, 同一段
    //    `// create duel-info` + 同一个 `SetSpellId(7266)` 流程), 读侧也统一用 `GetGuidValue`。
    //    ⚠️ 别退化成 `SetUInt64Value(..., GetGUID().GetRawValue())`: 能编过, 但丢了类型化助手。
    d1->SetGuidValue(PLAYER_DUEL_ARBITER, pGameObj->GetGUID());
    d2->SetGuidValue(PLAYER_DUEL_ARBITER, pGameObj->GetGUID());
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:213-267` `ArenaDuel::EndDuel(Player*, Player*)`
// --------------------------------------------------------------------------------------------------
// ⚠️ 调用上下文: 本函数**只**由 `PlayerScript::OnPlayerDuelEnd` 调进来, 而那个钩子是在
//    `Player::DuelComplete` 的**中段**(Player.cpp:6619)分发的。⇒ 这里**绝不能**动
//    `winner->duel` / `loser->duel`(其后 6671-6710 还在解引用), 见文件头 [已修复缺陷] 末尾。
// ==================================================================================================
void ArenaDuel::EndDuel(Player* winner, Player* loser)
{
    // 旧核心写成 `if (winner) {...} if (loser) {...}`, 但它在更早处就已经解引用过 winner
    // (`ArenaDuelMap.find(winner->GetGUIDLow())`) ⇒ 那两个判空其实是死代码。
    // 这里改成显式的前置守卫(等价, 且让"两个都必须非空"这件事可见)。
    if (!winner || !loser)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    CloseGamble();

    Player* d1 = GetDueler1();

    if (CheckDueler(d1) && d1->GetGUID() == winner->GetGUID())
        EndGamble(true);
    else
        EndGamble(false);

    InitPlayer(winner);
    InitPlayer(loser);
    TelePort(loser);

    winner->UpdateMaxHealth();
    if (winner->getClass() == CLASS_SHAMAN)
        winner->UnsummonAllTotems();

    loser->UpdateMaxHealth();
    if (loser->getClass() == CLASS_SHAMAN)
        loser->UnsummonAllTotems();

    auto itr = _signupMap.find(winner->GetGUID().GetCounter());
    if (itr != _signupMap.end())
        itr->second.winNum++;

    Save(winner);

    sRew->Rew(winner, ARENA_DUEL_WIN_REW_ID);
    sRew->Rew(loser, ARENA_DUEL_LOS_REW_ID);

    loser->CastSpell(loser, ARENA_DUEL_LOSER_SPELL);

    // 旧 `_DUELER_1 = winner; _DUELER_2 = NULL;`(★ 缺陷修复 (2): 改为 GUID)
    SetDueler1(winner);
    SetDueler2(nullptr);

    std::ostringstream oss;
    oss << "决斗结束，";
    oss << sCF->GetNameLink(winner) << "胜利，";
    oss << sCF->GetNameLink(loser) << "失败！";
    BroadcastScreenMessage(oss.str());

    if (!HasDueler())
        SetState(ARENA_DUEL_STATE_END);
    else
        SetState(ARENA_DUEL_STATE_WAIT);
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:269-318` `ArenaDuel::SetState(ArenaDuelStates)`
// ==================================================================================================
void ArenaDuel::SetState(ArenaDuelStates state)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    _state = state;

    switch (state)
    {
        case ARENA_DUEL_STATE_SIGNUP:
            break;
        case ARENA_DUEL_STATE_START:
            SetDueler1(nullptr);
            SetDueler2(nullptr);
            _pillarTimer = 0;
            for (size_t i = 0; i < 4; i++)
                _pillar[i].Clear();
            break;
        case ARENA_DUEL_STATE_SELECT:
            break;
        case ARENA_DUEL_STATE_GAMBLE:
        {
            // ⚠️ 本分支**不可达**(`ARENA_DUEL_GAMBLE_ENABLE == false`, 见 .h 文件头) —— 逐字保留,
            //    供运营将来开启下注时使用。
            BroadcastScreenMessage("产生决斗双方！决斗即将开始！现在开始下注！");

            Player* d1 = GetDueler1();
            Player* d2 = GetDueler2();

            // 旧核心此处直接解引用 `_DUELER_1/_DUELER_2`(调用点保证非空); 新架构下是"用时解析"
            // ⇒ 补判(不可达分支, 仅为不留下野指针解引用)。
            if (!d1 || !d2)
                break;

            d1->AddAura(ARENA_DUEL_FLAG_1, d1);
            d2->AddAura(ARENA_DUEL_FLAG_2, d2);
            d1->AddAura(ARENA_DUEL_FREEZE_DEBUFF, d1);
            d2->AddAura(ARENA_DUEL_FREEZE_DEBUFF, d2);
            //弹窗下注
            PopGamble();
            break;
        }
        case ARENA_DUEL_STATE_DUEL:
            _duelTimer = 0;
            _duelSecs = 0;
            _duelTimer = 0;     // 旧核心这两句重复赋值(逐字保留)
            break;
        case ARENA_DUEL_STATE_WAIT:
            _waitTimer = 0;
            _waitSecs = ARENA_DUEL_WAIT_SECS;
            break;
        case ARENA_DUEL_STATE_END:
            SetDueler1(nullptr);
            SetDueler2(nullptr);
            _rewTimer = 0;
            _duelTimer = 0;
            _duelSecs = 0;
            _waitTimer = 0;
            _waitSecs = ARENA_DUEL_WAIT_SECS;
            _signupMap.clear();

            // 旧 `CHAR_DEL_ARENA_DUEL` = `TRUNCATE TABLE characters_arena_duel`(逐字保留语义)
            CharacterDatabase.Execute("TRUNCATE TABLE `characters_arena_duel`");
            break;
        default:
            break;
    }
}

// ==================================================================================================
// 旧 `ArenaDuel.h:69` `ArenaDuelStates GetState(){ return _State; }`
// --------------------------------------------------------------------------------------------------
// ★ 第五批编译反馈(**链接错误**, 非语法错误): 本函数在旧核心是**头内联**的(函数体直接跟在
//   声明后面), 迁移时 `.h:154` 只保留了声明, 函数体**没有跟着搬进本 .cpp** ⇒
//   `LNK2019 无法解析的外部符号 ArenaDuel::GetState(void)const` + `LNK1120`(全仓唯一一处)。
//   链接器只对**被引用**的符号报错 —— 本仓 `Update()` 里引用了 8 次(共 22 处源码出现),
//   所以它没被"死声明"掩盖, 直接暴露成了链接期错误。
//   ⚠️ 教训: 旧核心 `.h` 里**带函数体的行**(`)...{ ... }`)是最容易漏搬的一类 —— 头文件里
//      其余都是"只有声明"的写法, 唯独这类自带实现; 逐条比对旧 `.h` 中 `){` 的行可一次抓干净。
// 新架构: `_state` 由 `_stateMutex` 保护(见 .h 文件头"线程安全") ⇒ 与 `IsSignupOpen()` 同款
//   加锁读; `_stateMutex` 是 `recursive_mutex`, 故 `Update()` 持锁期间再取它**不会自锁**。
//   接口按旧核心保持公开(旧核心它就是 public); 但**外部组件仍优先用语义化持锁口**
//   (`IsSignupOpen()` / `IsSignedUp()` / `SignupIfAbsent()`), 本口主要供类内状态机使用。
// ==================================================================================================
ArenaDuelStates ArenaDuel::GetState() const
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);
    return _state;
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:320-332` `ArenaDuel::TogglePillar(Map*)`
// ==================================================================================================
void ArenaDuel::TogglePillar(Map* map)
{
    if (!map)
        return;

    for (size_t i = 0; i < 4; i++)
    {
        if (GameObject* go = map->GetGameObject(_pillar[i]))
        {
            if (go->GetGoState() == GO_STATE_READY)
                go->SetGoState(GO_STATE_ACTIVE);
            else if (go->GetGoState() == GO_STATE_ACTIVE)
                go->SetGoState(GO_STATE_READY);
        }
    }
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:334-558` `ArenaDuel::Update(Map*, uint32)`
// --------------------------------------------------------------------------------------------------
// 新落点: `AllMapScript::OnMapUpdate`(旧 `Map.cpp:883` 的无条件直调, 见 .h 文件头)。
// ⚠️ 旧 `Map.cpp:882-883` 的顺序是 `sEvent->Update(...)` 然后 `sArenaDuel->Update(...)`; 新架构下
//    两者各是一个 `AllMapScript`, 顺序由 ScriptLoader 的注册顺序决定。二者**互不读对方状态**
//    (CustomEvent 不读 ArenaDuel, ArenaDuel 不读 CustomEvent) ⇒ 顺序不影响结果。
// ==================================================================================================
void ArenaDuel::Update(Map* map, uint32 diff)
{
    if (!map || map->GetId() != ARENA_DUEL_MAP)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    //报名阶段
    if (GetState() == ARENA_DUEL_STATE_SIGNUP)
        return;

    //活动开始
    if (GetState() == ARENA_DUEL_STATE_START)
    {
        // ★ 已知差异 1: 旧核心是 `StopEvent(ARENA_DUEL_SIGNUP_EVENT_ID, false, true)`, 第三参
        //   `custom` 在新核心已被移除 ⇒ 这里只能给 2 个实参(见文件头 [已知差异])。
        sGameEventMgr->StopEvent(uint16(ARENA_DUEL_SIGNUP_EVENT_ID), false);

        if (!HasDueler())
        {
            SetState(ARENA_DUEL_STATE_END);
            return;
        }

        TelePortAll();
        SetState(ARENA_DUEL_STATE_WAIT);

        //柱子
        for (size_t i = 0; i < 4; i++)
        {
            if (GameObject* go = map->SummonGameObject(ARENA_DUEL_PILLAR_ENTRY,
                    ARENA_DUEL_PILLAR_LOCATIONS[i].GetPositionX(),
                    ARENA_DUEL_PILLAR_LOCATIONS[i].GetPositionY(),
                    ARENA_DUEL_PILLAR_LOCATIONS[i].GetPositionZ(),
                    ARENA_DUEL_PILLAR_LOCATIONS[i].GetOrientation(), 0, 0, 0, 0, 0))
            {
                go->SetGoState(GO_STATE_READY);
                _pillar[i] = go->GetGUID();
            }
        }
    }

    //决斗等待
    if (GetState() == ARENA_DUEL_STATE_WAIT)
    {
        _waitTimer += diff;
        if (_waitTimer > IN_MILLISECONDS)
        {
            _waitTimer = 0;
            _waitSecs--;

            if (_waitSecs > 0)
            {
                std::ostringstream oss;
                oss << "距离产生决斗者剩余时间：" << _waitSecs << "秒";
                BroadcastScreenMessage(oss.str());

                if (_waitSecs == 8 || _waitSecs == 5)
                {
                    if (!CheckDueler(GetDueler1()))
                        SetDueler1(GenerateDueler());

                    if (CheckDueler(GetDueler1()))
                        SendNotification(GetDueler1(), "你是下一位决斗者，请提前做好准备！");

                    if (!CheckDueler(GetDueler2()))
                        SetDueler2(GenerateDueler());

                    if (CheckDueler(GetDueler2()))
                        SendNotification(GetDueler2(), "你是下一位决斗者，请提前做好准备！");
                }
            }
            else if (_waitSecs == 0)
                SetState(ARENA_DUEL_STATE_SELECT);
        }
    }

    //产生决斗双方
    if (GetState() == ARENA_DUEL_STATE_SELECT)
    {
        if (!CheckDueler(GetDueler1()))
            SetDueler1(GenerateDueler());

        if (!CheckDueler(GetDueler2()))
            SetDueler2(GenerateDueler());

        if (CheckDueler(GetDueler1()) && CheckDueler(GetDueler2()))
        {
            if (ARENA_DUEL_GAMBLE_ENABLE)
                SetState(ARENA_DUEL_STATE_GAMBLE);
            else
                SetState(ARENA_DUEL_STATE_DUEL);

            TeleportDueler();
            StartDuel();
        }
        else
            SetState(ARENA_DUEL_STATE_END);

        for (size_t i = 0; i < 4; i++)
            if (GameObject* go = map->GetGameObject(_pillar[i]))
                go->SetGoState(GO_STATE_READY);
    }

    //压注阶段
    if (GetState() == ARENA_DUEL_STATE_GAMBLE)
    {
        // ⚠️ 不可达(见 .h 文件头)。逐字保留。
        _gambleTimer += diff;

        if (_gambleTimer > ARENA_DUEL_GAMBLE_TIME)
        {
            //下注结束
            BroadcastScreenMessage("结束下注，决斗现在正式开始！");
            SetState(ARENA_DUEL_STATE_DUEL);
            CloseGamble();
        }
    }

    //开始决斗
    if (GetState() == ARENA_DUEL_STATE_DUEL)
    {
        _duelTimer += diff;

        if (_duelTimer > IN_MILLISECONDS)
        {
            if (CheckDueler(GetDueler1()))
                GetDueler1()->AddAura(ARENA_DUEL_SEC_DEBUFF, GetDueler1());

            if (CheckDueler(GetDueler2()))
                GetDueler2()->AddAura(ARENA_DUEL_SEC_DEBUFF, GetDueler2());

            _duelTimer = 0;
            _duelSecs++;

            switch (_duelSecs)
            {
                case 0:
                    BroadcastScreenMessage("距离眼睛刷新还有10秒！");
                    break;
                case 5:
                    TogglePillar(map);
                    break;
                case 10:
                {
                    TogglePillar(map);
                    BroadcastScreenMessage("眼睛刷新了！");
                    uint32 i = urand(0, 3);
                    map->SummonGameObject(ARENA_DUEL_EYE_ENTRY,
                        ARENA_DUEL_EYE_LOCATIONS[i].GetPositionX(),
                        ARENA_DUEL_EYE_LOCATIONS[i].GetPositionY(),
                        ARENA_DUEL_EYE_LOCATIONS[i].GetPositionZ(),
                        ARENA_DUEL_EYE_LOCATIONS[i].GetOrientation(), 0, 0, 0, 0, 10);
                    break;
                }
                case 20:
                    TogglePillar(map);
                    _duelSecs = 0;
                    break;
                default:
                    break;
            }
        }
    }

    //活动结束
    if (GetState() == ARENA_DUEL_STATE_END)
    {
        BroadcastScreenMessage("活动结束！");

        Player* d1 = GetDueler1();

        if (CheckDueler(d1))
        {
            d1->CastSpell(d1, ARENA_DUEL_CHAMPION_SPELL);
            sRew->Rew(d1, ARENA_DUEL_CHAMPION_REW_ID);
            BroadcastScreenMessage(sCF->GetNameLink(d1) + "获得了最终胜利！");
        }

        // 旧核心是 `if (!map->GetPlayers().isEmpty()) for (...)`。新核心 `Map::PlayerList`
        // (`MapRefMgr`, 见 Map.h:328)没有 `isEmpty()` 口(它继承自 `RefMgr`, 不暴露空表查询)
        // ⇒ 去掉那个快路径守卫: 空表时 for 循环本就是空转, **语义完全等价**。
        for (Map::PlayerList::const_iterator itr = map->GetPlayers().begin();
             itr != map->GetPlayers().end(); ++itr)
            if (Player* pl = itr->GetSource())
                if (pl->GetAreaId() == ARENA_DUEL_AREA_OUT || pl->GetAreaId() == ARENA_DUEL_AREA_IN)
                    sRew->Rew(pl, ARENA_DUEL_END_REW_ID);

        map->SummonGameObject(ARENA_DUEL_IN_GOB,
            ARENA_DUEL_MID_LOCATIONS[0].GetPositionX() +
                (ARENA_DUEL_MID_LOCATIONS[1].GetPositionX() - ARENA_DUEL_MID_LOCATIONS[0].GetPositionX()) / 2,
            ARENA_DUEL_MID_LOCATIONS[0].GetPositionY() +
                (ARENA_DUEL_MID_LOCATIONS[1].GetPositionY() - ARENA_DUEL_MID_LOCATIONS[0].GetPositionY()) / 2,
            ARENA_DUEL_MID_LOCATIONS[0].GetPositionZ(),
            ARENA_DUEL_MID_LOCATIONS[0].GetOrientation(), 0, 0, 0, 0, 30);

        SetState(ARENA_DUEL_STATE_SIGNUP);

        for (size_t i = 0; i < 4; i++)
        {
            if (GameObject* go = map->GetGameObject(_pillar[i]))
                go->RemoveFromWorld();

            _pillar[i].Clear();
        }

        // ★ 已知差异 1(同 START 分支)
        sGameEventMgr->StopEvent(uint16(ARENA_DUEL_START_EVENT_ID), false);
    }

    //活动进行过程中
    if (GetState() == ARENA_DUEL_STATE_DUEL || GetState() == ARENA_DUEL_STATE_WAIT)
    {
        _rewTimer += diff;
        if (_rewTimer > ARENA_DUEL_REW_INTERVALS)
        {
            _rewTimer = 0;

            BroadcastScreenMessage("围观奖励发放！");

            for (Map::PlayerList::const_iterator itr = map->GetPlayers().begin();
                 itr != map->GetPlayers().end(); ++itr)
                if (Player* pl = itr->GetSource())
                    if (pl->GetAreaId() == ARENA_DUEL_AREA_OUT || pl->GetAreaId() == ARENA_DUEL_AREA_IN)
                        sRew->Rew(pl, ARENA_DUEL_PERMIN_REW_ID);
        }
    }

    //传送不在决斗中的玩家
    _areaCheckTimer += diff;
    if (_areaCheckTimer > 1000)
    {
        _areaCheckTimer = 0;

        for (Map::PlayerList::const_iterator itr = map->GetPlayers().begin();
             itr != map->GetPlayers().end(); ++itr)
            if (Player* pl = itr->GetSource())
                if (pl->GetAreaId() == ARENA_DUEL_AREA_IN && !IsDueler(pl))
                {
                    TelePort(pl);
                    SendNotification(pl, "决斗过程中禁止无关玩家进入竞技场区域！");
                }
    }
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:560-585` `ArenaDuel::PopGamble()`
// --------------------------------------------------------------------------------------------------
// ⚠️ **不可达**(`ARENA_DUEL_GAMBLE_ENABLE == false` ⇒ 进不了 GAMBLE 状态, 见 .h 文件头)。
//    逐字保留, 含旧核心"手搓 SMSG_GOSSIP_MESSAGE"的那两步:
//      `PlayerTalkClass->GetGossipMenu().SetMenuId(7779)` + `PlayerTalkClass->SendGossipMenu(...)`
//    新核心 `PlayerMenu::SendGossipMenu`(GossipDef.cpp:193-211)发的正是
//    `_gossipMenu.GetMenuId()`(第 199 行)与 `GetSenderGUID()`(第 195 行) ⇒ 这套写法在
//    **零核心改动**下可以复刻, 且回执能通过 `MiscHandler.cpp:147` 的
//    `guid == 自己 && menuId == GetGossipMenu().GetMenuId()` 校验, 落到
//    `PlayerScript::OnPlayerGossipSelectCode`。
//    ⚠️ 但**本序位不把它当作"已启用功能"**: 打开下注前必须先补回 [不可表达 1] 的积分读写。
// ==================================================================================================
void ArenaDuel::PopGamble()
{
    Player* d1 = GetDueler1();
    Player* d2 = GetDueler2();

    if (!CheckDueler(d1) || !CheckDueler(d2))
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    _gambleTimer = 0;
    _gambleMap.clear();

    WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();
    for (WorldSessionMgr::SessionMap::const_iterator iter = smap.begin(); iter != smap.end(); ++iter)
        if (WorldSession* ss = iter->second)
            if (Player* pl = ss->GetPlayer())
            {
                if (pl->GetGUID() == d1->GetGUID() || pl->GetGUID() == d2->GetGUID())
                    continue;

                if (pl->GetAreaId() != ARENA_DUEL_AREA_IN && pl->GetAreaId() != ARENA_DUEL_AREA_OUT)
                    continue;

                pl->PlayerTalkClass->ClearMenus();
                AddGossipItemFor(pl, GOSSIP_ICON_MONEY_BAG,
                                 "|TInterface/Icons/INV_BannerPVP_01:30:30:0:0|t下注[红队]获胜 --> " +
                                     sCF->GetNameLink(d1),
                                 GOSSIP_SENDER_MAIN, 1, "", 0, true);
                AddGossipItemFor(pl, GOSSIP_ICON_MONEY_BAG,
                                 "|TInterface/Icons/INV_BannerPVP_02:30:30:0:0|t下注[蓝队]获胜 --> " +
                                     sCF->GetNameLink(d2),
                                 GOSSIP_SENDER_MAIN, 2, "", 0, true);
                pl->PlayerTalkClass->GetGossipMenu().SetMenuId(ARENA_DUEL_GAMBLE_MENU_ID);
                pl->PlayerTalkClass->SendGossipMenu(DEFAULT_GOSSIP_MESSAGE, pl->GetGUID());
            }
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:587-599` `ArenaDuel::CloseGamble()`
// --------------------------------------------------------------------------------------------------
// ⚠️ 与 `PopGamble` 不同, 本函数**是可达的**: `EndDuel()` 无条件调用它(`CloseGamble` 只是
//    "把区域内所有人的 gossip 面板关掉", 表空与否无关)。⇒ 必须正确迁移。
// ==================================================================================================
void ArenaDuel::CloseGamble()
{
    WorldSessionMgr::SessionMap const& smap = sWorldSessionMgr->GetAllSessions();
    for (WorldSessionMgr::SessionMap::const_iterator iter = smap.begin(); iter != smap.end(); ++iter)
        if (WorldSession* ss = iter->second)
            if (Player* pl = ss->GetPlayer())
            {
                if (pl->GetAreaId() != ARENA_DUEL_AREA_OUT && pl->GetAreaId() != ARENA_DUEL_AREA_IN)
                    continue;

                CloseGossipMenuFor(pl);
            }
}

// ==================================================================================================
// 旧 `ArenaDuel.cpp:601-656` `ArenaDuel::EndGamble(bool)`
// --------------------------------------------------------------------------------------------------
// ⚠️ 可达但**恒空转**: `_gambleMap` 只有 `OnPlayerGossipSelectCode` 会写, 而那条路不可达
//    ⇒ 首行 `total == 0` 即 return。逐字保留。
// ==================================================================================================
void ArenaDuel::EndGamble(bool redwin)
{
    uint32 red = 0;
    uint32 blue = 0;
    uint32 total = 0;

    for (auto itr = _gambleMap.begin(); itr != _gambleMap.end(); ++itr)
    {
        if (itr->second > 0)
            red += uint32(itr->second);
        else
            blue += uint32(std::llabs(itr->second));
    }

    total = red + blue;

    if (total == 0)
        return;

    for (auto itr = _gambleMap.begin(); itr != _gambleMap.end(); ++itr)
    {
        Player* pl = ObjectAccessor::FindPlayer(ObjectGuid(itr->first));

        if (!pl)
            continue;

        if (redwin)
        {
            if (itr->second > 0)
            {
                if (red > 0)
                {
                    uint32 x = uint32(itr->second) * total / red;

                    // ★ [不可表达 1] 旧核心: `sCF->UpdateTokenAmount(pl, x, true, "竞技场决斗赌博获胜")`
                    //   积分属经济域(尚未落地) ⇒ 见文件头 [不可表达]。本行保留只为对照。
                    LOG_WARN("modules.zh-instance",
                             "ArenaDuel 下注派奖被跳过: 积分(经济域)尚未迁移(序位 47b-3 [不可表达 1])。");
                    (void)x;

                    pl->GetSession()->SendAreaTriggerMessage("压注[红队]成功，获得{}[积分]", x);
                }
            }
            else
                pl->GetSession()->SendAreaTriggerMessage(std::string_view("压注[蓝队]失败"));
        }
        else
        {
            if (itr->second < 0)
            {
                if (blue > 0)
                {
                    uint32 x = uint32(std::llabs(itr->second)) * total / blue;

                    // ★ [不可表达 1](同上)
                    LOG_WARN("modules.zh-instance",
                             "ArenaDuel 下注派奖被跳过: 积分(经济域)尚未迁移(序位 47b-3 [不可表达 1])。");
                    (void)x;

                    pl->GetSession()->SendAreaTriggerMessage("压注[蓝队]成功，获得{}[积分]", x);
                }
            }
            else
                pl->GetSession()->SendAreaTriggerMessage(std::string_view("压注[红队]失败"));
        }
    }
}
