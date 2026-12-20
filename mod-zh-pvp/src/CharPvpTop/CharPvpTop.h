// ==================================================================================================
// mod-zh-pvp / B7 · 序位 63 CharPvpTop(比武大会 / PVP 排行榜) —— 业务层
//
// 旧核心形态
// --------------------------------------------------------------------------------------------------
//   `Custom/CharPvpTop/` = CharPvpTop.h(92 行) + CharPvpTop.cpp(507 行), 活行 ~600/600。
//   玩法: 玩家在 NPC(`npc_top`)报名 → 活动开启时把**报名者按 2 人一组随机配对**、强制开一场
//   决斗 → 输的那个拿到"当前剩余人数"作为名次、从池子里移除 → 池子只剩 1 人时该人夺冠、
//   活动自动收工 → 冠军按 `_活动_比武大会` 的配置拿"称号光环 + 称号文本"; 其他人可去 NPC 领
//   自己名次对应的物品奖励; NPC 里还能看"排行榜前 10 名"(名次 → 角色名)。
//
// 启用性考古(三层全活 —— 必须迁移, 不是死序位)
// --------------------------------------------------------------------------------------------------
//   装载 `DataLoader.cpp:272 sCharPvpTop->LoadTopSys()`
//     → 世界库 `_活动_比武大会`(4 列) + 角色库 `_xlchar`(全表: 名次/称号/上一届名次)
//   注册 `ScriptLoader.cpp:179/918 AddSC_CharPvpTop()` → 体内 `new custom_top_group()`
//     (CreatureScript, 脚本名 **`npc_top`** —— 与线上 `creature_template.ScriptName` 的隐式契约)
//   消费 **七处全活**:
//     `World.cpp:2207`(1 秒心跳 → `PVPupdate`) / `World.cpp:3314`(装载时扫 `_xlchar` 建排行榜)
//     `Player.cpp:18758`(登录读 `_xlchar` 5 列)
//     `Player.cpp:8194`(区域切换: 离开比武场 ⇒ `DuelComplete(DUEL_FLED)`)
//     `Player.cpp:8589`(决斗结束: 名次结算 + 冠军判定)
//     `Player.cpp:21669/21685`(决斗倒计时: 场内 10 秒 / 场外 3 秒; 开局刷可见性)
//     `GameEventMgr.cpp:138/200`(活动开战 / 收工)
//   ⚠️ 另有 `Object.cpp:1603`(第九处) —— 见"★ 已知差异 1", 那处**无钩子**。
//
// 核心类扩展 -> 模块自管(零核心改动)
// --------------------------------------------------------------------------------------------------
//   旧核心直接给**核心类 `Player`** 加了 7 个字段(`Player.h:1330-1334`), 还给核心结构
//   `DuelInfo` 加了 1 个字段(`Player.h:319/327 istop`):
//       字段  `m_topteam` / `m_topmc` / `m_lasttopmc` / `m_toptitle` / `setpvptime` /
//             `m_toptime` / `m_sendtoptitle`;  `DuelInfo::istop`
//   新架构不能给核心类加成员 ⇒ 全部搬进本类的 `TopPlayerState`, 存进
//   `m_players`(`std::unordered_map<ObjectGuid, TopPlayerState>`, **只存值不存裸 `Player*`**),
//   `OnLogout` 里 erase(手动 GC)。字段名逐位对应关系见 `struct TopPlayerState`。
//
// ★ 钩子映射(七处消费点 -> 七个钩子; 详细对照见 CharPvpTopHooks.cpp 文件头)
// --------------------------------------------------------------------------------------------------
//   `World.cpp:2207`  -> WorldScript::OnUpdate             (1s 累加器在业务层内)
//   `World.cpp:3314`  -> WorldScript::OnLoadCustomDatabaseTable(与装载口同一处)
//   `Player.cpp:18758`-> PlayerScript::OnPlayerLogin
//   `Player.cpp:8194` -> PlayerScript::OnPlayerUpdateArea  (oldArea == 比武场 area)
//   `Player.cpp:8589` -> PlayerScript::OnPlayerDuelEnd     (⚠️ 落点更早, 见"已知差异 3")
//   `Player.cpp:21685`-> PlayerScript::OnPlayerDuelStart
//   `GameEventMgr.cpp:138/200` -> GameEventScript::OnStart / OnStop
//   剩下一处 `Player.cpp:21669`(场内 10 秒倒计时)**不需要钩子** —— 旧核心是改核心
//   `Player::UpdateDuelFlag` 的等待秒数; 新架构里"比赛决斗"是**本模块自己创建**的,
//   直接把它创建时的 `DuelInfo::StartTime` 设成 `now + 10` 即可(见 `StartTournamentDuel`)。
//
// ★ 已知差异(不可表达 / 落点差, 全部登记在 features.txt 序位 63 节)
// --------------------------------------------------------------------------------------------------
//   [1] ★ **"非同队互相隐身"丢失(不可表达)**: 旧核心在 `Object.cpp:1603-1645`(核心函数
//       `WorldObject::CanSeeOrDetect` 内)插入了一段"比赛期间、场内、两名玩家都在决斗中且
//       `m_topteam` 不同 ⇒ 互相看不见"的判断 —— 这是本玩法"盲打对阵"的观感本体。
//       新核心**没有任何可见性钩子**(`Scripting/ScriptDefines/WorldObjectScript.h` 只有
//       Create/Destroy/SetMap/ResetMap/Update 五个; `ScriptMgr.h` 里带 Visible 字样的三个
//       (`OnPlayerNotVisibleGloballyFor` / `OnPlayerSetServerSideVisibility[Detect]`)语义都不是它:
//       前者只服务 Who/频道/好友列表的 GM 隐身, 后者是"我对外隐身"的单向标志, 无法表达
//       "对甲可见、对乙不可见"的**成对**关系)。⇒ 只能登记差异, 不发明机制(不擅自改用相位/隐身光环)。
//   [2] **称号前缀不显示(不可表达)**: 旧核心把称号写进**全局玩家数据**
//       (`sWorld->UpdateTopPlayerData` → `GlobalPlayerData.topname`), 再由核心在角色名/Who/频道
//       前缀处显示。`GlobalPlayerData` 在新核心**整体不存在**(§6 映射表已定其读口为
//       `sCharacterCache`, 而 `CharacterCacheEntry` 无 topname 字段), 且它的消费点全在核心内部、
//       无钩子。⇒ **称号数据照存照写、称号光环照发、夺冠公告照播**, 只是不在名字前显示前缀。
//   [3] **决斗结算的落点更早**: 旧核心那段在 `Player::DuelComplete` **尾部**(`PLAYER_DUEL_TEAM`
//       已清零、`duel` 即将 `delete` 之前); 新核心唯一的钩子 `OnPlayerDuelEnd` 在
//       `Player.cpp:6619`, 位于 `switch (type)` 清理**之前** ⇒ 结算时两名玩家的
//       `PLAYER_DUEL_TEAM` 尚未清零(旧核心是 0)。结算本身只读写本模块状态 + 发包, 不受影响。
//   [4] **普通 `/duel` 在比武场内不再被拉长到 10 秒**: 旧核心是改核心 `UpdateDuelFlag`
//       的等待秒数, 对"场内任何人发起的任何决斗"都生效; 新架构只能让**本模块创建的比赛决斗**
//       走 10 秒(见钩子映射末条), 亲手 `/duel` 仍走新核心默认的 3 秒。
//
// ★ 线程安全(并发红线)
// --------------------------------------------------------------------------------------------------
//   本条目的钩子散布在三个线程上:
//     * 世界线程   —— `Load` / `Update` / `StartEvent` / `StopEvent`
//     * 世界会话线程 —— `OnLogin` / `OnLogout` / gossip 分发(`NpcGossipHello/Select`)
//     * 地图更新线程(MapUpdater 多线程并行) —— `OnAreaChange` / `OnDuelStart` / `OnDuelEnd`
//   ⇒ 全部可变状态由 `m_mutex` 保护, **临界区只做读改写**, 发包 / 发公告 / 写库 /
//   `DuelComplete` / `StopEvent` 一律放到锁外。
//   ⚠️ 死锁警戒: `OnDuelEnd` 会调 `sGameEventMgr->StopEvent()`, 它**同步回调**
//      `GameEventScript::OnStop` ⇒ `CharPvpTop::StopEvent`(再次取 `m_mutex`)。
//      `std::mutex` 不可重入 ⇒ 两处都必须在**不持锁**的状态下调用(本实现靠"锁内收集、
//      锁外执行"的工作清单模式保证)。
// ==================================================================================================

#ifndef MOD_ZH_PVP_CHARPVPTOP_H
#define MOD_ZH_PVP_CHARPVPTOP_H

#include "Define.h"
#include "MyString.h"   // CORE_STR_TYPES(TOP_STR_100..102) —— mod-zh-base 序位 1
#include "ObjectGuid.h"
#include "Player.h"     // DuelCompleteType / DuelState / DuelInfo
#include "Switch.h"     // SwithTypes(TOP_93..TOP_97) —— mod-zh-base 序位 2

#include <atomic>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Creature;
class GameObject;

namespace CharPvpTopConst
{
    // ---- `_xlchar.top` 列的两个哨兵值(旧核心全文裸写 999 / 0) ----
    constexpr uint32 RANK_NONE       = 0;    // 无名次(未报名 / 已领奖 / 已淘汰)
    constexpr uint32 RANK_SIGNED_UP  = 999;  // 已报名、等配对("报名成功"的标记值)

    // ---- 旧 `SwithTypes` 的 5 个键 -> 用途别名(旧核心在调用点直接写裸枚举) ----
    constexpr SwithTypes SW_EVENT_ID      = TOP_93;  // 比武大会的 GameEvent ID
    constexpr SwithTypes SW_ARENA_AREA    = TOP_94;  // 比武场 area id(全场判据)
    constexpr SwithTypes SW_ROUND_SECONDS = TOP_95;  // 每轮间隔秒数
    constexpr SwithTypes SW_ARENA_GO      = TOP_96;  // 比武场中心的 GameObject guid
    constexpr SwithTypes SW_MIN_SIGNED_UP = TOP_97;  // 开赛最低报名人数

    // ---- 旧 `MyString` 的 3 条文本 -> 用途别名 ----
    constexpr CORE_STR_TYPES TXT_ROUND_STARTED = TOP_STR_100;  // "第 N 轮开始"
    constexpr CORE_STR_TYPES TXT_CHAMPION      = TOP_STR_101;  // "XX 夺得冠军"
    constexpr CORE_STR_TYPES TXT_TOO_FEW       = TOP_STR_102;  // "报名人数不足 N, 比赛取消"

    // ---- gossip 文本 ID 与动作号(旧核心裸数字; 动作号全文只有 1..5 五个) ----
    constexpr uint32 MENU_TEXT_ID       = 20000;  // 旧 `SEND_GOSSIP_MENU(20000, ...)`
    constexpr uint32 ACTION_REFRESH     = 1;      // 刷新回主菜单
    constexpr uint32 ACTION_CLAIM       = 2;      // 领取名次奖励
    constexpr uint32 ACTION_SIGN_UP     = 3;      // 报名
    constexpr uint32 ACTION_SHOW_BOARD  = 4;      // 看排行榜
    constexpr uint32 ACTION_BACK        = 5;      // 排行榜里任意一行 -> 回主菜单

    // ---- 其它裸常量 ----
    constexpr uint32 CHAMPION_SPELL = 47292;  // 夺冠时的胜利法术(旧核心硬编码)
    constexpr uint32 BOARD_MAX_ROWS = 10;     // 排行榜只显示前 10 名
}

// 配置行(旧 `CTopSys`, `CharPvpTop.h:10-16`)。
//
// ⚠️ `entry` 是**旧核心的死字段**: `LoadTopSys` 把它从 `_活动_比武大会.entry` 读进来, 但全仓
//    **没有任何一处读它**(表的真实语义键是"第 N 名", 即下面 `m_confs` 的 map 键)。
//    这里**保留字段**以维持 SELECT 列序与配置行的完整性, 但明确标注为死字段 —— 删除它会让
//    "配置表第 1 列是什么"变得无从对照。
struct TopRankConf
{
    uint32 entry = 0;      // 死字段, 见上
    std::string text;      // 该名次的称号文本(旧 `text`)
    uint32 itemId = 0;     // 该名次的奖励物品(旧 `itemid`)
    uint32 buffs = 0;      // 该名次的称号光环(旧 `buffs`)
};

// 单个角色的比赛状态 —— 旧核心挂在 `Player` 上的 7 个字段 + `DuelInfo::istop` 的合并体。
struct TopPlayerState
{
    uint32 topTeam = 0;                // 旧 `m_topteam`: 本轮配对的队伍号(0 = 未在队)
    uint32 topRank = 0;                // 旧 `m_topmc`: 0 无名次 / 999 已报名 / 1..N 名次
    uint32 lastTopRank = 0;            // 旧 `m_lasttopmc`: 上一届(用于领称号光环)
    std::string topTitle;              // 旧 `m_toptitle`: 当前称号文本
    bool   pvpTimeSet = false;         // 旧 `setpvptime`: 开局是否还需要刷一次可见性
    time_t topTime = 0;                // 旧 `m_toptime`
    bool   sendTopTitle = false;       // 旧 `m_sendtoptitle`
    bool   inTopDuel = false;          // 旧 `DuelInfo::istop`: 当前这场决斗是否比赛决斗

    // [跨序位] 序位 62 GvgSys 要的两列 —— 本序位是角色库 `_xlchar` 的**唯一读写方**,
    // 所以在这里顺带存下、由 GvgSys 通过 `GetGuildTimes` 取走(兑现序位 62 的跨序位待办:
    // 同一张表不再在登录路径上被查两遍)。语义见 GvgSys.h "★ 已知死路径 1"。
    uint32 guildJoinTime = 0;          // 旧 `_xlchar.inguildtime`
    uint32 lastRewardTime = 0;         // 旧 `_xlchar.lqguildtime`
};

class CharPvpTop
{
public:
    static CharPvpTop* instance()
    {
        static CharPvpTop instance;
        return &instance;
    }

    // ---- 装载(世界库 `_活动_比武大会` + 角色库 `_xlchar` 全表) ----
    // 旧核心分两处: `DataLoader.cpp:272 LoadTopSys()`(世界库) 与 `World.cpp:3314`(角色库全表)。
    // 这里合成**同一个装载口**(都在"自定义表装载"阶段)。
    void Load();

    // ---- 世界 1 秒心跳(旧 `World.cpp:2207 sCharPvpTop->PVPupdate()`) ----
    void Update(uint32 diff);

    // ---- 玩家生命周期(PlayerScript) ----
    void OnLogin(Player* player);
    void OnLogout(Player* player);

    // ---- 区域切换(旧 `Player.cpp:8194`, 在 `Player::UpdateArea` 内) ----
    void OnAreaChange(Player* player, uint32 newArea, uint32 oldArea);

    // ---- 决斗开始 / 结束(旧 `Player.cpp:21685` / `Player.cpp:8589`) ----
    void OnDuelStart(Player* player1, Player* player2);
    void OnDuelEnd(Player* winner, Player* loser, DuelCompleteType type);

    // ---- 活动开战 / 收工(旧 `GameEventMgr.cpp:138` / `:200`) ----
    void StartEvent(uint16 eventId);
    void StopEvent(uint16 eventId);

    // ---- 接引 NPC(`npc_top` 的 CreatureScript; 旧 `custom_top_group`) ----
    bool NpcGossipHello(Player* player, Creature* creature);
    bool NpcGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action);

    // ---- [跨序位] 序位 62 GvgSys 的 `_xlchar.inguildtime` / `lqguildtime` 读取口 ----
    // 返回 false = 该角色没有状态记录(未登录过 / 已登出)。
    bool GetGuildTimes(ObjectGuid guid, uint32& joinTime, uint32& rewardTime) const;

    // 活动是否进行中(无锁读, 供若干快路径使用)。
    bool IsEventActive() const { return m_eventActive.load(std::memory_order_relaxed); }

private:
    CharPvpTop() = default;
    ~CharPvpTop() = default;
    CharPvpTop(CharPvpTop const&) = delete;
    CharPvpTop& operator=(CharPvpTop const&) = delete;

    // ---- 状态容器访问(**要求调用方已持 `m_mutex`**) ----
    // ⚠️ 两个助手都返回**指针**, 语义不同, 别混:
    //    * `StateLocked`      —— 按需创建(**永不返回 nullptr**) ⇒ 调用方直接 `*` / `->` 解引用。
    //    * `FindStateLocked`  —— 只查不建(**可能返回 nullptr**) ⇒ 必须判空。
    //    需要一个"可改写的、已存在的"状态时用**非 const 重载**(`OnDuelStart` 那条路径读改
    //    `pvpTimeSet`); 只读路径(`GetGuildTimes() const`)走 const 重载。
    //    (旧核心这些字段长在 `Player` 对象上, 永远"存在"; 换成 map 后"存在性"才成为显式概念。)
    TopPlayerState*       StateLocked(ObjectGuid guid);
    TopPlayerState*       FindStateLocked(ObjectGuid guid);
    TopPlayerState const* FindStateLocked(ObjectGuid guid) const;
    TopRankConf const* FindConfLocked(uint32 rank) const;

    // ---- 开关 / 文本取值(把 `int32 -> uint32` 的转换收敛到一处) ----
    static uint32 Sv(SwithTypes type);
    static std::string Txt(CORE_STR_TYPES id);

    // ---- 装载的两半 ----
    void LoadRankConfig();       // 世界库 `_活动_比武大会`(4 列, 按轮序号建键)
    void LoadCharacterTops();    // 角色库 `_xlchar` 全表 -> `m_topBoard`(名次 -> 角色 GUID)

    // ---- 心跳的两半 ----
    void ExpireRoundDuels();     // 旧 `PVPupdate` 的"到点裁掉血少的"部分
    void RollTopTeamID();        // 旧 `PVPupdate` 调用的配对 + 开赛人数检查

    // ---- 配对与开赛 ----
    void UpdateCharTopData();    // 旧 `UpdateCharTopData`: 重建"池子"(还在场内的报名者)
    // 旧 `SengPVPgo`: 把两人送进一场"比赛决斗"。
    // [收敛] 旧核心先把配对写进 `VCtopCustom[teamid]`、再让 `SengPVPgo(teamid)` 读回来 ——
    // 一个只在同一次循环迭代内转手的成员容器 ⇒ 改成直接传参, 容器整个删掉(`VCTopSys` 仍在,
    // 那是**配置**表, 名字相近但无关)。
    void StartTournamentDuel(uint32 teamId, uint32 guidLow1, uint32 guidLow2);

    // ---- 场内判定 ----
    bool IsInArenaArea(Player* player) const;  // 旧 `GetAreaId() == TOP_94`

    // ---- 称号 / 光环 ----
    // 旧 `SendTopTitle` + `SendAndClearTopBuff` 的合并实现(后者的函数体已并入前者, 见
    // CharPvpTop.cpp 的说明; 它那个从未被读的 `onlyph` 形参即缺陷 [1])。
    void SendTopTitle(bool apply);

    // ---- 比武场的那个 GameObject(旧 `SpawnGob`) ----
    // `create = true` 造一个新的并记进 `m_arenaGob`; `false` 按 `m_arenaGob` 取现有的。
    GameObject* GetArenaGob(bool create);

    // ---- 池子(旧 `_charTopMaxMap` 的等价物) ----
    // 旧 `GetTopMax()` = 池子大小 = "当前还剩多少人" = 输家拿到的名次。
    size_t GetTopPoolSizeLocked() const;
    // 旧 `DeleteTopData(guid)` —— 只从**池子**里摘掉(不动 `m_roundCandidates`; 后者每轮重建)。
    void   RemoveFromPoolLocked(uint32 guidLow);

    // ---- gossip 的四个动作(旧 `OnGossipSelect` 里的 4 个分支) ----
    void ShowBoardMenu(Player* player, Creature* creature);
    void ClaimReward(Player* player, Creature* creature);
    void SignUp(Player* player, Creature* creature);

    // ---- 角色库 `_xlchar` 的写口(旧核心 5 处裸 PExecute -> 4 个具名写口) ----
    void PersistClearAllLastTop();                              // 无 WHERE
    void PersistClearAllTitles();                               // 无 WHERE
    void PersistTopOnly(uint32 guidLow, uint32 top);
    void PersistTopAndLastTop(uint32 guidLow, uint32 top, uint32 lastTop);

    // ---- 私有状态 ----
    // 配置: 名次 -> 配置行
    std::map<uint32, TopRankConf> m_confs;
    // 称号光环全集(旧 `topbufflists`): 用于"把不属于当前名次的光环摘掉"
    std::unordered_set<uint32> m_allBuffs;
    // 排行榜(旧 `m_playertopph`): 名次 -> 角色 GUID(low)
    std::map<uint32, uint32> m_topBoard;
    // 参战池(旧 `_charTopMaxMap`): 还在场内、尚未被淘汰的报名者 GUID(low)
    std::vector<uint32> m_topPool;
    // 本轮配对的数据源(旧 `_charTopDataMap`): 每轮 `UpdateCharTopData` 重建
    std::vector<uint32> m_roundCandidates;
    // 每位玩家的状态(见 `TopPlayerState`)
    std::unordered_map<ObjectGuid, TopPlayerState> m_players;
    // 比武场 GO(旧 `topGobGuid`)
    ObjectGuid m_arenaGob;

    // 心跳状态(旧 `topevent` / `pvptime` / `pvpcount` / `isfirst`)
    std::atomic<bool> m_eventActive{ false };
    time_t m_roundStart = 0;   // 旧 `pvptime`
    uint32 m_roundCount = 0;   // 旧 `pvpcount`

    // 1 秒节拍累加器(旧核心由 `World::m_timers[WUPDATE_1_SECS]` 提供)
    uint32 m_updateAccumulator = 0;

    mutable std::mutex m_mutex;
};

#define sCharPvpTop CharPvpTop::instance()

#endif
