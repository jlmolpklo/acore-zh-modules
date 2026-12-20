// ==================================================================================================
// mod-zh-pvp / B7 · 序位 63 CharPvpTop(比武大会 / PVP 排行榜) —— 业务层实现
//
// 文件内导航
// --------------------------------------------------------------------------------------------------
//   1) 无名命名空间: 全服公告 / 按 GUID 取角色名 / "随机取一个并从池中移除"(旧配对算法的收敛)
//   2) 装载: `Load` / `LoadRankConfig` / `LoadCharacterTops`
//   3) 取值助手: `Sv`(开关) / `Txt`(文本库)
//   4) 玩家生命周期: `OnLogin` / `OnLogout` / `GetGuildTimes`
//   5) 心跳: `Update` / `ExpireRoundDuels` / `RollTopTeamID` / `UpdateCharTopData` / `StartTournamentDuel`
//   6) 区域切换: `OnAreaChange`
//   7) 决斗: `OnDuelStart` / `OnDuelEnd`
//   8) 活动开停: `StartEvent` / `StopEvent`
//   9) 比武场 GO: `GetArenaGob`
//  10) 称号 / 光环: `SendTopTitle` / `ClearTopBuff`
//  11) gossip: `NpcGossipHello` / `NpcGossipSelect` / `ShowBoardMenu` / `ClaimReward` / `SignUp`
//  12) 角色库 `_xlchar` 的四个具名写口
//
// ★ 已修复的旧核心缺陷(5 处)
// --------------------------------------------------------------------------------------------------
//   [1] **死参数**: `SendAndClearTopBuff(Player*, bool onlyph)` 的 `onlyph` 在函数体里**从未被读**。
//       旧的 `SendTopTitle` 两处调用点都不传它(用默认值 `false`), 而默认值也不影响任何行为
//       ⇒ 直接删参, 改名 `ClearTopBuff`。
//   [2] **装载日志的表名与计数都是错的**: 旧核心打印 "读取自定义功能数据表**1_topsys**", 而实际
//       读的是 `_活动_比武大会`(写错表名 100%); 且计数变量 `nCount` 从 1 起算、循环里自增,
//       打出来的是 **实际条数 + 1**。⇒ 改成 `LOG_INFO` + 真实表名 + 真实条数。
//   [3] **潜在 UB: 配对的局部变量未初始化**: `RollTopTeamID` 里写的是 `uint32 pl1, pl2;`,
//       若"掷出的下标在线性扫描里没命中"(理论上不可达, 但代码路径上没有任何保证), 就会拿
//       **未初始化值**去配队。⇒ `PickAndRemoveRandom` 找不到时返回 0, 调用方按"配对失败"跳过。
//       ⚠️ **刻意保留旧算法与随机数消耗序列**(先掷下标、再线性扫描、再 erase; 每组恰好消耗
//       `urand` 两次) —— 项目 RNG 纪律: 换洗牌算法会改变**全局**随机序列, 扰动同一 tick 里
//       其它玩法的结果。所以这里**只**消除 UB, 不"顺手优化"。
//   [4] **排行榜容器的名次 0 污染 + 显示范围由 `.size()` 决定**:
//       旧核心在 `LoadCharacterTops`(启动扫表)与登录读表时**无条件**执行
//       `m_playertopph[m_lasttopmc] = guid` ⇒ `lasttop = 0`(所有没打过比赛的人)会往排行榜里塞
//       一条 "第 0 名"; 于是 `m_playertopph.size()` 几乎永远非 0(让"暂无排行榜"分支不可达),
//       而显示循环 `for (i = 1; i < size + 1; ++i)` 又**按 size 截断** ⇒ 名次键不连续时
//       (如键只有 1/3/5, size = 3)会漏显第 5 名; 更糟的是循环体里用
//       `m_playertopph[i]`(`std::map::operator[]`)去查 —— **查不到就往容器里插一条 0**,
//       显示过程中改动被显示的容器。
//       ⇒ 三处一起修: ① 只在 `lasttop != 0` 时登记; ② 显示改成"按名次升序遍历真实键";
//         ③ 查找改 `find`, 不再用 `operator[]`。显示结果与旧核心在"名次连续"时一致,
//           在"名次不连续"时**更完整**(旧核心会漏显), 详见 features.txt 序位 63 节 (5)。
//   [5] **配对失败却先把两人标成"在队"**: 旧 `SengPVPgo` 把
//       `pl1->m_topteam = pl2->m_topteam = teamid;` 写在 `GameObject* obj = ...; if (!obj) return;`
//       **之前** ⇒ 比武场 GO 取不到时, 两个人被标进本队却没有决斗。`m_topteam` 正是"非同队互相
//       隐身"(见"已知差异 1")与 `inTopDuel` 判据的来源, 半截状态会污染后续判断。
//       ⇒ 把"入队"挪到 GO 判空之后。
//
// ★ 刻意**不**改的旧行为(避免后人以为漏了)
// --------------------------------------------------------------------------------------------------
//   * `SendTopTitle(true)` 里那句 `ToggleDND()` —— 每次活动开战/收工都会**翻转一次**
//     "请勿打扰"标志。看着像误用(它出现在"刷新名字"的上下文里), 但旧核心如此, 逐位保留。
//   * `update _xlchar set lasttop = 0` 与 `set lasttop = 0,toptitle = ''` **都没有 WHERE**
//     ⇒ 意图就是"全表清零"(清掉上一届的称号与名次), 保留。
//   * `SendTopTitle(false)` 分支**不**清 `_xlchar`, 也**不**重置 `lastTopRank`
//     (`(true)` 分支才重置) —— 这是"守方守住"与"攻方夺冠"两条路的不对称, 逐位保留。
//   * 领奖(gossip action 2)时, 旧核心**不校验**该名次是否配了奖励物品: `FindTopSys` 取不到或
//     `itemid` 为 0 就静默不发物品, 但**仍然**把名次清 0 并回一句"领取成功"。
//     这是"玩家点了就消耗名次"的语义 ⇒ 逐位保留(不擅自加校验)。
//   * 比赛决斗结束时把双方血/蓝回满 + `RemoveArenaSpellCooldowns` —— **新核心的
//     `Player::DuelComplete` 已经不做这件事**(核对过 `Player.cpp:6586-6729` 全文,
//     唯一的 `SetHealth(GetMaxHealth())` 在 `Player::ResetAllPowers` 里, 与决斗无关),
//     而旧核心在比赛分支里做了 ⇒ 本模块**必须**替它做, 否则会引入一个"看不见的差异"。
//
// ★ 只写不读的旧字段(登记, 不删)
// --------------------------------------------------------------------------------------------------
//   `m_toptime` / `m_sendtoptitle` / `isfirst` —— 全仓 grep 只有"初始化"与"赋值", **零读取方**。
//   三者都随 `TopPlayerState` 一起保留(前两个保留为字段并照写; `isfirst` 连写入点都只是
//   `= true`, 且本模块的活动开停已由 `m_eventActive` 表达 ⇒ 直接不迁, 在此登记)。
// ==================================================================================================

#include "CharPvpTop.h"
#include "../GvgSys/GvgSys.h"   // [跨序位] 把 `_xlchar` 的两列推给序位 62(模块内相对 include)

#include "CharacterCache.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "GameEventMgr.h"
#include "GameObject.h"
#include "GameObjectData.h"
#include "GossipDef.h"          // GOSSIP_ICON_CHAT
#include "ItemTemplate.h"
#include "Log.h"
#include "Map.h"
#include "MapMgr.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Random.h"
#include "ScriptedGossip.h"
#include "World.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

#include <algorithm>
#include <utility>

// ==================================================================================================
//  1) 无名命名空间
// ==================================================================================================

namespace
{

// 全服公告(旧 `sWorld->SendServerMessage(SERVER_MSG_STRING, sString->Format(...))`)。
void Broadcast(std::string const& text)
{
    sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, text);
}

// 按 low guid 取角色名。
//
// ⚠️ 旧核心是从**全局玩家数据**里取(`GlobalPlayerData.name`, `World.cpp:3314` 那份
//    `_customtopname` 的同源容器)。`GlobalPlayerData` 在新核心**整体不存在**(§6 映射表已定
//    其读口为 `sCharacterCache`), 所以这里走角色缓存 —— 见文件头"已知差异 2"。
//    取不到时返回空串, 调用方据此跳过该行(旧核心是 `if (playerData)`)。
std::string PlayerNameByLowGuid(uint32 guidLow)
{
    std::string name;
    sCharacterCache->GetCharacterNameByGuid(ObjectGuid::Create<HighGuid::Player>(guidLow), name);
    return name;
}

// 旧核心的"从候选池里随机取一个并摘掉": **先掷下标, 再线性扫描到该下标, 再 erase**。
//
// ⚠️ 逐字保留这个掷法(而不是换成洗牌) —— 每组配对恰好消耗 `urand` 两次, 这是**全局**共享的
//    随机序列, 换算法会扰动同一 tick 里其它玩法的结果(项目 RNG 纪律, 同序位 62 的
//    `IsInDistTELENPC` 保留 `urand(4, 10)` 的处置)。
//    只多了一句"扫描没命中就返回 0"——旧核心此处会拿未初始化的局部变量去配队(缺陷 [3])。
uint32 PickAndRemoveRandom(std::vector<uint32>& pool)
{
    if (pool.empty())
        return 0;

    uint32 const roll = urand(0, uint32(pool.size()) - 1);
    uint32 idx = 0;
    for (std::vector<uint32>::iterator itr = pool.begin(); itr != pool.end(); ++itr, ++idx)
    {
        if (idx != roll)
            continue;

        uint32 const picked = *itr;
        pool.erase(itr);
        return picked;
    }

    return 0;
}

} // namespace

// ==================================================================================================
//  2) 装载
// ==================================================================================================

void CharPvpTop::Load()
{
    // 旧核心分两处装载: `DataLoader.cpp:272 LoadTopSys()`(世界库配置) 与
    // `World.cpp:3311-3320`(角色库 `_xlchar` 全表 -> 排行榜)。这里合成一个装载口。
    LoadRankConfig();
    LoadCharacterTops();
}

void CharPvpTop::LoadRankConfig()
{
    // 旧 `LoadTopSys`: `SELECT entry,name,itemid,buff from _活动_比武大会`。
    // ⚠️ 键是**行序号**(旧 `nCount`, 从 1 起)而不是 `entry` 列 —— 语义是"第 N 名用的配置",
    //    所以 `entry` 列成了死字段(见 `TopRankConf::entry` 注释)。这里逐位保留这个键法。
    std::map<uint32, TopRankConf> confs;
    std::unordered_set<uint32> allBuffs;

    if (QueryResult result = WorldDatabase.Query("SELECT `entry`,`name`,`itemid`,`buff` FROM `_活动_比武大会`"))
    {
        uint32 rank = 1;
        do
        {
            Field* fields = result->Fetch();

            TopRankConf conf;
            conf.entry  = fields[0].Get<uint32>();
            conf.text   = fields[1].Get<std::string>();
            conf.itemId = fields[2].Get<uint32>();
            conf.buffs  = fields[3].Get<uint32>();

            allBuffs.insert(conf.buffs);
            confs.emplace(rank, conf);
            ++rank;
        } while (result->NextRow());

        // 缺陷 [2]: 旧核心这里打印的是写错的表名(`1_topsys`)与 "条数 + 1"。
        LOG_INFO("module.zh.pvp.charpvptop", "读取 `_活动_比武大会`, 共 {} 条配置", rank - 1);
    }
    else
    {
        LOG_INFO("module.zh.pvp.charpvptop", "读取 `_活动_比武大会`, 共 0 条配置");
    }

    std::lock_guard<std::mutex> guard(m_mutex);
    m_confs.swap(confs);
    m_allBuffs.swap(allBuffs);
}

void CharPvpTop::LoadCharacterTops()
{
    // 旧 `World.cpp:3314`: `SELECT guid, toptitle,lasttop FROM _xlchar GROUP BY guid`。
    //
    // ⚠️ `toptitle` **照读但不使用** —— 旧核心把它填进局部 `_customtopname`, 最终喂给
    //    `GlobalPlayerData.topname`(不可迁移, 见"已知差异 2")。这里保持 SELECT 列与 WHERE
    //    逐字一致, 只为"取到的行集与旧核心完全相同"; 真的要用它的那一步已随
    //    `GlobalPlayerData` 一起去掉。
    // ⚠️ `GROUP BY guid` 照留(在 guid 唯一时是 no-op)。它的存在意味着这张表若在
    //    `ONLY_FULL_GROUP_BY` 的 MySQL 上执行会报错 —— 但那是旧核心原有的 SQL, 迁移不擅自
    //    改写线上查询语义(§4.7: 该表全仓无 DDL, 主键事实不可考)。
    std::map<uint32, uint32> board;

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `guid`, `toptitle`, `lasttop` FROM `_xlchar` GROUP BY `guid`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 const guidLow = fields[0].Get<uint32>();
            uint32 const lastTop = fields[2].Get<uint32>();

            // 缺陷 [4]①: 旧核心无条件登记 ⇒ `lasttop = 0` 会污染成"第 0 名"。
            if (lastTop == CharPvpTopConst::RANK_NONE)
                continue;

            board[lastTop] = guidLow;
        } while (result->NextRow());
    }
    else
    {
        // ⚠️ 更正(2026-09-22): 本分支**只在"表存在但 0 行"时才会走到** ——
        //   旧注释写的"走到这个分支 = 模块 SQL 没导入"是**错的**: 表不存在时
        //   `MySQLConnection::_Query` 在 `mysql_query` 失败后调 `_HandleMySQLErrno`,
        //   `ER_NO_SUCH_TABLE` 落到 `case ER_NO_SUCH_TABLE`(MySQLConnection.cpp:628-635)
        //   ⇒ **LOG_FATAL + ABORT() 直接终止进程** ⇒ worldserver 起不来, 根本走不到这里。
        //   ⇒ 本表**必须存在**(DDL 已并入 `mod_zh_pvp_characters.sql` 的「存量表」段)。
        //   本序位是 `_xlchar` 的**唯一读写方**(序位 62 要的两列也经这里推给它)。
        LOG_INFO("server.loading", ">> `_xlchar` 表内无数据, 序位 63 的比武大会名次/称号不生效。");
    }

    std::lock_guard<std::mutex> guard(m_mutex);
    m_topBoard.swap(board);
}

// ==================================================================================================
//  3) 取值助手
// ==================================================================================================

uint32 CharPvpTop::Sv(SwithTypes type)
{
    // `Switch::GetValue` 返回有符号值; 旧核心在调用点裸用(隐式转 uint32)。
    // 这里把转换与"负数按 0 处理"收敛到一处, **不缓存**取值(见序位 62 的同类决定:
    // 缓存会把"本模块必须晚于 base 的 `Switch::Load()`"变成隐性顺序赌注)。
    int32 const value = sSwitch->GetValue(type);
    return value > 0 ? uint32(value) : 0;
}

std::string CharPvpTop::Txt(CORE_STR_TYPES id)
{
    // ⚠️ `CoreString::Format` 用的是**静态缓冲**(`MyString.cpp:31`)⇒ 必须立刻拷进 std::string。
    return std::string(sString->GetText(id));
}

// ==================================================================================================
//  3b) 状态容器访问与场内判据(**`*Locked` 一律要求调用方已持 `m_mutex`**)
// ==================================================================================================

TopPlayerState* CharPvpTop::StateLocked(ObjectGuid guid)
{
    // 旧核心这些字段长在 `Player` 对象上, 读到就是"这个人"; 换成 map 之后按需创建。
    // 用 `try_emplace`(而不是 `operator[]`)是为了让"创建"这件事显式可见。
    return &m_players.try_emplace(guid).first->second;
}

// 非 const 重载: 供"读改写一个**已存在**的状态"的路径使用(`OnDuelStart` 消费 `pvpTimeSet`)。
// ⚠️ 与 `StateLocked` 的区别是**不创建** —— 没有记录就返回 nullptr, 由调用方决定怎么办。
// (const 重载见下; 两个重载的实现逐字相同, 差别只在返回类型的 const 性。)
TopPlayerState* CharPvpTop::FindStateLocked(ObjectGuid guid)
{
    auto const itr = m_players.find(guid);
    return itr != m_players.end() ? &itr->second : nullptr;
}

TopPlayerState const* CharPvpTop::FindStateLocked(ObjectGuid guid) const
{
    auto const itr = m_players.find(guid);
    return itr != m_players.end() ? &itr->second : nullptr;
}

TopRankConf const* CharPvpTop::FindConfLocked(uint32 rank) const
{
    // 旧 `FindTopSys(entryID)` —— 全仓只有本类在用。
    auto const itr = m_confs.find(rank);
    return itr != m_confs.end() ? &itr->second : nullptr;
}

bool CharPvpTop::IsInArenaArea(Player* player) const
{
    // 旧核心把这个判据在 4 处各写一遍(`GetAreaId() == sSwitch->GetValue(TOP_94)`)。
    // 它**无副作用、无锁需求**, 所以保持 const 且不加锁(会被 `OnDuelStart` / `ExpireRoundDuels`
    // 这类已经在锁外跑完的快路径调用)。
    //
    // ⚠️⚠️ **本文件里 `SW_*` / `TXT_*` 一律必须写 `CharPvpTopConst::` 限定, 不能省** ——
    //     本 .cpp 第 74 行 include 了 `../GvgSys/GvgSys.h`, 而那个头把它的别名常量
    //     (`SW_EVENT_ID` / `SW_ROUND_SECONDS` / `SW_SCORE_STEP` …)**直接定义在全局作用域**
    //     (见 `GvgSys.h:166-182`, 它自己不带 namespace)。两个名字**同名不同值**:
    //         `CharPvpTopConst::SW_EVENT_ID`      = TOP_93 (比武大会的 GameEvent)
    //         `::SW_EVENT_ID`                     = GVG_109(攻城战的 GameEvent)   ← 会被静默选中
    //         `CharPvpTopConst::SW_ROUND_SECONDS` = TOP_95
    //         `::SW_ROUND_SECONDS`                = GVG_110
    //     ⇒ 不限定**能编过**(不是未声明), 但会读错开关槽: 比武大会去问"攻城战开着吗"、
    //       用攻城战的轮次间隔 ⇒ **全静默、零报错**。而 `SW_ARENA_AREA` / `SW_ARENA_GO` /
    //       `SW_MIN_SIGNED_UP` / `TXT_*` 在全局**没有**同名物 ⇒ 不限定直接 C2065。
    //     (同名遮蔽扫描见 features.txt 序位 63 节的编译修复小节。)
    return player && player->GetAreaId() == Sv(CharPvpTopConst::SW_ARENA_AREA);
}

size_t CharPvpTop::GetTopPoolSizeLocked() const
{
    // 旧 `GetTopMax() { return _charTopMaxMap.size(); }`。
    return m_topPool.size();
}

void CharPvpTop::RemoveFromPoolLocked(uint32 guidLow)
{
    // 旧 `DeleteTopData(guid)`: 只从 `_charTopMaxMap`(池子)里摘 —— 它**不动** `_charTopDataMap`
    // (`m_roundCandidates`), 后者每轮 `UpdateCharTopData` 重建。逐位保留这个不对称。
    m_topPool.erase(std::remove(m_topPool.begin(), m_topPool.end(), guidLow), m_topPool.end());
}

// ==================================================================================================
//  4) 玩家生命周期
// ==================================================================================================

void CharPvpTop::OnLogin(Player* player)
{
    // 旧 `Player.cpp:18757-18780`(在 `Player::LoadFromDB` 内)。
    //
    // ★ 本序位是角色库 `_xlchar` 的**唯一读写方** ⇒ 序位 62 的跨序位待办在这里兑现:
    //   一次查询取回全部 5 列, 其中 `inguildtime` / `lqguildtime` 推给 `GvgSys`
    //   (它原先自己又查了一遍同一条 row)。同一张表在登录路径上只被查一次。
    //
    // ⚠️ 旧核心用的是**同一个** `QueryResult` 上连调 5 次 `Fetch()` —— 那是安全的,
    //    因为旧核心的 `ResultSet::Fetch()` 只是 `return m_currentRow;`(**不前进**)。
    //    新核心逐列取值即可。
    ObjectGuid const guid = player->GetGUID();
    uint32 const guidLow = guid.GetCounter();

    uint32 topRank = 0;
    uint32 lastTopRank = 0;
    uint32 guildJoinTime = 0;
    uint32 lastRewardTime = 0;
    std::string topTitle;

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `top`,`toptitle`,`lasttop`,`inguildtime`,`lqguildtime` FROM `_xlchar` WHERE `guid` = {}",
            guidLow))
    {
        Field* fields = result->Fetch();
        topRank        = fields[0].Get<uint32>();
        topTitle       = fields[1].Get<std::string>();
        lastTopRank    = fields[2].Get<uint32>();
        guildJoinTime  = fields[3].Get<uint32>();
        lastRewardTime = fields[4].Get<uint32>();
    }
    else
    {
        // 旧核心: 没有行就补一行。
        CharacterDatabase.Execute("INSERT INTO `_xlchar` (`guid`) VALUES ({})", guidLow);
    }

    // 旧核心在 `if (m_lasttopmc)` 里做了一次 `sWorld->UpdateTopPlayerData(guid, cccc->text)` ——
    // 那是"把称号写进全局玩家数据"的动作, 随 `GlobalPlayerData` 一起去掉(见"已知差异 2")。

    // 旧 `if (m_topmc == 999 && sCharPvpTop->topevent) m_topmc = 0;`
    // —— 登录时若比赛正在进行, 把"上届遗留的已报名标记"清掉。
    if (topRank == CharPvpTopConst::RANK_SIGNED_UP && IsEventActive())
        topRank = CharPvpTopConst::RANK_NONE;

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        // `StateLocked` 返回指针且**永不返回 nullptr** ⇒ 直接解引用成引用别名(可读性)。
        TopPlayerState& state = *StateLocked(guid);
        state.topRank         = topRank;
        state.topTitle        = topTitle;
        state.lastTopRank     = lastTopRank;
        state.guildJoinTime   = guildJoinTime;
        state.lastRewardTime  = lastRewardTime;

        // 旧 `sCharPvpTop->m_playertopph[m_lasttopmc] = guid;`(缺陷 [4]①, 见文件头)。
        if (lastTopRank != CharPvpTopConst::RANK_NONE)
            m_topBoard[lastTopRank] = guidLow;
    }

    // [跨序位] 把 `_xlchar` 的两列交给序位 62 GvgSys(它不再自己查这张表)。
    sGvgSys->SetGuildTimes(guid, guildJoinTime, lastRewardTime);
}

void CharPvpTop::OnLogout(Player* player)
{
    // 旧核心**没有**这一步 —— 那些字段挂在 `Player` 对象上, 对象销毁即随之消失。
    // 改成模块自管容器后必须自己回收(同序位 62 的"手动 GC")。
    std::lock_guard<std::mutex> guard(m_mutex);
    m_players.erase(player->GetGUID());
}

bool CharPvpTop::GetGuildTimes(ObjectGuid guid, uint32& joinTime, uint32& rewardTime) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    TopPlayerState const* state = FindStateLocked(guid);
    if (!state)
        return false;

    joinTime   = state->guildJoinTime;
    rewardTime = state->lastRewardTime;
    return true;
}

// ==================================================================================================
//  5) 心跳
// ==================================================================================================

void CharPvpTop::Update(uint32 diff)
{
    // 旧 `World.cpp:2206-2209`: `if (m_timers[WUPDATE_1_SECS].Passed()) { Reset(); sCharPvpTop->PVPupdate(); }`
    m_updateAccumulator += diff;
    if (m_updateAccumulator < 1000)
        return;

    m_updateAccumulator = 0;

    // 旧 `PVPupdate`: `if (topevent) { if (now >= pvptime + GetValue(TOP_95)) { ... } }`
    if (!IsEventActive())
        return;

    time_t roundStart = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        roundStart = m_roundStart;
    }

    time_t const now = time(nullptr);
    if (now < roundStart + time_t(Sv(CharPvpTopConst::SW_ROUND_SECONDS)))
        return;

    ExpireRoundDuels();
    RollTopTeamID();

    // 旧核心把 `pvptime = now` 写在 `RollTopTeamID()` **之后**。
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_roundStart = now;
    }
}

void CharPvpTop::ExpireRoundDuels()
{
    // 旧 `PVPupdate` 的前半段: 到点了就把"还在场内决斗、但血量落后(或同百分比但血量少)"的
    // 那一方判负(`DuelComplete(DUEL_FLED)`), 让本轮尽快收敛。
    uint32 const arenaArea = Sv(CharPvpTopConst::SW_ARENA_AREA);

    // 1) 锁内: 拷一份"当前还在池子里的人"的快照(旧 `Isintop(guid)` 读的就是池子)。
    std::vector<ObjectGuid> candidates;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        candidates.reserve(m_topPool.size());
        for (uint32 low : m_topPool)
            candidates.push_back(ObjectGuid::Create<HighGuid::Player>(low));
    }

    // 2) 锁外: `DuelComplete` 会同步回调 `OnDuelEnd`(而它要取锁) ⇒ 必须一路无锁。
    //    ⚠️ 每次迭代都重新读 `player->duel` —— 上一轮迭代的 `DuelComplete` 会把这一对双方的
    //       `duel` 一起 `reset()`, 未重新判空就会解引用已释放的 `DuelInfo`。
    for (ObjectGuid const& guid : candidates)
    {
        Player* player = ObjectAccessor::FindConnectedPlayer(guid);
        if (!player || !player->IsInWorld())
            continue;
        if (!IsInArenaArea(player))
            continue;
        if (!player->duel || !player->duel->Opponent)
            continue;

        Player* opponent = player->duel->Opponent;

        if (player->GetHealthPct() < opponent->GetHealthPct())
        {
            player->DuelComplete(DUEL_FLED);
        }
        else if (player->GetHealthPct() == opponent->GetHealthPct())
        {
            if (player->GetHealth() < opponent->GetHealth())
                player->DuelComplete(DUEL_FLED);
        }
    }
}

void CharPvpTop::RollTopTeamID()
{
    // 旧 `RollTopTeamID`。
    if (!IsEventActive())
        return;

    UpdateCharTopData();

    uint16 const eventId = uint16(Sv(CharPvpTopConst::SW_EVENT_ID));
    uint32 const minSignedUp = Sv(CharPvpTopConst::SW_MIN_SIGNED_UP);

    uint32 roundNo = 0;
    size_t poolSize = 0;
    std::vector<uint32> candidates;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        roundNo = m_roundCount;
        poolSize = m_topPool.size();
        candidates = m_roundCandidates;
    }

    if (roundNo == 0)
    {
        // 第一轮之前的报名人数检查(旧 `if (uint32(sSwitch->GetValue(TOP_97)) > GetTopMax())`)。
        if (minSignedUp > poolSize)
        {
            Broadcast(std::string(sString->Format(sString->GetText(CharPvpTopConst::TXT_TOO_FEW), minSignedUp)));
            // ⚠️ `StopEvent` 会同步回调 `GameEventScript::OnStop` ⇒ `CharPvpTop::StopEvent`
            //    ⇒ 再取一次 `m_mutex`。这里必须**不持锁**(并发红线: 不可重入的 std::mutex)。
            sGameEventMgr->StopEvent(eventId, true);
            return;
        }
    }
    else
    {
        Broadcast(std::string(sString->Format(sString->GetText(CharPvpTopConst::TXT_ROUND_STARTED), roundNo + 1)));
    }

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        ++m_roundCount;
    }

    // 配对: 旧核心 `uint32 maxcount = _charTopDataMap.size() / 2; for (i = 1; i < maxcount + 1; ++i)`。
    // `candidates` 是 `m_roundCandidates` 的副本 —— 旧核心直接改成员容器, 副本同样改,
    // 随机序列与 erase 顺序逐位一致。
    uint32 const maxcount = uint32(candidates.size() / 2);
    for (uint32 teamId = 1; teamId < maxcount + 1; ++teamId)
    {
        uint32 const pl1 = PickAndRemoveRandom(candidates);
        uint32 const pl2 = PickAndRemoveRandom(candidates);

        // 缺陷 [3]: 旧核心此处会拿未初始化值去配队。
        if (!pl1 || !pl2)
            continue;

        StartTournamentDuel(teamId, pl1, pl2);
    }
}

void CharPvpTop::UpdateCharTopData()
{
    // 旧 `UpdateCharTopData`: 遍历在线玩家, 重建"本轮候选"(`_charTopDataMap`)与"池子"
    // (`_charTopMaxMap`), 顺带把"人已经不在比武场、却还挂着 999(已报名)"的清成无名次。
    //
    // ⚠️ 那两段判据的**窄缝**逐位保留: 第一条要求 `不在场内 **且** 名次 == 999`;
    //    已经打出名次(1..N)之后才离开场地的人, 会落到第二条 `名次 != 999` 上被 `continue`
    //    ⇒ **既不清名次、也不进池子**(名次保留)。这是旧核心的行为, 照读不"补全"。
    uint32 const arenaArea = Sv(CharPvpTopConst::SW_ARENA_AREA);

    // 1) 锁外: 只收集 (GUID, areaId), 不碰模块状态、不碰玩家字段。
    std::vector<std::pair<ObjectGuid, uint32>> online;
    sWorldSessionMgr->DoForAllOnlinePlayers([&online](Player* player)
    {
        if (player && player->IsInWorld())
            online.emplace_back(player->GetGUID(), player->GetAreaId());
    });

    // 2) 锁内: 纯读改写。
    std::lock_guard<std::mutex> guard(m_mutex);
    m_topPool.clear();
    m_roundCandidates.clear();

    for (std::pair<ObjectGuid, uint32> const& entry : online)
    {
        TopPlayerState& state = *StateLocked(entry.first);

        if (entry.second != arenaArea && state.topRank == CharPvpTopConst::RANK_SIGNED_UP)
        {
            state.topRank     = CharPvpTopConst::RANK_NONE;
            state.lastTopRank = CharPvpTopConst::RANK_NONE;
            continue;
        }

        if (state.topRank != CharPvpTopConst::RANK_SIGNED_UP)
            continue;

        uint32 const guidLow = entry.first.GetCounter();
        m_roundCandidates.push_back(guidLow);
        m_topPool.push_back(guidLow);
    }
}

void CharPvpTop::StartTournamentDuel(uint32 teamId, uint32 guidLow1, uint32 guidLow2)
{
    // 旧 `SengPVPgo(uint32 teamid)` —— 但把"配对"从成员容器改成直接传参(见头文件注释)。
    Player* pl1 = ObjectAccessor::FindPlayerByLowGUID(guidLow1);
    Player* pl2 = ObjectAccessor::FindPlayerByLowGUID(guidLow2);

    if (!pl1 || !pl2)
        return;

    if (pl1->duel || pl2->duel)
        return;

    // 旧核心把"入队"写在这里(GO 判空之前)。缺陷 [5]: 挪到后面。
    GameObject* obj = GetArenaGob(false);
    if (!obj)
        return;

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        TopPlayerState& state1 = *StateLocked(pl1->GetGUID());
        TopPlayerState& state2 = *StateLocked(pl2->GetGUID());
        state1.topTeam   = teamId;
        state2.topTeam   = teamId;
        state1.inTopDuel = true;
        state2.inTopDuel = true;
    }

    // ---- 造"比赛决斗" ----
    // 旧核心是裸 `new DuelInfo` + 逐字段赋值; 新核心 `Player::duel` 是 `std::unique_ptr<DuelInfo>`
    // 且 `DuelInfo` 的成员是 `const` ⇒ 必须构造时给全, 构造参数顺序 `(opponent, initiator, isMounted)`。
    // (同型先例: `mod-zh-instance/src/ArenaDuel/ArenaDuel.cpp:576-577`。)
    pl1->duel = std::make_unique<DuelInfo>(pl2, pl1, false);
    pl2->duel = std::make_unique<DuelInfo>(pl1, pl1, false);

    // ⚠️ 旧核心写 `SetUInt64Value(PLAYER_DUEL_ARBITER, obj->GetGUID())`; 新核心的 `ObjectGuid`
    //    没有到 `uint64` 的隐式转换 ⇒ 用类型化助手 `SetGuidValue`(AGENTS.md 的硬规则)。
    // ⚠️ 这里把"决斗仲裁物"指向**比武场的那个 GO**。`Player::DuelComplete` 收尾时会执行
    //    `GetMap()->GetGameObject(GetGuidValue(PLAYER_DUEL_ARBITER))` 然后
    //    `duel->Initiator->RemoveGameObject(obj, true)` —— 看着像会把比赛 GO 删掉,
    //    但 `Unit::RemoveGameObject` 的第一行是
    //        `if (!gameObj || gameObj->GetOwnerGUID() != GetGUID()) return;`
    //    而本 GO 是 `map->AddToMap()` 直接加进去的、`OwnerGUID` 为空 ⇒ **直接 return, 不会删**。
    //    (已核对 `Unit.cpp:6579-6582`。) 所以"比赛只打一场"的猜想不成立, 无需额外自愈逻辑。
    pl1->SetGuidValue(PLAYER_DUEL_ARBITER, obj->GetGUID());
    pl2->SetGuidValue(PLAYER_DUEL_ARBITER, obj->GetGUID());

    // ---- 10 秒倒计时(旧核心的"场内 10 秒"靠改核心 `Player::UpdateDuelFlag`) ----
    // 新核心的 `Player::UpdateDuelFlag`(PlayerMisc.cpp:416-427)判据是
    //     `duel && duel->State == DUEL_STATE_COUNTDOWN && duel->StartTime <= currTime`
    // 而 `currTime` 来自 `GameTime::GetGameTime().count()`(= unix 秒)。
    // ⇒ 本模块只要在**建决斗时**把 `StartTime` 设成 `now + 10`、并把 `State` 置成
    //    `DUEL_STATE_COUNTDOWN`, 就得到了旧核心那 10 秒, **零核心改动**。
    // (旧 `SengPVPgo` 写的是 `duel->startTimer = now`, 再由核心的 `+ 10` 分支等 10 秒。)
    time_t const now = time(nullptr);
    pl1->duel->State     = DUEL_STATE_COUNTDOWN;
    pl2->duel->State     = DUEL_STATE_COUNTDOWN;
    pl1->duel->StartTime = now + 10;
    pl2->duel->StartTime = now + 10;

    {
        // 旧 `pl1->setpvptime = pl2->setpvptime = true;`
        // (由 `OnDuelStart` 消费: 倒计时结束时刷一次可见性)
        std::lock_guard<std::mutex> guard(m_mutex);
        StateLocked(pl1->GetGUID())->pvpTimeSet = true;
        StateLocked(pl2->GetGUID())->pvpTimeSet = true;
    }

    pl1->SendDuelCountdown(10000);
    pl2->SendDuelCountdown(10000);
}

// ==================================================================================================
//  6) 区域切换
// ==================================================================================================

void CharPvpTop::OnAreaChange(Player* player, uint32 /*newArea*/, uint32 oldArea)
{
    // 旧 `Player.cpp:8191-8197`(在 `Player::UpdateArea` **最前面**)。
    // ⚠️ 旧核心判的是 `m_areaUpdateId`(**旧** area, 它在本函数稍后才被更新成 newArea)
    //    ⇒ 这里必须用**钩子给的 `oldArea`**, 不能用 `player->GetAreaId()`。
    //    写反的后果: "从比武场往外走"会被判成"不是从比武场走的", 决斗永远不判负。
    if (oldArea != Sv(CharPvpTopConst::SW_ARENA_AREA))
        return;

    bool inTopDuel = false;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        TopPlayerState const* state = FindStateLocked(player->GetGUID());
        inTopDuel = state && state->inTopDuel;
    }

    // 旧核心的判据是 `duel && duel->istop`; `inTopDuel` 就是 `istop` 的替代物。
    if (!inTopDuel || !player->duel)
        return;

    // ⚠️ `DuelComplete` 会**同步**回调 `OnDuelEnd`(它要取 `m_mutex`) ⇒ 此处必须不持锁。
    player->DuelComplete(DUEL_FLED);
}

// ==================================================================================================
//  7) 决斗
// ==================================================================================================

void CharPvpTop::OnDuelStart(Player* player1, Player* player2)
{
    // 旧 `Player.cpp:21685-21696`(在 `Player::UpdateDuelFlag` 内, 紧跟 `sScriptMgr->OnPlayerDuelStart`)。
    // ⚠️ 顺序照抄: 先判"活动开着", 再判"人在比武场内", **最后**才消费 `pvpTimeSet` 标志 ——
    //    顺序颠倒会让"在场外开始的决斗"把标志吃掉, 之后进场就不再刷可见性了。
    if (!player1 || !IsEventActive())
        return;

    if (!IsInArenaArea(player1))
        return;

    bool needRefresh = false;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        TopPlayerState* state = FindStateLocked(player1->GetGUID());
        if (state && state->pvpTimeSet)
        {
            state->pvpTimeSet = false;
            needRefresh = true;
        }
    }

    if (!needRefresh)
        return;

    player1->UpdateObjectVisibility();
    if (player2)
        player2->UpdateObjectVisibility();
}

void CharPvpTop::OnDuelEnd(Player* winner, Player* loser, DuelCompleteType type)
{
    // 旧 `Player.cpp:8589-8616`(在 `Player::DuelComplete` **尾部**)。
    // 新钩子的调用点是 `Player.cpp:6619 sScriptMgr->OnPlayerDuelEnd(opponent, this, type)`
    // ⇒ `winner` = `duel->opponent`, `loser` = `this`(被击杀方调用 `DuelComplete(DUEL_WON)`,
    //    见 `Unit.cpp:1341 he->DuelComplete(DUEL_WON)`)—— 与旧核心的语义逐位一致。
    //
    // ⚠️⚠️ 本钩子在 `DuelComplete` **中段**, 其后 6671-6710 还会解引用 `duel` 与
    //      `duel->Opponent`(same as `mod-zh-instance/ArenaDuel` 的血泪注释)
    //      ⇒ 这里**绝对不能**碰 `winner->duel` / `loser->duel`(不 reset、不 delete、不赋值)。
    if (!winner || !loser || !IsEventActive())
        return;

    bool isTopDuel = false;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        TopPlayerState const* wState = FindStateLocked(winner->GetGUID());
        TopPlayerState const* lState = FindStateLocked(loser->GetGUID());
        isTopDuel = wState && wState->inTopDuel && lState && lState->inTopDuel;
    }

    // 旧判据: `sCharPvpTop->topevent && duel->istop`。
    if (!isTopDuel)
        return;

    // ---- 旧: `duel->opponent->m_topteam = m_topteam = 0; UpdateObjectVisibility() ×2` ----
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (TopPlayerState* state = StateLocked(winner->GetGUID()))
        {
            state->topTeam   = 0;
            state->inTopDuel = false;
        }
        if (TopPlayerState* state = StateLocked(loser->GetGUID()))
        {
            state->topTeam   = 0;
            state->inTopDuel = false;
        }
    }
    winner->UpdateObjectVisibility();
    loser->UpdateObjectVisibility();

    // 旧核心: 整段名次结算都在 `if (type != DUEL_INTERRUPTED)` 里。
    if (type == DUEL_INTERRUPTED)
        return;

    uint32 const loserLow = loser->GetGUID().GetCounter();

    uint32 newRank = 0;
    uint32 championLow = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);

        TopPlayerState& loserState = *StateLocked(loser->GetGUID());

        // 旧: `m_topmc = sCharPvpTop->GetTopMax(); m_lasttopmc = m_topmc;`
        //     名次 = **移除前**的池子大小。
        newRank              = uint32(m_topPool.size());
        loserState.topRank   = newRank;
        loserState.lastTopRank = newRank;

        if (loserState.lastTopRank != CharPvpTopConst::RANK_NONE)
            m_topBoard[loserState.lastTopRank] = loserLow;

        // 旧: `sCharPvpTop->DeleteTopData(GetGUIDLow());`
        RemoveFromPoolLocked(loserLow);

        // 旧: `if (sCharPvpTop->GetTopMax() == 1)` ⇒ 摘掉这个输家之后只剩 1 人 ⇒ 他就是冠军。
        if (GetTopPoolSizeLocked() == 1)
        {
            TopPlayerState& winnerState = *StateLocked(winner->GetGUID());
            winnerState.topRank     = 1;
            winnerState.lastTopRank = 1;
            m_topBoard[1]           = winner->GetGUID().GetCounter();
            championLow             = winner->GetGUID().GetCounter();
        }
    }

    // 旧: `update _xlchar set top = %u, lasttop = %u where guid = %u`(两处: 输家 + 冠军)。
    PersistTopAndLastTop(loserLow, newRank, newRank);
    if (championLow)
        PersistTopAndLastTop(championLow, 1, 1);

    if (championLow)
    {
        // 旧: `duel->opponent->CastSpell(duel->opponent, 47292, false);`
        winner->CastSpell(winner, CharPvpTopConst::CHAMPION_SPELL, false);

        // 旧: `sWorld->SendServerMessage(SERVER_MSG_STRING, sString->Format(GetText(TOP_STR_101), name))`
        Broadcast(std::string(sString->Format(sString->GetText(CharPvpTopConst::TXT_CHAMPION), winner->GetName())));

        // 旧: `sGameEventMgr->StopEvent(sSwitch->GetValue(TOP_93), true);`
        // ⚠️ 会同步回调 `CharPvpTop::StopEvent`(取 `m_mutex`) ⇒ 必须在锁外(此处已无锁)。
        sGameEventMgr->StopEvent(uint16(Sv(CharPvpTopConst::SW_EVENT_ID)), true);
    }

    // ---- 旧核心在比赛分支里把双方血/蓝回满 ----
    // 新核心的 `Player::DuelComplete` **不做**这件事(核对过全文; 唯一的 `SetHealth(GetMaxHealth())`
    // 在 `Player::ResetAllPowers`)。旧核心在比赛分支里做了 ⇒ 这里必须补, 否则下一轮带着残血开打。
    winner->SetHealth(winner->GetMaxHealth());
    loser->SetHealth(loser->GetMaxHealth());
    winner->RemoveArenaSpellCooldowns();
    loser->RemoveArenaSpellCooldowns();
    winner->SetPower(POWER_MANA, winner->GetMaxPower(POWER_MANA));
    loser->SetPower(POWER_MANA, loser->GetMaxPower(POWER_MANA));
    winner->SetPower(POWER_ENERGY, winner->GetMaxPower(POWER_ENERGY));
    loser->SetPower(POWER_ENERGY, loser->GetMaxPower(POWER_ENERGY));
}

// ==================================================================================================
//  8) 活动开停
// ==================================================================================================

void CharPvpTop::StartEvent(uint16 eventId)
{
    // 旧 `GameEventMgr.cpp:136-147`(在 `GameEventMgr::StartEvent` 内)。
    if (Sv(CharPvpTopConst::SW_EVENT_ID) != eventId)
        return;

    // 旧核心的判据就是"GO 生成了才开": `if (sCharPvpTop->SpawnGob(GetValue(TOP_96), true)) { ... }`
    // ⇒ 生成失败时**整段不执行**(活动照常被 GameEvent 标记为激活, 但比武大会没起来)。
    if (!GetArenaGob(true))
    {
        LOG_WARN("module.zh.pvp.charpvptop", "比武场 GameObject({}) 生成失败, 比武大会不启动",
                 Sv(CharPvpTopConst::SW_ARENA_GO));
        return;
    }

    PersistClearAllLastTop();

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_topBoard.clear();
    }

    m_eventActive.store(true, std::memory_order_relaxed);

    // 旧顺序: SendTopTitle(true) -> RollTopTeamID() -> pvptime = time(NULL); isfirst = true;
    SendTopTitle(true);
    RollTopTeamID();

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_roundStart = time(nullptr);
    }
}

void CharPvpTop::StopEvent(uint16 eventId)
{
    // 旧 `GameEventMgr.cpp:197-205`(在 `GameEventMgr::StopEvent` 内)。
    if (Sv(CharPvpTopConst::SW_EVENT_ID) != eventId)
        return;

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_roundCount = 0;
    }

    SendTopTitle(false);

    m_eventActive.store(false, std::memory_order_relaxed);

    // 旧: `if (GameObject* ob = sCharPvpTop->SpawnGob(GetValue(TOP_96), false)) ob->Delete();`
    // (GO 已被 `Player::DuelComplete` 之类删掉时取到空, 跳过 —— 旧核心同样会跳过。)
    if (GameObject* go = GetArenaGob(false))
        go->Delete();
}

// ==================================================================================================
//  9) 比武场 GO
// ==================================================================================================

GameObject* CharPvpTop::GetArenaGob(bool create)
{
    // 旧 `SpawnGob(uint32 guid, bool created)`。
    uint32 const spawnId = Sv(CharPvpTopConst::SW_ARENA_GO);

    GameObjectData const* data = sObjectMgr->GetGameObjectData(spawnId);
    if (!data)
        return nullptr;

    Map* map = sMapMgr->CreateBaseMap(data->mapid);
    if (!map)
        return nullptr;

    if (!create)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        return map->GetGameObject(m_arenaGob);
    }

    GameObject* go = new GameObject();
    if (!go->Create(map->GenerateLowGuid<HighGuid::GameObject>(), data->id, map, data->phaseMask,
                    data->posX, data->posY, data->posZ, data->orientation,
                    G3D::Quat(), 0, GO_STATE_READY))
    {
        delete go;
        return nullptr;
    }

    map->AddToMap(go);
    go->setActive(true);
    go->SetPhaseMask(1, true);

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_arenaGob = go->GetGUID();
    }

    return go;
}

// ==================================================================================================
//  10) 称号 / 光环
// ==================================================================================================

void CharPvpTop::SendTopTitle(bool apply)
{
    // 旧 `SendTopTitle(bool apple)`(`apple` 其实就是 `apply`)。
    //
    // 两半语义:
    //   apply = true (开战时) —— 全服在线玩家: 有称号的**清掉**并记进"要刷新名字"的名单;
    //                            `lastTopRank` 一律清 0; 摘掉旧光环; 最后**全表**清 `_xlchar` 称号列。
    //   apply = false(收工时) —— 全服在线玩家: 摘旧光环; 有 `lastTopRank` 的按配置**戴新称号+新光环**;
    //                            记进名单; **不动** `_xlchar`、**不动** `lastTopRank`。
    //
    // 不可迁移的两步(旧核心在名单循环里做的):
    //   `sWorld->UpdateTopPlayerData(guid, title)` 与 `sWorld->UpdateAllTopPlayerData()`
    //   —— 都是"把称号写进全局玩家数据 / 全量重建", 随 `GlobalPlayerData` 一起去掉(已知差异 2)。

    // 1) 锁外: 收集在线且已进世界的玩家 GUID(旧核心遍历 `SessionMap`)。
    std::vector<ObjectGuid> online;
    sWorldSessionMgr->DoForAllOnlinePlayers([&online](Player* player)
    {
        if (player && player->IsInWorld())
            online.push_back(player->GetGUID());
    });

    // 工作清单: 锁内决定"谁该戴什么光环 / 谁要刷名字", 锁外执行(会发包、发公告)。
    struct TitleWork
    {
        ObjectGuid guid;
        uint32     desiredBuff;   // 该玩家此刻"应该戴"的称号光环(0 = 都不戴)
        bool       refreshName;   // 旧核心把它记进 `guids` 名单
    };

    std::vector<TitleWork> work;
    std::vector<uint32> allBuffs;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        allBuffs.assign(m_allBuffs.begin(), m_allBuffs.end());

        for (ObjectGuid const& guid : online)
        {
            TopPlayerState& state = *StateLocked(guid);

            TitleWork item;
            item.guid = guid;

            if (apply)
            {
                if (!state.topTitle.empty())
                {
                    state.topTitle.clear();
                    item.refreshName = true;
                }
                state.lastTopRank = CharPvpTopConst::RANK_NONE;
            }
            else if (state.lastTopRank != CharPvpTopConst::RANK_NONE)
            {
                TopRankConf const* conf = FindConfLocked(state.lastTopRank);
                if (conf)
                {
                    if (!conf->text.empty())
                    {
                        state.topTitle  = conf->text;
                        item.refreshName = true;
                    }
                    item.desiredBuff = conf->buffs;
                }
            }

            // 旧核心对本轮**每个**在线玩家都会调用一次 `SendAndClearTopBuff`。
            work.push_back(item);
        }
    }

    // 2) 锁外: 光环(旧 `SendAndClearTopBuff`)。
    for (TitleWork const& item : work)
    {
        Player* player = ObjectAccessor::FindConnectedPlayer(item.guid);
        if (!player)
            continue;

        if (!item.desiredBuff)
        {
            for (uint32 buff : allBuffs)
            {
                if (buff && player->HasAura(buff))
                    player->RemoveAurasDueToSpell(buff);
            }
            continue;
        }

        for (uint32 buff : allBuffs)
        {
            if (buff == item.desiredBuff)
            {
                if (!player->HasAura(buff))
                    player->AddAura(item.desiredBuff, player);
            }
            else if (buff && player->HasAura(buff))
            {
                player->RemoveAurasDueToSpell(buff);
            }
        }
    }

    // 3) 锁外: 旧核心对名单里的人做的三件事。
    //    ⚠️ 其中"刷新名字"那段旧核心是 **O(n²)**: 对名单里每个人, 再遍历一次全部会话发
    //       `SendNameQueryOpcode`。本实现逐位保留这个形状(它对每个客户端而言结果相同)。
    for (TitleWork const& item : work)
    {
        if (!item.refreshName)
            continue;

        Player* player = ObjectAccessor::FindConnectedPlayer(item.guid);
        if (!player)
            continue;

        sWorldSessionMgr->DoForAllOnlinePlayers([&player](Player* receiver)
        {
            if (receiver && receiver->IsInWorld())
                receiver->GetSession()->SendNameQueryOpcode(player->GetGUID());
        });

        // 旧核心此处还有 `player->ToggleDND(); player->m_toptime = time(NULL);
        // player->m_sendtoptitle = true;` —— `ToggleDND` 照搬; 后两个是**只写不读**的字段,
        // 已搬进 `TopPlayerState`(见文件头"只写不读的旧字段")。
        player->ToggleDND();

        std::lock_guard<std::mutex> guard(m_mutex);
        if (TopPlayerState* state = StateLocked(player->GetGUID()))
        {
            state->topTime       = time(nullptr);
            state->sendTopTitle  = true;
        }
    }

    // 4) 锁外: 旧核心只在 apply = true 时全表清 `_xlchar` 的称号列。
    if (apply)
        PersistClearAllTitles();
}

// ⚠️ 旧核心的 `SendAndClearTopBuff(Player* pl, bool onlyph)` **不再单独存在**: 它的 `onlyph`
//    形参从未被读(缺陷 [1]), 而函数体只有"按 `lastTopRank` 决定该戴/该摘哪些称号光环"这一件事
//    —— 已经并进上面 `SendTopTitle` 的批量路径(那里一趟拿齐 `m_allBuffs` 快照, 不必每个玩家
//    各拷一遍)。单独留一个只有 `SendTopTitle` 会调、且没有独立语义的私有函数, 只会让
//    "谁在什么时机刷光环"这件事有两个入口。

// ==================================================================================================
//  11) gossip
// ==================================================================================================

bool CharPvpTop::NpcGossipHello(Player* player, Creature* creature)
{
    // 旧 `custom_top_group::OnGossipHello`。
    ClearGossipMenuFor(player);

    // 旧核心这里所有行的 `sender` 都是 **1**, 真正的分派键是 `action`(1..5)
    // ⇒ 与序位 62 GvgSys 那套"展示行 sender = 1000"的把戏不同, 这里不需要具名 sender 常量。
    constexpr uint32 GOSSIP_SENDER = 1;

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "比武大会排行榜", GOSSIP_SENDER,
                     CharPvpTopConst::ACTION_SHOW_BOARD);

    uint32 rank = 0;
    uint32 confItemId = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);

        TopPlayerState const* state = FindStateLocked(player->GetGUID());
        rank = state ? state->topRank : CharPvpTopConst::RANK_NONE;

        // ⚠️ `FindConfLocked` 返回的是 `m_confs` 里的**指针**, `Load()` 会整体换掉那张表
        //    ⇒ 必须在锁内就把要用的标量拷出来(这里只用到 `itemId`)。
        if (TopRankConf const* conf = FindConfLocked(rank))
            confItemId = conf->itemId;
    }

    // ⚠️ 旧核心用的是**核心的事件状态**(`IsEventActive(sSwitch->GetValue(TOP_93))`),
    //    不是自己那个 `topevent` 标志。这里照用核心的 `IsEventActive`(它在
    //    `GameEventMgr.h:204` 是个**全局自由函数**, 在 `class GameEventMgr` 之外)。
    // ⚠️⚠️ 必须写 **`::`** 限定: 本类自己有一个**无参**成员 `CharPvpTop::IsEventActive()`
    //    (读 `m_eventActive`), 它会**遮蔽**同名的全局函数 ⇒ 不限定就是 MSVC C2660
    //    ("函数不接受 1 个参数")。两者语义完全不同: 全局那个问的是"核心的 GameEvent 开着吗",
    //    成员那个问的是"本模块的比武大会开着吗"。
    uint16 const eventId = uint16(Sv(CharPvpTopConst::SW_EVENT_ID));
    bool const eventActive = ::IsEventActive(eventId);

    if (rank == CharPvpTopConst::RANK_SIGNED_UP)
    {
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "你已报名", GOSSIP_SENDER,
                         CharPvpTopConst::ACTION_REFRESH);
    }
    else if (rank > 0 && rank < CharPvpTopConst::RANK_SIGNED_UP)
    {
        if (eventActive)
        {
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, "比武大会已经开始", GOSSIP_SENDER,
                             CharPvpTopConst::ACTION_REFRESH);
        }
        else if (confItemId)
        {
            if (sObjectMgr->GetItemTemplate(confItemId))
            {
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, "领取比武大会奖励", GOSSIP_SENDER,
                                 CharPvpTopConst::ACTION_CLAIM);
            }
            else
            {
                // 旧核心: `creature->MonsterSay("奖励物品ID设置出错...", LANG_UNIVERSAL, 0); return false;`
                // 新核心把 `MonsterSay` 家族并进了 `Unit::Say`(同型先例:
                // `mod-zh-instance/src/Challenge/Stage.h:49`)。参数逐位对应, 末位 target 省略 = nullptr。
                creature->Say("奖励物品ID设置出错...", LANG_UNIVERSAL);
                return false;
            }
        }
        else
        {
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, "比武大会报名", GOSSIP_SENDER,
                             CharPvpTopConst::ACTION_SIGN_UP);
        }
    }
    else if (rank == CharPvpTopConst::RANK_NONE)
    {
        if (!eventActive)
        {
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, "比武大会报名", GOSSIP_SENDER,
                             CharPvpTopConst::ACTION_SIGN_UP);
        }
        else
        {
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, "比武大会已经开始", GOSSIP_SENDER,
                             CharPvpTopConst::ACTION_REFRESH);
        }
    }

    SendGossipMenuFor(player, CharPvpTopConst::MENU_TEXT_ID, creature->GetGUID());
    return true;
}

bool CharPvpTop::NpcGossipSelect(Player* player, Creature* creature, uint32 /*sender*/, uint32 action)
{
    // 旧 `custom_top_group::OnGossipSelect` —— 单层 `action` 分派(旧核心不看 sender)。
    if (action == CharPvpTopConst::ACTION_REFRESH)
    {
        NpcGossipHello(player, creature);
        return true;
    }
    if (action == CharPvpTopConst::ACTION_CLAIM)
    {
        ClaimReward(player, creature);
        return false;
    }
    if (action == CharPvpTopConst::ACTION_SIGN_UP)
    {
        SignUp(player, creature);
        return false;
    }
    if (action == CharPvpTopConst::ACTION_SHOW_BOARD)
    {
        ShowBoardMenu(player, creature);
        return true;
    }
    if (action == CharPvpTopConst::ACTION_BACK)
    {
        NpcGossipHello(player, creature);
        return false;
    }

    return true;
}

void CharPvpTop::SignUp(Player* player, Creature* creature)
{
    // 旧 `action == 3`。
    uint32 const guidLow = player->GetGUID().GetCounter();

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        StateLocked(player->GetGUID())->topRank = CharPvpTopConst::RANK_SIGNED_UP;
    }

    PersistTopOnly(guidLow, CharPvpTopConst::RANK_SIGNED_UP);

    // 旧: `creature->MonsterWhisper("比武大会报名成功...", player);`
    creature->Whisper("比武大会报名成功...", LANG_UNIVERSAL, player);

    NpcGossipHello(player, creature);
}

void CharPvpTop::ClaimReward(Player* player, Creature* creature)
{
    // 旧 `action == 2`。
    //
    // ⚠️ 旧核心**不校验**该名次配没配奖励: `FindTopSys` 取不到、或 `itemid` 为 0 时就静默不发,
    //    但**照样**把名次清 0 并回一句"领取成功"。照搬(见文件头"刻意不改的旧行为")。
    uint32 const guidLow = player->GetGUID().GetCounter();

    uint32 rank = 0;
    uint32 itemId = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        TopPlayerState& state = *StateLocked(player->GetGUID());
        rank = state.topRank;
        state.topRank = CharPvpTopConst::RANK_NONE;

        if (TopRankConf const* conf = FindConfLocked(rank))
            itemId = conf->itemId;
    }

    if (itemId)
    {
        if (sObjectMgr->GetItemTemplate(itemId))
            player->AddItem(itemId, 1);
    }

    PersistTopOnly(guidLow, CharPvpTopConst::RANK_NONE);

    creature->Whisper("比武大会奖励领取成功...", LANG_UNIVERSAL, player);

    NpcGossipHello(player, creature);
}

void CharPvpTop::ShowBoardMenu(Player* player, Creature* creature)
{
    // 旧 `action == 4`。
    constexpr uint32 GOSSIP_SENDER = 1;

    ClearGossipMenuFor(player);

    // 锁内: 拷一份"名次 -> 角色 GUID"的快照。
    // (旧核心直接读成员 map, 并在显示循环里用 `operator[]` 查 —— 缺陷 [4]③。)
    std::map<uint32, uint32> board;
    std::map<uint32, TopRankConf> confs;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        board = m_topBoard;
        confs = m_confs;
    }

    if (board.empty())
    {
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "暂无排行榜", GOSSIP_SENDER,
                         CharPvpTopConst::ACTION_BACK);
    }
    else
    {
        // 缺陷 [4]②: 旧核心按 `.size()` 截断(名次键不连续时会漏显), 且起点写死 1
        // (等于隐含地跳过"第 0 名"污染项)。改成按名次升序遍历**真实键**, 只取 1..10。
        for (std::pair<uint32 const, uint32> const& row : board)
        {
            uint32 const rank = row.first;
            uint32 const guidLow = row.second;

            if (rank < 1 || rank > CharPvpTopConst::BOARD_MAX_ROWS || !guidLow)
                continue;

            // 旧核心是 `sWorld->GetGlobalPlayerData(guid)` + `if (playerData)` 才显示该行。
            std::string const name = PlayerNameByLowGuid(guidLow);
            if (name.empty())
                continue;

            // 旧: `if (cccc && cccc->text != "") "称号;名字" else "第N名;名字"`
            auto const confItr = confs.find(rank);
            std::string rowText;
            if (confItr != confs.end() && !confItr->second.text.empty())
                rowText = confItr->second.text + ";" + name;
            else
                rowText = "第" + std::to_string(rank) + "名;" + name;

            AddGossipItemFor(player, GOSSIP_ICON_CHAT, rowText, GOSSIP_SENDER,
                             CharPvpTopConst::ACTION_BACK);
        }
    }

    SendGossipMenuFor(player, CharPvpTopConst::MENU_TEXT_ID, creature->GetGUID());
}

// ==================================================================================================
//  12) 角色库 `_xlchar` 的四个具名写口
// ==================================================================================================

void CharPvpTop::PersistTopOnly(uint32 guidLow, uint32 top)
{
    // 旧 gossip action 2 / 3: `update _xlchar set top = %u where guid = %u`。
    CharacterDatabase.Execute("UPDATE `_xlchar` SET `top` = {} WHERE `guid` = {}", top, guidLow);
}

void CharPvpTop::PersistTopAndLastTop(uint32 guidLow, uint32 top, uint32 lastTop)
{
    // 旧 `Player::DuelComplete` 两处: `update _xlchar set top = %u, lasttop = %u where guid = %u`。
    CharacterDatabase.Execute("UPDATE `_xlchar` SET `top` = {}, `lasttop` = {} WHERE `guid` = {}",
                              top, lastTop, guidLow);
}

void CharPvpTop::PersistClearAllLastTop()
{
    // 旧 `GameEventMgr.cpp:140`: `CharacterDatabase.PExecute("update _xlchar set lasttop = 0")` ——
    // **无 WHERE**, 意图就是全表清零(清掉上一届的名次表)。
    CharacterDatabase.Execute("UPDATE `_xlchar` SET `lasttop` = 0");
}

void CharPvpTop::PersistClearAllTitles()
{
    // 旧 `SendTopTitle(true)`: `update _xlchar set lasttop = 0,toptitle =''` —— 同样**无 WHERE**。
    CharacterDatabase.Execute("UPDATE `_xlchar` SET `lasttop` = 0, `toptitle` = ''");
}
