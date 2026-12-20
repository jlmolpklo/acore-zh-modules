#ifndef MODZH_PVP_ARENA1V1_H__
#define MODZH_PVP_ARENA1V1_H__

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "Define.h"

class ArenaTeam;
class Creature;
class Player;

// ==================================================================================================
// mod-zh-pvp / B7 · 序位 65 1v1arena(1V1 竞技场) —— 业务层
//
// 玩法一句话: 地图上摆一个 gossip NPC(`ScriptName = npc_1v1arena`), 玩家找它对话可以
//   * 花金币**创建 1v1 竞技场队伍**(每条线路上的 1v1 点赞用一个专职竞技场队伍承载);
//   * 加入**竞技赛**(有队伍才能排, 走核心评级队列, 有独立的 Rating/Rank/赛季场次统计);
//   * 加入**练习赛**(不需要队伍, 非评级);
//   * 离开队列 / 查看统计 / 删除队伍。
//   是否开放由**游戏内**时期开关(`Arena.1v1.Event`)控制, 活动结束时立刻结算竞技场点数。
//
// --------------------------------------------------------------------------------------------------
// ★ `MIGRATION_FINAL.md` §6.3 决策点的结论: **方案 2 —— 模块内自建, 零核心改动**
// --------------------------------------------------------------------------------------------------
//   旧核心的 1v1 是**改核心枚举**换来的: 它在 `Battleground.h` / `ArenaTeam.h` /
//   `Miscellaneous/SharedDefines.h` 里加了 3 个枚举值, 并在 `BattlegroundMgr.cpp` /
//   `ArenaTeam.cpp` / `Battleground.cpp` / `BattleGroundHandler.cpp` 里补了配套 switch 分支
//   (完整清单见下方对照表的第一列)。
//   新核心(官方 AC)**同样没有** 1v1 的任何枚举 —— 但官方为这类需求留了扩展位:
//     a) `BattlegroundQueueTypeId` 的枚举上限是 `MAX_BATTLEGROUND_QUEUE_TYPES = 20`,
//        而实际只用到 `BATTLEGROUND_QUEUE_5v5 = 10` ⇒ **11~19 都是空闲槽位**, 本模块取 11;
//     b) `ArenaTeamScript` 有 5 个钩子, 其中 `OnTypeIDToQueueID` / `OnQueueIdToArenaType` /
//        `OnGetArenaPoints` 正好覆盖旧核心在 `BattlegroundMgr` / `ArenaTeam` 里补的 switch;
//     c) `ArenaTeam::ArenaSlotByType` / `ArenaReqPlayersForType` 与
//        `BattlegroundMgr::queueToBg` 是**公有静态成员** ⇒ 模块可在启动期补表, 不需要改源码。
//   ⇒ 结论: **不需要任何核心改动**, 也不需要切到 `mod-1v1-arena`(那份模块的队长/talent 校验
//     与旧核心不同, 换了就等于改行为)。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心的 1v1 侵入面 vs 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   | 旧核心改动点                                        | 新核心落点                        | 级别 |
//   |-----------------------------------------------------|-----------------------------------|------|
//   | `Battleground.h:213` enum ArenaType += 1v1=1         | 本文件常量 `ARENA1V1_ARENA_TYPE`  | (A) |
//   | `ArenaTeam.h:71` enum ArenaTeamTypes += 1v1=1        | 本文件常量 `ARENA1V1_TEAM_TYPE`   | (A) |
//   | `SharedDefines.h:3441` += QUEUE_1v1=11               | 本文件常量 `ARENA1V1_QUEUE_ID`    | (A) |
//   | `ArenaTeam.cpp:585` GetSlotByType: case 1v1 -> 2     | 补表 `ArenaTeam::ArenaSlotByType` | (A) |
//   | `ArenaTeam.cpp:1040` GetReqPlayersForType: -> 2      | 补表 `ArenaReqPlayersForType`     | (A) |
//   | `BattlegroundMgr.cpp:818/819` type -> queue          | 钩子 `OnTypeIDToQueueID`          | (A) |
//   | `BattlegroundMgr.cpp:851/852` queue -> type          | 钩子 `OnQueueIdToArenaType`       | (A) |
//   | `BattlegroundMgr.cpp:1147` queueToBg += 一行          | 补表 `BattlegroundMgr::queueToBg` | (A) |
//   | `BattlegroundMgr.cpp:487` 每队上限 1 人               | 由 GetReqPlayersForType(1)/2 得出 | (A) |
//   | `ArenaTeam.cpp:627` 1v1 结算倍率                      | 钩子 `OnGetArenaPoints`           | (A) |
//   | `World.h:188-211/399-400` 5 个 CONFIG 项              | `sConfigMgr->GetOption<T>`        | (A) |
//   | `ScriptLoader.cpp:89/827` AddSC                       | `AddSC_zh_pvp_arena1v1`           | (A) |
//   | `Battleground.cpp:478` 1v1 人齐即提前开场              | **无钩子 ⇒ 不可表达** [差异 1]     | (C) |
//   | `BattleGroundHandler.cpp:127/310/377` 队列互斥清单     | **无钩子 ⇒ 不可表达** [差异 2]     | (C) |
//   | `BattleGroundHandler.cpp:581/1054` 入场再查天赋        | 旧代码**恒为假** ⇒ 死代码, 不迁    | —   |
//   | `BattleGroundHandler.cpp:837` 客户端第四项 -> 1v1      | 需改过的客户端 ⇒ 线上不可达, 不迁  | —   |
//
//   (A) = 语义等价, 仅从"改核心"改成"钩子 / 补表 / 配置项"。
//   (C) = 不可表达(钩子缺失), 登记为已知差异。
//
// --------------------------------------------------------------------------------------------------
// ★ 本序位"提升可读性 / 可维护性"的落点(相对旧 `npc_arena1v1.cpp` 410 行)
// --------------------------------------------------------------------------------------------------
// (1) **一个脚本类 vs 三件事**: 旧的 `npc_1v1arena` 一个类同时充当"菜单渲染 + 入 inputbox 处理 +
//     队列操作 + 配置装载", 且创建队伍(约 30 行)与 gossip 渲染交织在一个文件里。
//     本实现按职责切成三类: ① 菜单/话术(gossip 三入口, 只做"问"和"答"); ② 玩法动作
//     (`CreateTeam` / `JoinQueue` / `LeaveQueue` / `DisbandTeam` / `SendStats`);
//     ③ 判据(`IsLevelAllowed` / `IsEventRunning` / `HasForbiddenTalent`)。
// (2) **魔法数字 ⇒ 命名**: 旧 gossip 的 action 是裸的 1/2/3/4/5/20, 且 **1 走.code 分支、
//     其余走 .select 分支**、8 是完全注释掉的死菜单 ⇒ 本实现用 `Arena1v1GossipAction` 枚举,
//     读者不必回看渲染端才知道哪个数字走哪条路径。
// (3) **失败原因 ⇒ 枚举**: 旧 `JoinQueueArena` 对 9 种失败统统 `return false`, 调用方只能给玩家
//     一句万能的"加入队列发生了部分错误." ⇒ 本实现返回 `Arena1v1JoinResult`, 玩家侧**照旧**
//     只看到那一句话(不改观感), 但日志里能精确定位是哪一步失败。
// (4) **配置 ⇒ 值对象快照**: 旧实现把禁用天赋 id 放在**文件级全局** `std::vector forbiddenTalents`
//     里 push_back, `.reload config` 会**无限累加**(见缺陷 [1]); 本实现把全部配置收进
//     `Arena1v1Config` 并在装载时**整体重建**, 对外只按快照消费 ⇒ 既修了累加, 也让"有哪些开关"
//     在一处可见。
// (5) **删掉常量里的天书**: 旧 `Create(...4283124816, 45, 4294242303, 5, 4294705149)` 是四个
//     硬编码的队徽颜色/样式 ⇒ 本实现换成 `ARENA1V1_EMBLEM_*` 常量组并注明"值未改"。
// (6) **删掉不可达代码**: 旧 `case 8 Script Info`(唯一入口那行被注释掉)⇒ 整体不迁, 登记进
//     features.txt 序位 65 节的"未迁移的死代码"; 内层那个空 `for (rank...)` 循环体则见下"刻意不修"。
//
// --------------------------------------------------------------------------------------------------
// ★ 已修复的旧核心缺陷(逐条三段式见 `features.txt` 序位 65 节 (3))
// --------------------------------------------------------------------------------------------------
// [1] **重复装载时禁用天赋表无限增长**: 旧 `OnAfterConfigLoad` 每次都对文件级全局
//     `forbiddenTalents` 做 `push_back`(从不 clear)⇒ `.reload config` 每执行一次, 表就翻倍。
//     ⇒ 本实现在 `LoadConfig` 里**整体重建** `forbiddenTalentIds`。观感: 无差别(重复的 id 不影响
//     `find`), 但不再随 reload 次数线性膨胀。回退: 把赋值改回 push_back。
// [2] **统计文案被当格式串**: 旧 `PSendSysMessage(sendmess.c_str())` —— 文案来自**运营配表**
//     (`__提示文本` ID=98), 里面若含 `%` 就会被当 printf 格式串, 轻则乱码重则读越界。
//     ⇒ 本实现用 `SendSysMessage`(纯回显, 不解析)。观感: 仅在该配表含 `%` 时不同。
// [3] **"创建成功"的三步没有写在一处**: 旧 `CreateArenateam` 里 `delete arenaTeam; return false`
//     这条失败路径本身是正确的; 真正容易读错的是成功路径 —— `AddArenaTeam` 之后还要再
//     `AddMember`, 三步必须有先后。本实现把这三步收进 `CreateTeam` 一个函数里并按旧顺序编排,
//     ⇒ 属于**可读性修复**(旧代码没有错, 只是把三件事摊在两处), 不计入行为差异。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意**不**修的旧行为(动了就会改变线上观感)
// --------------------------------------------------------------------------------------------------
//   * **禁用天赋的判据不含"玩家是否真的点了"**: 旧循环只问"`sTalentStore` 里**存在**这个天赋吗",
//     完全不看 `player` ⇒ 一旦运营配了 `ForbiddenTalentsIDs`, **所有人**都会被拦。
//     本实现逐位保留(不补"玩家是否真的点了"这层判据), 并把这一事实写进函数名与注释 ——
//     它是"看起来像 bug、但补上就会改变线上观感"的那类地方。默认配置缺这一行 ⇒ 列表为空 ⇒
//     无人被拦。
//   * **天赋点阈值分支永远走不到**: 旧 `count` 在内层循环里从未自增 ⇒ `count >= threshold`
//     只有运营把 `ForbiddenTalentpoints` 配成 `<= 0` 时才会成立(一旦成立 ⇒ 全员被拦)。
//     本实现同样保留, 但把 `count` 改名为 `spentPoints` 并在注释里钉死"它恒为 0"。
//     装载期对这种畸形配置打一条 LOG_WARN(只加日志, 不改行为)。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(不可表达, 全部登记不修)
// --------------------------------------------------------------------------------------------------
//   [1] **1v1 不再"人齐即提前开场"**: 旧 `Battleground.cpp:478` 会在双方到齐后把开门倒计时
//       压到 `StartDelayTimes[BG_STARTING_EVENT_THIRD]`。新核心的开场时序完全写在核心里,
//       没有任何钩子可以改这个值 ⇒ 1v1 需要等满完整的开门倒计时(多几秒), 不影响胜负结果。
//   [2] **1v1 队列不参与核心的"竞技场队列互斥"检查**: 旧 `BattleGroundHandler.cpp:127/310/377`
//       的互斥清单里逐字列了 `BATTLEGROUND_QUEUE_1v1`(排了 1v1 就不许再排别的)。新核心的同一
//       清单只列 2v2/3v3/5v5, 没有钩子可补 ⇒ **先排 1v1 再去找战场管理员排别的是允许的**。
//       反向(先排了 BGs 再点 1v1 gossip)由本实现自己的 `InBattleground()` 判据挡住, 与旧核心同。
//   [3] **1v1 战队与 5v5 战队共用槽位 2**(照搬, 不是缺陷): 见 `ARENA1V1_TEAM_SLOT` 的注释 ——
//       旧核心 `MAX_ARENA_SLOT = 3` 逼它这么做, 本实现沿用 ⇒ "同角色不能同时拥有 1v1 队与 5v5 队"
//       这一限制在新核心里**照旧存在**。
//       ⚠️ 新核心的 `MAX_ARENA_SLOT` 已经是 4(3 号槽空着)⇒ 想解除这个限制只需把那个常量改成 3,
//          一行改动、零核心改动 —— 但那是**行为变更**, 故默认不改, 仅在此登记为可选项。
//       副作用(同一个角色**不能同时拥有 1v1 队与 5v5 队**)在旧核心同样存在, 照搬。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全
// --------------------------------------------------------------------------------------------------
//   `LoadConfig` 跑在**世界线程**(启动 / `.reload config`); gossip 三入口跑在**世界会话线程**;
//   `OnGameEventStop` 跑在**世界线程**的 Update 里; `OnGetArenaPoints` 跑在世界线程的结算里。
//   ⇒ 全部可变状态由 `m_mutex` 保护, 对外入口一律**快照**: "取锁 → 拷一份 Config → 放锁 → 消费",
//   临界区内不做 DB、不发包、不回调核心。Type/Queue 补表是**一次性**的(`std::once_flag`),
//   补表之后再无任何写操作 ⇒ 补表之后的多线程读天然安全。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 三类 1v1 标识(旧核心靠"改核心枚举"拿到; 本模块只在本地使用, 其中队伍 Type 会落库)
// --------------------------------------------------------------------------------------------------
//   旧 `Battleground.h:213` `ARENA_TYPE_1v1 = 1`(发进 SMSG_BATTLEFIELD_STATUS 给客户端)。
constexpr uint8 ARENA1V1_ARENA_TYPE = 1;

//   旧 `ArenaTeam.h:71` `ARENA_TEAM_1v1 = 1`(写进 `arena_team.Type` 列, 【会落库】)。
//   ⚠️ 这是唯一会落到数据库里的值 —— 线上已有的 1v1 战队行 `Type = 1`, 数值必须一致。
constexpr uint32 ARENA1V1_TEAM_TYPE = 1;

//   旧 `Miscellaneous/SharedDefines.h:3441` `BATTLEGROUND_QUEUE_1v1 = 11`。
//   ⚠️ 11 必须在 `[11, MAX_BATTLEGROUND_QUEUE_TYPES)` 内 —— 上限是 20, 官方只用到 10,
//      故 11~19 都是空闲槽位。选 11 是为了**与旧核心完全一致**(万一有人调试/埋点认这个数)。
constexpr uint32 ARENA1V1_QUEUE_ID = 11;

//   旧 `ArenaTeam.cpp:585` `case ARENA_TEAM_1v1: return 2;` —— 1v1 战队占的**槽位**。
//   ⚠️⚠️ 旧核心让它与 **5v5 共用槽位 2**, 因为旧核心 `MAX_ARENA_SLOT = 3`(`ArenaTeam.h` 里,
//      注释写的是 "0..2 slots")—— 没有第 4 个槽可用 ⇒ **同角色不能有 1v1 队 + 5v5 队**。
//   本实现**沿用 2**(逐位复刻旧行为, 见文件头 [已知差异 3])。
//   ⚠️ 但请注意新核心的 `MAX_ARENA_SLOT` 已经是 **4**(同一行注释仍是 "0..2 slots", 即 3 号槽
//      **空着没人用**)⇒ 槽 3 在新核心是**安全**的(数组有 4 个元素), 没有越界风险。
//      ⇒ 若运营希望"1v1 与 5v5 可以并存", 只需把本常量改成 3 —— 一行改动, 且不需要改核心。
//        那属于**行为变更**(旧核心不允许并存), 因此默认不改, 只在 `features.txt` 里登记这条选项。
constexpr uint8 ARENA1V1_TEAM_SLOT = 2;

//   旧 `ArenaTeam.cpp:1040` `case ARENA_TEAM_1v1: return 2;` —— 打一场 1v1 总共需要几个人。
//   核心在创建 BG 时会拿它算 `maxPlayersPerTeam = 2 / 2 = 1` ⇒ 【每队 1 人】这条不用自己写。
constexpr uint8 ARENA1V1_REQUIRED_PLAYERS = 2;

// --------------------------------------------------------------------------------------------------
// 队徽四件套(旧 `CreateArenateam` 里的四个裸常量 4283124816 / 45 / 4294242303 / 5 / 4294705149)
// —— 值一概未改, 只是给了名字。
// --------------------------------------------------------------------------------------------------
constexpr uint32 ARENA1V1_EMBLEM_BACKGROUND_COLOR = 4283124816;
constexpr uint8  ARENA1V1_EMBLEM_STYLE            = 45;
constexpr uint32 ARENA1V1_EMBLEM_COLOR            = 4294242303;
constexpr uint8  ARENA1V1_EMBLEM_BORDER_STYLE     = 5;
constexpr uint32 ARENA1V1_EMBLEM_BORDER_COLOR     = 4294705149;

// --------------------------------------------------------------------------------------------------
// gossip action(旧 `OnGossipSelect` 里的裸 case 常量; 数值必须与旧核心一致才能沿用旧客户端菜单)
// --------------------------------------------------------------------------------------------------
enum Arena1v1GossipAction : uint32
{
    ARENA1V1_ACTION_CREATE_TEAM   = 1,   // 旧 case 1  —— 需输入队名, 走 OnGossipSelectCode
    ARENA1V1_ACTION_JOIN_RATED    = 2,   // 旧 case 2  —— 竞技赛(有队伍才能排)
    ARENA1V1_ACTION_LEAVE_QUEUE   = 3,   // 旧 case 3  —— 离开队列
    ARENA1V1_ACTION_STATISTICS    = 4,   // 旧 case 4  —— 查阅统计
    ARENA1V1_ACTION_DISBAND_TEAM  = 5,   // 旧 case 5  —— 解散队伍
    ARENA1V1_ACTION_JOIN_SKIRMISH = 20   // 旧 case 20 —— 练习赛(不需要队伍)
    // ⚠️ 旧 case 8 "Script Info" **不迁移**: 它唯一的入口是 `OnGossipHello` 末尾那行被注释掉的
    //    `ADD_GOSSIP_ITEM(..., 8)`(`npc_arena1v1.cpp:274`) ⇒ 玩家侧完全不可达 ⇒ 死菜单。
    //    同理旧的 "返回上一级"(case 7)没有任何分支处理, 落到 switch 外 ⇒ 等价于重开菜单,
    //    本实现没有为它建枚举项(未列出的 action 一律走"重开菜单", 见 `OnGossipSelect`)。
};

// 台词 ID(旧 `SEND_GOSSIP_MENU(68, ...)`; npcText 68 由运营在世界库 npc_text 里配置)。
constexpr uint32 ARENA1V1_GOSSIP_TEXT_ID = 68;

// --------------------------------------------------------------------------------------------------
// 加入队列的失败原因(只进日志; 玩家侧永远只看得到那一句"加入队列发生了部分错误.")
// --------------------------------------------------------------------------------------------------
enum class Arena1v1JoinResult : uint8
{
    Ok = 0,
    LevelTooLow,           // 旧 `JoinQueueArena` 第二个判据(第一个被检查的门)
    AlreadyInBattleground, // 旧 `player->InBattleground()`
    NoTemplate,            // 找不到 BATTLEGROUND_AA 模板
    ArenaDisabled,         // `DisableMgr` 禁掉了竞技场
    NoBracket,             // 等级区间(PvPDifficulty)取不到
    AlreadyQueued,         // 已经在同一个队列里
    NoFreeQueueSlot,       // 队列槽位满了(玩家最多同时排 2 个)
    NoArenaTeam            // 竞技赛但没有 1v1 队伍
};

// --------------------------------------------------------------------------------------------------
// 一份配置快照(锁外消费的唯一形态, 见文件头"线程安全")
// --------------------------------------------------------------------------------------------------
struct Arena1v1Config
{
    bool                enabled                = true;    // Arena.1v1.Enable
    int32               minLevel               = 80;      // Arena.1v1.MinLevel
    int32               costs                  = 400000;  // Arena.1v1.Costs(单位: 铜)
    uint32              eventId                = 130;     // Arena.1v1.Event
    float               arenaPointsMultiplier  = 0.64f;   // Arena.1v1.ArenaPointsMulti
    bool                blockForbiddenTalents  = true;    // Arena.1v1.BlockForbiddenTalents
    int32               forbiddenTalentPoints  = 35;      // Arena.1v1.ForbiddenTalentpoints
    std::vector<uint32> forbiddenTalentIds;               // Arena.1v1.ForbiddenTalentsIDs(逗号分隔)
};

class Arena1v1
{
public:
    static Arena1v1* instance()
    {
        static Arena1v1 instance;
        return &instance;
    }

    // ==============================================================================================
    //  一次性: 把 1v1 注册进核心的竞技场类型系统(替代旧核心"改枚举 + 补 switch")
    // ==============================================================================================
    //  ⚠️ 为什么必须"一次性": 补表写的是核心的**公有静态容器**, 之后会被多个地图更新线程并发读
    //     (资格判断 / 创建 BG / 队列配对)。用 `std::once_flag` 保证只写一次, 且**在启动期完成**
    //     ⇒ 之后的读永远是纯读, 不存在"边读边写"的竞争。`.reload config` 会再走一次本函数,
    //     但 `once_flag` 只会放行第一次。
    //  ⚠️ 为什么写在这里而不是 `.cpp` 的静态初始化里: 那些静态容器本身是核心 .cpp 的静态成员,
    //     模块层的静态初始化顺序对它们没有保证 ⇒ 必须等 `OnAfterConfigLoad` 之后再写。
    void RegisterArenaTypesOnce();

    // ==============================================================================================
    //  配置装载(WorldScript::OnAfterConfigLoad —— 启动与 `.reload config` 都会走)
    // ==============================================================================================
    void LoadConfig(bool reload);

    // ==============================================================================================
    //  gossip 三入口(CreatureScript 只负责把事件转进来, 不判业务)
    // ==============================================================================================
    void OnGossipHello(Player* player, Creature* creature);

    // 普通菜单点击(`OnGossipSelect`)。未列出的 action = 旧核心的"落到 switch 外" ⇒ 重开菜单。
    void OnGossipSelect(Player* player, Creature* creature, uint32 action);

    // 带输入框的菜单点击(`OnGossipSelectCode`)—— 目前只有"创建队伍"这一项走这条路。
    void OnGossipSelectCode(Player* player, Creature* creature, uint32 action, std::string const& code);

    // ==============================================================================================
    //  钩子入口(由 Arena1v1Hooks.cpp 的脚本类转发进来)
    // ==============================================================================================
    // 旧 `eventstop::OnStop` —— 活动结束的那一刻结算竞技场点数。
    void OnGameEventStop(uint16 eventId);

    // 旧 `ArenaTeam.cpp:627` —— 1v1 队伍的点数结算乘一个专属倍率。
    void OnGetArenaPoints(ArenaTeam* team, float& points) const;

    // 旧 `BattlegroundMgr.cpp:818/819` —— arenaType -> queueId 的 switch 分支。
    void OnTypeIDToQueueID(uint8 arenaType, uint32& queueTypeID) const;

    // 旧 `BattlegroundMgr.cpp:851/852` —— queueId -> arenaType 的 switch 分支。
    void OnQueueIdToArenaType(uint32 bgQueueTypeId, uint8& arenaType) const;

private:
    Arena1v1() = default;
    ~Arena1v1() = default;
    Arena1v1(Arena1v1 const&) = delete;
    Arena1v1& operator=(Arena1v1 const&) = delete;

    // ----------------------------------------------------------------------------------------------
    // 取一份配置快照(唯一的配置读取方式, 见文件头"线程安全")
    // ----------------------------------------------------------------------------------------------
    Arena1v1Config SnapshotConfig() const;

    // ----------------------------------------------------------------------------------------------
    // "Arena.1v1.ForbiddenTalentsIDs"(逗号分隔的天赋 id)的解析:
    //   旧 `OnAfterConfigLoad` 对文件级全局 `forbiddenTalents` 只 push_back(从不 clear)
    //   ⇒ `.reload config` 每跑一次, 表就翻倍。本实现每次装载都**整体重建**一份。
    // ----------------------------------------------------------------------------------------------
    static std::vector<uint32> ParseTalentIds(std::string const& text);

    // ----------------------------------------------------------------------------------------------
    // 判据(全部是纯查询: 不发包、不改状态)
    //
    // ⚠️ 参数一律用**引用**而不是指针 —— 空指针由上面的公开入口挡掉, 进到这里就一定是有效的:
    //    旧 `JoinQueueArena` / `CreateArenateam` 每个函数开头都是 `if (!player || !me) return false`,
    //    而调用方(gossip 钩子)本身已经在入口处保证过有效性 ⇒ 每层重复判空只会稀释真正要说的事。
    // ----------------------------------------------------------------------------------------------
    bool IsLevelAllowed(Player const& player, Arena1v1Config const& cfg) const;

    // 活动是否进行中。未开启时把"还剩多久"写进 outMessage(空串 = 事件 ID 本身非法)。
    bool IsEventRunning(Arena1v1Config const& cfg, std::string& outMessage) const;

    // ⚠️ 名字看起来是"玩家有没有被禁天赋", 但旧逻辑问的是"这张表里**存在**该天赋吗" ——
    //    刻意保留(逐字)的旧语义, 详见文件头"刻意不修的旧行为"。返回 true = 拦下。
    bool HasForbiddenTalent(Player& player, Arena1v1Config const& cfg) const;

    // ----------------------------------------------------------------------------------------------
    // 玩法动作
    // ----------------------------------------------------------------------------------------------
    // 菜单渲染(旧 `OnGossipHello` 里那串 ADD_GOSSIP_ITEM, 与填充顺序逐条对齐)
    void BuildMenu(Player& player, Creature& creature, Arena1v1Config const& cfg) const;

    // 创建 1v1 战队(旧 `CreateArenateam`; Create → AddArenaTeam → AddMember 三步收在一处)。
    // ⚠️ 调用方负责扣钱 —— 旧 `OnGossipSelectCode` 就是这么写的(扣钱在创建**之后**)。
    bool CreateTeam(Player& player, std::string const& teamName) const;

    // 入队(竞技赛 rated=true / 练习赛 rated=false)。失败原因只在日志里。
    Arena1v1JoinResult JoinQueue(Player& player, bool rated, Arena1v1Config const& cfg) const;

    // 离队: 旧 `case 3` 是手工拼一个 CMSG_BATTLEFIELD_PORT 再喂给 `HandleBattleFieldPortOpcode`。
    void LeaveQueue(Player& player) const;

    // 解散队伍: 旧 `case 5` 同样手工拼 CMSG_ARENA_TEAM_LEAVE。
    void DisbandTeam(Player& player) const;

    // 发送统计(文案来自运营配表 `__提示文本` ID=98)。
    void SendStats(Player& player) const;

    mutable std::mutex m_mutex;
    Arena1v1Config     m_config;   // 唯一可变状态; 只由 LoadConfig 整体重建
};

#define sArena1v1 Arena1v1::instance()

#endif // MODZH_PVP_ARENA1V1_H__
