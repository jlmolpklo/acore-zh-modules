#ifndef MODZH_PVP_ARENATOPTEAMS_H__
#define MODZH_PVP_ARENATOPTEAMS_H__

#include <cstdint>
#include <string>
#include <vector>

#include "Define.h"
#include "ScriptedGossip.h"   // GOSSIP_ACTION_INFO_DEF(下方 gossip action 枚举的基值)

class Creature;
class Player;

// ==================================================================================================
// mod-zh-pvp / B7 · 序位 66 `Other(拆分)` —— pvp 部分之 ArenaTopTeams(竞技场天梯榜)
//
// 玩法一句话: 地图上摆一个 gossip NPC(`ScriptName = arena_top_teams`), 玩家找它对话可以
//   * 浏览三种天梯的**前 10 名**: 2v2 / 3v3 / 1v1(本服的 1v1 战队, 见下"与序位 65 的关系");
//   * 点某一支队伍 ⇒ 看它的评级 / 名次 / 本周战绩 / 赛季战绩 / 队长 / 成员名单(含每人种族职业);
//   * "竞技场排名?" 给一句说明文案; "返回" 关掉对话框。
//   纯**只读浏览**功能 —— 不写任何表、不消耗任何货币、不产生任何玩家状态。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心形态(逐项考古结论)
// --------------------------------------------------------------------------------------------------
//   源文件: `xiaohuaiazcore/src/server/scripts/Custom/Other/JJC.cpp`(354 行, 活行 295) ——
//           **单文件单类**, 一个 `arena_top_teams : CreatureScript` 里塞了"菜单渲染 + 查库 +
//           文案拼装"三件事。
//   启用性: 三层全活 ——
//     * 编译: `Custom/CMakeLists.txt` 用 `file(GLOB_RECURSE Custom/*.cpp)` 收目录 ⇒ 自动进构建;
//     * 注册: 旧 `ScriptLoader.cpp:90` `void AddSC_arena_top_teams();`(作者自注"天梯不完美")
//             + `:828` `AddSC_arena_top_teams();`;
//     * 触发: `CreatureScript("arena_top_teams")` ⇒ 只要世界库某只生物的
//             `creature_template.ScriptName = 'arena_top_teams'` 就会走它。
//   数据面: **零自管表、零 SQL 建表** —— 只读三张核心表:
//     `arena_team`(竞技场战队) / `arena_team_member`(战队成员) / `characters`(成员姓名·种族·职业·等级)。
//     ⇒ 本序位**不需要任何 sql/base 文件**(核心表已由 `apps/verify_module.py` 内置豁免)。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心侵入面 vs 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   | 旧核心写法                                        | 新核心落点                          | 级别 |
//   |---------------------------------------------------|-------------------------------------|------|
//   | `ADD_GOSSIP_ITEM(icon, text, sender, action)`      | `AddGossipItemFor(player, icon, ...)` | (A) |
//   | `SEND_GOSSIP_MENU(id, guid)`                       | `SendGossipMenuFor(player, id, guid)` | (A) |
//   | `PlayerTalkClass->ClearMenus()`                    | `ClearGossipMenuFor(player)`          | (A) |
//   | `PlayerTalkClass->SendCloseGossip()`               | `CloseGossipMenuFor(player)`          | (A) |
//   | `CharacterDatabase.PQuery("...%u", a, b)`          | `CharacterDatabase.Query("...{}", a, b)` | (A) |
//   | `fields[i].GetUInt32()/GetString()/GetUInt8()`     | `fields[i].Get<uint32>()/<std::string>()/<uint8>()` | (A) |
//   | `player->GetSession()->SendNotification("...")`    | `ChatHandler(session).SendNotification(...)` | (A) |
//   | `ChatHandler(session).PSendSysMessage("...")`      | 同名保留                             | (—) |
//   | `ScriptLoader.cpp:90/828` `AddSC_arena_top_teams`  | `AddSC_zh_pvp_arenatopteams`         | (A) |
//   | gossip 菜单本体                                     | **零核心侵入** —— 纯 NPC 脚本路径     | (A) |
//
//   (A) = 可在模块内等价落地。⇒ **本序位是 B7 里少见的"零核心侵入"序位**(与 60/64 同类)。
//   旧核心那三个 `switch` 里的**裸数字**(icon 4/7/0、type 2/3/5)一律换成有名字的常量,
//   数值**逐位未改**(见下方常量区注释)。
//
// --------------------------------------------------------------------------------------------------
// ★ 与序位 65 1v1arena 的关系(唯一的外部依赖, 同模块内 `#include`)
// --------------------------------------------------------------------------------------------------
//   旧核心的"5v5 槽位"在本服被**挪作 1v1**: 菜单第 4 项的文案是 `竞技场1v1`,
//   而它的查询条件是 `arena_team.type = 1`。
//   这个 `1` 正是序位 65 落地的 `ARENA1V1_TEAM_TYPE`(旧 `ArenaTeam.h:71` `ARENA_TEAM_1v1 = 1`,
//   **会落进 `arena_team.Type` 列**)⇒ 两处必须共用一个常量来源: 本序位的 `.cpp`
//   `#include "Arena1v1.h"` 取该常量, **不另写字面量**(写两份 = 将来改一处漏一处)。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧核心缺陷(本序位修复, 逐条留痕见 features.txt)
// --------------------------------------------------------------------------------------------------
//   (1) `teamTypeToOption()` **没有 `default` 且返回未初始化的局部变量** ——
//       它只有 `case 2 / 3 / 5`, 而本服真实存在的是 `type = 1`(1v1) ⇒ 走详情页时
//       `parentOption` 是**栈上的垃圾值**, 被当成 gossip action 发给客户端;
//       玩家点详情页里任意一行(队名 / 等级 / 本周 / 赛季 / 成员行)都会把这个垃圾值原样回传,
//       而 `default:` 分支又写着 `if (uiAction > ARENA_START_TEAM_LOOKUP)` ⇒ 垃圾值一旦大于
//       该阈值, 就会被 `uiAction - ARENA_START_TEAM_LOOKUP` 当成 **teamId** 去查库
//       ⇒ 玩家可主动触发的未定义行为。**已修**: 补 `case ARENA1V1_TEAM_TYPE` + `default` 兜底。
//   (2) `optionToTeamType()` 同款写法(无 `default` + 未初始化) —— 当前调用点只有三处且全命中
//       `case`, **不可达**, 但同属 UB 写法 ⇒ 一并消掉(不登记为"缺陷", 登记为"同源加固")。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意偏离旧核心的两处(都是"行为变更", 不是等价迁移, 已登记)
// --------------------------------------------------------------------------------------------------
//   (a) `SendNotification("竞技场队未找到...")` 显式传 `std::string_view`。
//       新核心 `ChatHandler::SendNotification` 有两个重载: `std::string_view`(原样发) 与
//       `char const* fmt, Args&&...`(**先过 `Acore::StringFormat`**)。
//       传字面量会命中后者 ⇒ 文案被当成格式串: 将来运营把这句话改成含 `{` 的文案就会
//       抛 `fmt` 异常/被吃掉。本序位要的是"**原样**把话说出去" ⇒ 显式 `string_view`
//       (与 `mod-zh-base` 对 `PSendSysMessage` 的既有结论同源)。
//   (b) `raceToString` 里 `RACE_GNOME` 的文案是英文 `"Gnome"`, 而同一张表里另外 9 个种族
//       (含 `RACE_TROLL` / `RACE_DRAENEI`)全是中文 ⇒ 明显是漏改。已统一为 `"侏儒"`。
//       影响面: 仅"成员名单里侏儒角色显示的名字", 不涉及任何数值/流程。回退: 改回 `"Gnome"`。
//
// --------------------------------------------------------------------------------------------------
// ★ 等价简化(不是缺陷, 不计入修复数)
// --------------------------------------------------------------------------------------------------
//   (c) 成员名单表头 `((memberCount == 1) ? " 成员" : " 成员")` —— 两个分支**完全相同**,
//       是作者写了一半的复数处理。已简化为单串 `" 成员"`, 渲染结果逐字不变。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意保留的旧行为(看着奇怪, 但**不要**顺手"修正")
// --------------------------------------------------------------------------------------------------
//   (1) 详情页的"等级"一行写成 `Type: {type}v{type}` —— 对 `type = 1` 恰好渲染成 `1v1`,
//       对 2/3/5 也各自成立 ⇒ 保持原样, 不做"改写成固定文案"。
//   (2) "本周 / 全赛季"两行的百分比与 `win` 之间**没有空格**(旧核心字符串拼接如此),
//       且百分比前有 `|cFF1E90FF`、后面才 `|r` ⇒ 逐字保留。
//   (3) `getWinPercent` 用**整数**百分比(`wins * 100 / total`), 且 `total == 0` 时返回 `"0%"`。
//   (4) 三个菜单正文的 `npc_text` 分别是 90085 / 90086 / 90087, 空榜分支用的是 **1**(默认文本)
//       —— 值一概未改(见下方"运行期依赖")。
//   (5) 详情页里"点任意一行 ⇒ 回到上一级天梯列表"是靠"每行的 action 都填 `parentOption`"
//       实现的 —— 不是 bug, 是旧核心的导航手法, 保留。
//   (6) 详情页的 action 是 `ARENA_TOP_ACTION_TEAM_LOOKUP + teamId`(阈值 1005), 而
//       `ARENA_TOP_ACTION_HELP`(10999)也落在"大于阈值"的区间里 ⇒ `teamId == 9994` 时两者撞号。
//       旧核心同款编码 ⇒ 逐字保留, 不发明新编码(现实中 `arenaTeamId` 是自增主键, 远到不了 9994)。
//
// --------------------------------------------------------------------------------------------------
// ★ 运行期依赖(上线前必须由运营在世界库配好; 本地无 DB, 只能登记)
// --------------------------------------------------------------------------------------------------
//   1. `creature_template.ScriptName = 'arena_top_teams'` —— 配在哪只 NPC 上就由哪只提供本菜单。
//      ⚠️ **不要**同时把该 entry 配进主功能菜单(`__主功能配置`): 新架构里
//      `AllCreatureScript::CanCreatureGossipHello`(framework `MainFunc`)排在
//      `CreatureScript::OnGossipHello` **之前**, 且以 `HasGossipData(creature)` 为判据
//      —— 同时配了两边时主功能菜单会**抢先接管**, 本菜单永远不显示。
//   2. `npc_text` 90085 / 90086 / 90087 三行(菜单正文)。缺行时客户端显示空白正文,
//      **不报错、不崩服**(与旧核心一致)。
//   3. 三张核心表必须存在(`arena_team` / `arena_team_member` / `characters`) —— 官方 AC 自带。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程/状态面(本序位"不需要锁"的理由)
// --------------------------------------------------------------------------------------------------
//   本类**没有任何模块自管状态**: 不缓存、不落库、不注册任何注册表键。
//   每个 gossip 入口都是"当场查库 → 当场拼包 → 结束", 局部变量全在栈上。
//   ⇒ 无需 `std::mutex`(与 60-65 那些"按 GUID 存状态"的序位形态不同),
//     也无需 `OnPlayerLogout` 清理。**将来若要加缓存, 必须回来补锁** ——
//     gossip 入口跑在地图更新线程上(`Map::Update`), 多张地图并行。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// gossip action(旧 `enum enus`: `ARENA_2V2_LADDER` 等)
//   ⚠️ 数值必须与旧核心一致: `GOSSIP_ACTION_INFO_DEF` 新旧核心都是 **1000**
//      (旧 `ScriptedGossip.h:57` / 新 `ScriptedGossip.h:68`, 已逐字核对)。
//   ⚠️ 常量**改名**了(`ARENA_5V5_LADDER` → `ARENA_TOP_ACTION_1V1_LADDER`): 旧名字与它实际
//      查询的 `type = 1`(1v1) 自相矛盾, 是本序位可读性改造的一部分。action 对客户端是
//      **不透明标识**(客户端只负责回传) ⇒ 改名零影响, 值未改。
// --------------------------------------------------------------------------------------------------
enum ArenaTopGossipAction : uint32
{
    ARENA_TOP_ACTION_2V2_LADDER  = GOSSIP_ACTION_INFO_DEF + 1,    // 旧 ARENA_2V2_LADDER
    ARENA_TOP_ACTION_3V3_LADDER  = GOSSIP_ACTION_INFO_DEF + 2,    // 旧 ARENA_3V3_LADDER
    ARENA_TOP_ACTION_1V1_LADDER  = GOSSIP_ACTION_INFO_DEF + 3,    // 旧 ARENA_5V5_LADDER(菜单文案是"竞技场1v1")
    ARENA_TOP_ACTION_GOODBYE     = GOSSIP_ACTION_INFO_DEF + 4,    // 旧 ARENA_GOODBYE
    ARENA_TOP_ACTION_TEAM_LOOKUP = GOSSIP_ACTION_INFO_DEF + 5,    // 旧 ARENA_START_TEAM_LOOKUP
    ARENA_TOP_ACTION_HELP        = GOSSIP_ACTION_INFO_DEF + 9999  // 旧 ARENA_HELP
};

// 每个天梯菜单最多列几支队伍(旧 `ARENA_MAX_RESULTS = 10`; 同时是 SQL 的 `LIMIT`)。
constexpr uint32 ARENA_TOP_MAX_RESULTS = 10;

// 菜单正文的 `npc_text` ID(旧 `SEND_GOSSIP_MENU(90085/90086/90087, ...)`, 值未改)。
constexpr uint32 ARENA_TOP_TEXT_LADDER       = 90085;  // 主菜单(OnGossipHello)
constexpr uint32 ARENA_TOP_TEXT_LADDER_LIST  = 90086;  // 有数据的天梯列表
constexpr uint32 ARENA_TOP_TEXT_TEAM_DETAIL  = 90087;  // 队伍详情
constexpr uint32 ARENA_TOP_TEXT_EMPTY_LADDER = 1;      // 空榜(旧核心用的是默认文本 1)

// --------------------------------------------------------------------------------------------------
// 查询结果(纯数据; 只在本类内部流转, 不进任何容器、不跨线程)
// --------------------------------------------------------------------------------------------------
struct ArenaTopLadderRow
{
    uint32      teamId{0};
    std::string name;
    uint32      rating{0};
};

struct ArenaTopTeamDetail
{
    std::string name;
    uint32      rating{0};
    uint32      seasonWins{0};
    uint32      seasonLosses{0};
    uint32      weekWins{0};
    uint32      weekLosses{0};
    uint32      rank{0};
    uint32      captainGuid{0};
    uint32      type{0};
};

struct ArenaTopMember
{
    uint32      guid{0};
    uint32      personalRating{0};
    uint32      weekWins{0};
    uint32      weekLosses{0};
    uint32      seasonWins{0};
    uint32      seasonLosses{0};
    std::string name;
    uint8       race{0};
    uint8       clazz{0};   // 旧核心形参名 `Class`; `class` 是关键字 ⇒ 改名, 语义未变
    uint32      level{0};   // 旧核心读了这一列却**从未使用**(见 features.txt 序位 66 节"刻意保留")
};

// 天梯 ⇄ `arena_team.type` 对照表的**元素类型**(表体 `kLadders` 定义在 `.cpp` 的匿名命名空间里)。
//   * 两个方向都由这一张表查(`TeamTypeFromAction` / `ParentActionFromTeamType`)
//     —— 旧核心是同一份映射手写了两个 `switch`, 且两边 case 集合还不一致(缺陷 (1) 的成因)。
//   * `teamType == 0` 约定为"不是任何天梯"(0 不是合法的 `arena_team.type`)。
struct ArenaTopLadder
{
    uint32 action{0};     // 菜单项 action(如 `ARENA_TOP_ACTION_2V2_LADDER`)
    uint32 teamType{0};   // 对应的 `arena_team.type`
};

class ArenaTopTeams
{
public:
    static ArenaTopTeams* instance()
    {
        static ArenaTopTeams instance;
        return &instance;
    }

    // ==============================================================================================
    //  gossip 两入口(`ArenaTopTeamsHooks.cpp` 的 `CreatureScript` 只做转发, 不判业务)
    // ==============================================================================================
    //  ⚠️ `OnGossipHello` **不要**自己清菜单: 核心 `ScriptMgr::OnGossipHello`
    //     (`CreatureScript.cpp:38`) 在派发前已经调过 `ClearGossipMenuFor(player)`
    //     —— 旧核心也是这个顺序(核心 `PrepareGossipMenu` 清, 再调脚本)。
    //     多清一次不会出错, 但会让人误以为"这里需要清" ⇒ 刻意不写。
    void OnGossipHello(Player* player, Creature* creature);

    // 普通菜单点击。旧核心的 `default:` 分支(队伍详情页)也走这里。
    void OnGossipSelect(Player* player, Creature* creature, uint32 action);

private:
    ArenaTopTeams() = default;
    ~ArenaTopTeams() = default;
    ArenaTopTeams(ArenaTopTeams const&) = delete;
    ArenaTopTeams& operator=(ArenaTopTeams const&) = delete;

    // ==============================================================================================
    //  表驱动映射(取代旧核心那两个手写 `switch`; 表定义在 `.cpp` 的匿名命名空间里)
    // ==============================================================================================
    // 菜单栏 action ⇒ `arena_team.type`。找不到返回 0(0 不是合法的 `arena_team.type`)。
    // 旧 `optionToTeamType()` 的等价物, 但**不会**返回未初始化值。
    static uint32 TeamTypeFromAction(uint32 action);

    // `arena_team.type` ⇒ "返回上一级"用的 action。未知 type 兜底为 `ARENA_TOP_ACTION_GOODBYE`
    // (即"关掉对话框") —— 旧 `teamTypeToOption()` 在这里返回的是**未初始化的栈值**, 见缺陷 (1)。
    static uint32 ParentActionFromTeamType(uint32 teamType);

    // ==============================================================================================
    //  查询层(只读核心表; 每个入口当场查, 不缓存 —— 见文件头"线程/状态面")
    // ==============================================================================================
    // 某个 `type` 的前 N 名(旧 `SELECT arenaTeamId, name, rating ... ORDER BY rating DESC LIMIT`)。
    // 返回 false = 该天梯**一支队伍都没有**(旧核心的 `if (!result)` 分支)。
    bool LoadLadder(uint32 teamType, std::vector<ArenaTopLadderRow>& out) const;

    // 单支队伍详情(旧 `SELECT name, rating, seasonWins, seasonGames - seasonWins, ...`)。
    // 返回 false = `arenaTeamId` 查不到(旧核心 `SendNotification("竞技场队未找到...")` 分支)。
    bool LoadTeamDetail(uint32 teamId, ArenaTopTeamDetail& out) const;

    // 队伍成员 + 成员的 `characters` 资料(旧 `LEFT JOIN characters`)。
    // `captainGuid` 只用于 SQL 的 `ORDER BY a.guid = {} DESC`(队长排第一), 值未改。
    // 返回 false = 一个成员都没有(旧核心的"没有发现团队成员…？"分支)。
    bool LoadTeamMembers(uint32 teamId, uint32 captainGuid, std::vector<ArenaTopMember>& out) const;

    // ==============================================================================================
    //  渲染层(把查到的数据拼成 gossip 菜单; 与查询层分开, 便于对着旧代码逐行核对文案)
    // ==============================================================================================
    void BuildLadderMenu(Player& player, Creature& creature, uint32 action) const;
    void BuildTeamDetailMenu(Player& player, Creature& creature, uint32 teamId) const;
};

#define sArenaTopTeams ArenaTopTeams::instance()

#endif // MODZH_PVP_ARENATOPTEAMS_H__
