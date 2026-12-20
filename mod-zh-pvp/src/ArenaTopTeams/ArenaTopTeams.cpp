// ==================================================================================================
// mod-zh-pvp / B7 · 序位 66 `Other(拆分)` —— pvp 部分之 ArenaTopTeams(竞技场天梯榜) 实现层
//
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/Other/JJC.cpp`(354 行, 活行 295)。
//
// 本次重构做的三件事(相对旧那个"一个类包办三件事"的文件):
//   1. **查询与渲染分开**: `LoadXxx()` 只负责"查库 → 填结构体", `BuildXxxMenu()` 只负责
//      "把结构体拼成 gossip 条目"。旧代码把 SQL、字段下标、文案拼接、发包混在同一个
//      `OnGossipSelect` 里, 想核对一条文案要先在两层 `switch` 之间来回跳。
//   2. **两个手写 `switch` 收成一张表**: 旧 `optionToTeamType` / `teamTypeToOption` 是同一份
//      映射的两次实现, 而且**两边 case 集合不一致**(只有 2/3/5, 没有本服真实在用的 1)
//      —— 那正是文件头缺陷 (1) 的成因。现在只有 `kLadders` 一张表, 两个方向都查它。
//   3. **裸数字命名化**: icon 4/7/0 → `GOSSIP_ICON_INTERACT_1` / `_TALK` / `_CHAT`;
//      菜单正文 90085/90086/90087/1 → `ARENA_TOP_TEXT_*`; 天梯上限 10 → `ARENA_TOP_MAX_RESULTS`。
//      **值一概未改**(唯一例外是文件头 (b) 那条 `"Gnome" → "侏儒"` 的文案修正)。
//
// ⚠️ 本文件的所有 SQL 都是**裸 SQL**(`CharacterDatabase.Query("... {}", ...)`)而不是
//    `PreparedStatement` —— 这不是偷懒: 新核心的语句枚举表(`CharacterDatabase.h` 的
//    `CharacterDatabaseStatements`)**在核心源码里**, 本模块不许改核心 ⇒ 加不了新语句 ID。
//    与 mod-zh-instance 序位 47b-3 ArenaDuel 的处置完全一致(那边 `features.txt` 有同样的说明)。
// ==================================================================================================

#include "ArenaTopTeams.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Arena1v1.h"        // ARENA1V1_TEAM_TYPE(序位 65; `arena_team.type` 的 1v1 取值)
#include "Chat.h"            // ChatHandler
#include "Creature.h"        // Creature::GetGUID
#include "DatabaseEnv.h"     // CharacterDatabase
#include "Player.h"
#include "QueryResult.h"     // QueryResult / Field(Field 的完整定义在 QueryResult.h 里, 不在 Field.h)
#include "SharedDefines.h"   // RACE_* / CLASS_*
#include "StringFormat.h"    // Acore::StringFormat

namespace
{
// --------------------------------------------------------------------------------------------------
// 天梯 ⇄ `arena_team.type` 对照表(旧核心两个 switch 的**唯一**替代)
// --------------------------------------------------------------------------------------------------
//   ⚠️ `ARENA_TOP_ACTION_1V1_LADDER` 那一行的 `teamType` 取的是**序位 65 的常量**而不是字面量
//      `1` —— 该值会落进 `arena_team.type` 列(线上已有数据), 两个序位必须共用同一个来源。
constexpr ArenaTopLadder kLadders[] =
{
    { ARENA_TOP_ACTION_2V2_LADDER, 2 },
    { ARENA_TOP_ACTION_3V3_LADDER, 3 },
    { ARENA_TOP_ACTION_1V1_LADDER, ARENA1V1_TEAM_TYPE }
};

// --------------------------------------------------------------------------------------------------
// 旧 `getWinPercent(wins, losses)`: **整数**百分比; `total == 0` 时返回 `"0%"`。
// --------------------------------------------------------------------------------------------------
std::string FormatWinPercent(uint32 wins, uint32 losses)
{
    uint32 const total = wins + losses;
    if (total == 0)
        return "0%";

    return Acore::StringFormat("{}%", (wins * 100) / total);
}

// --------------------------------------------------------------------------------------------------
// 旧 `raceToString(race)` —— 10 个种族逐字照搬(未命中的一律 `"Unknown"`)。
//   ⚠️ 唯一改动: `RACE_GNOME` 旧核心写的是英文 `"Gnome"`, 与本表其余 9 个中文不一致
//      (漏改) ⇒ 已统一为 `"侏儒"`。见文件头"刻意偏离 (b)"。
// --------------------------------------------------------------------------------------------------
std::string RaceToString(uint8 race)
{
    switch (race)
    {
        case RACE_HUMAN:          return "人类";
        case RACE_ORC:            return "兽人";
        case RACE_DWARF:          return "矮人";
        case RACE_NIGHTELF:       return "暗夜精灵";
        case RACE_UNDEAD_PLAYER:  return "亡灵";
        case RACE_TAUREN:         return "牛头人";
        case RACE_GNOME:          return "侏儒";
        case RACE_TROLL:          return "巨魔";
        case RACE_BLOODELF:       return "血精灵";
        case RACE_DRAENEI:        return "德莱尼";
        default:                  return "Unknown";
    }
}

// --------------------------------------------------------------------------------------------------
// 旧 `classToString(Class)` —— 同上, 10 个职业逐字照搬。
// --------------------------------------------------------------------------------------------------
std::string ClassToString(uint8 clazz)
{
    switch (clazz)
    {
        case CLASS_WARRIOR:      return "战士";
        case CLASS_PALADIN:      return "圣骑士";
        case CLASS_HUNTER:       return "猎人";
        case CLASS_ROGUE:        return "盗贼";
        case CLASS_PRIEST:       return "牧师";
        case CLASS_DEATH_KNIGHT: return "死亡骑士";
        case CLASS_SHAMAN:       return "萨满";
        case CLASS_MAGE:         return "法师";
        case CLASS_WARLOCK:      return "术士";
        case CLASS_DRUID:        return "德鲁伊";
        default:                 return "Unknown";
    }
}

// 旧 `player->SEND_GOSSIP_MENU(textId, creature->GetGUID())`(宏展开 = `PlayerTalkClass->SendGossipMenu`)。
void SendMenu(Player& player, Creature& creature, uint32 textId)
{
    SendGossipMenuFor(&player, textId, creature.GetGUID());
}
}  // namespace

// --------------------------------------------------------------------------------------------------
// 表驱动映射
// --------------------------------------------------------------------------------------------------
uint32 ArenaTopTeams::TeamTypeFromAction(uint32 action)
{
    for (ArenaTopLadder const& ladder : kLadders)
    {
        if (ladder.action == action)
            return ladder.teamType;
    }

    // 0 不是合法的 `arena_team.type` ⇒ 调用方据此判"这不是一个天梯菜单项"。
    return 0;
}

uint32 ArenaTopTeams::ParentActionFromTeamType(uint32 teamType)
{
    for (ArenaTopLadder const& ladder : kLadders)
    {
        if (ladder.teamType == teamType)
            return ladder.action;
    }

    // ★ 已修复的旧核心缺陷 (1): 旧 `teamTypeToOption()` 在这里返回**未初始化的局部变量**
    //    (它只列了 case 2/3/5, 没有本服真实在用的 1) ⇒ 详情页每一行的 action 都是栈垃圾,
    //    玩家点下去可能被当成 teamId 去查库。兜底为"返回"(即关掉对话框) —— 语义明确、无副作用。
    return ARENA_TOP_ACTION_GOODBYE;
}

// --------------------------------------------------------------------------------------------------
// gossip 入口
// --------------------------------------------------------------------------------------------------
void ArenaTopTeams::OnGossipHello(Player* player, Creature* creature)
{
    // 与旧 `OnGossipHello` 的五条**逐条对齐**(顺序即客户端的显示顺序, 图标值也未改)。
    // ⚠️ 这里**不判空**: 核心 `ScriptMgr::OnGossipHello` 开头就 `ASSERT(player); ASSERT(creature);`
    //    (`CreatureScript.cpp:26-27`), 转发层也没有二次判空 ⇒ 再判一次只会稀释真正要说的事
    //    (与序位 65 `Arena1v1.h` 的同款结论一致)。下面的 `OnGossipSelect` 同理。
    AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1,
        "|cff00ff00|TInterface\\icons\\spell_chargepositive:26|t|r 竞技场排名?",
        GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_HELP);
    AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1,
        "|cff00ff00|TInterface\\icons\\Achievement_Arena_2v2_7:26|t|r 竞技场2v2",
        GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_2V2_LADDER);
    AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1,
        "|cff00ff00|TInterface\\icons\\Achievement_Arena_3v3_7:26|t|r 竞技场3v3",
        GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_3V3_LADDER);
    AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1,
        "|cff00ff00|TInterface\\icons\\Achievement_Arena_5v5_7:26|t|r 竞技场1v1",
        GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_1V1_LADDER);
    AddGossipItemFor(player, GOSSIP_ICON_INTERACT_1,
        "|cff00ff00|TInterface\\icons\\spell_chargenegative:26|t|r 返回",
        GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_GOODBYE);

    SendMenu(*player, *creature, ARENA_TOP_TEXT_LADDER);
}

void ArenaTopTeams::OnGossipSelect(Player* player, Creature* creature, uint32 action)
{
    // 旧 `player->PlayerTalkClass->ClearMenus()`。
    // ⚠️ 与 `OnGossipHello` 不同, **这条路径上核心不会帮我们清**: `ScriptMgr::OnGossipSelect`
    //    (`CreatureScript.cpp:55`) 只是转发, 没有 `ClearGossipMenuFor`。少了这一句,
    //    点"返回"再点别的会把上一屏的条目**累加**进同一个菜单。
    ClearGossipMenuFor(player);

    switch (action)
    {
        case ARENA_TOP_ACTION_GOODBYE:
            CloseGossipMenuFor(player);
            break;

        case ARENA_TOP_ACTION_HELP:
            ChatHandler(player->GetSession()).PSendSysMessage(
                "|cffff6060[Information]:|r 这个NPC显示服务器的角斗士 (Top 10).简单的点击团队名称和看到团队细节");
            break;

        case ARENA_TOP_ACTION_2V2_LADDER:
        case ARENA_TOP_ACTION_3V3_LADDER:
        case ARENA_TOP_ACTION_1V1_LADDER:
            BuildLadderMenu(*player, *creature, action);
            break;

        default:
            // 旧核心的 `default:` 分支 = 队伍详情页。判据 `action > ARENA_TOP_ACTION_TEAM_LOOKUP`
            // **逐字保留**: 详情页每一行的 action 都等于 `ARENA_TOP_ACTION_TEAM_LOOKUP + teamId`
            // (teamId 从 1 起), 而上面几个菜单项都 ≤ 该阈值 ⇒ 这里天然只接住"队伍行"。
            // 落进 `default` 但没超过阈值的 action(客户端伪造/陈旧包)什么都不做 —— 与旧核心一致。
            if (action > ARENA_TOP_ACTION_TEAM_LOOKUP)
                BuildTeamDetailMenu(*player, *creature, action - ARENA_TOP_ACTION_TEAM_LOOKUP);
            break;
    }
}

// --------------------------------------------------------------------------------------------------
// 查询层
// --------------------------------------------------------------------------------------------------
bool ArenaTopTeams::LoadLadder(uint32 teamType, std::vector<ArenaTopLadderRow>& out) const
{
    // 旧: SELECT arenaTeamId, name, rating FROM arena_team WHERE type = '%u' ORDER BY rating DESC LIMIT %u;
    // ⚠️ 列序 = 位置契约: 下面 `fields[0..2]` 的下标与这条 SELECT 一一对应。
    QueryResult result = CharacterDatabase.Query(
        "SELECT arenaTeamId, name, rating FROM arena_team WHERE type = {} ORDER BY rating DESC LIMIT {}",
        teamType, ARENA_TOP_MAX_RESULTS);

    if (!result)
        return false;

    do
    {
        Field* fields = result->Fetch();

        ArenaTopLadderRow row;
        row.teamId = fields[0].Get<uint32>();
        row.name   = fields[1].Get<std::string>();
        row.rating = fields[2].Get<uint32>();
        out.push_back(std::move(row));
    } while (result->NextRow());

    return true;
}

bool ArenaTopTeams::LoadTeamDetail(uint32 teamId, ArenaTopTeamDetail& out) const
{
    // 旧: SELECT name, rating, seasonWins, seasonGames - seasonWins, weekWins,
    //            weekGames - weekWins, rank, captainGuid, type FROM arena_team WHERE arenaTeamId = '%u'
    // ⚠️ 第 4 / 6 列是**减法表达式**(旧核心按位置取值, 因此这里也必须保持同样的列序)。
    QueryResult result = CharacterDatabase.Query(
        "SELECT name, rating, seasonWins, seasonGames - seasonWins, weekWins, weekGames - weekWins, "
        "rank, captainGuid, type FROM arena_team WHERE arenaTeamId = {}",
        teamId);

    if (!result)
        return false;

    Field* fields = result->Fetch();

    out.name         = fields[0].Get<std::string>();
    out.rating       = fields[1].Get<uint32>();
    out.seasonWins   = fields[2].Get<uint32>();
    out.seasonLosses = fields[3].Get<uint32>();
    out.weekWins     = fields[4].Get<uint32>();
    out.weekLosses   = fields[5].Get<uint32>();
    out.rank         = fields[6].Get<uint32>();
    out.captainGuid  = fields[7].Get<uint32>();
    out.type         = fields[8].Get<uint32>();

    return true;
}

bool ArenaTopTeams::LoadTeamMembers(uint32 teamId, uint32 captainGuid, std::vector<ArenaTopMember>& out) const
{
    // 旧: SELECT a.guid, a.personalRating, a.weekWins, a.weekGames - a.weekWins, a.seasonWins,
    //            a.seasonGames - a.seasonWins, c.name, c.race, c.class, c.level
    //       FROM arena_team_member a LEFT JOIN characters c ON c.guid = a.guid
    //      WHERE arenaTeamId = '%u'
    //      ORDER BY a.guid = '%u' DESC, a.seasonGames DESC, c.name ASC
    //   * `ORDER BY a.guid = {} DESC` 是"把队长排到第一行"的旧手法(布尔表达式排序) —— 逐字保留。
    //   * 旧核心的 `WHERE arenaTeamId` 没写表别名, 这里补上 `a.` —— 结果集相同, 只是消歧义
    //     (`characters` 里没有同名列, 因此旧写法也不会歧义)。
    //   * `LEFT JOIN` 意味着**角色已被删除**的成员行 `c.name/race/class/level` 全为 NULL;
    //     新核心 `Field::Get<std::string>()` 对 NULL 返回空串、`Get<uint32>()` 返回 0
    //     (旧核心 `GetString()/GetUInt32()` 同样如此) ⇒ 不需要额外判空, 也不会崩。
    QueryResult result = CharacterDatabase.Query(
        "SELECT a.guid, a.personalRating, a.weekWins, a.weekGames - a.weekWins, a.seasonWins, "
        "a.seasonGames - a.seasonWins, c.name, c.race, c.class, c.level "
        "FROM arena_team_member a LEFT JOIN characters c ON c.guid = a.guid "
        "WHERE a.arenaTeamId = {} ORDER BY a.guid = {} DESC, a.seasonGames DESC, c.name ASC",
        teamId, captainGuid);

    if (!result)
        return false;

    do
    {
        Field* fields = result->Fetch();

        ArenaTopMember member;
        member.guid           = fields[0].Get<uint32>();
        member.personalRating = fields[1].Get<uint32>();
        member.weekWins       = fields[2].Get<uint32>();
        member.weekLosses     = fields[3].Get<uint32>();
        member.seasonWins     = fields[4].Get<uint32>();
        member.seasonLosses   = fields[5].Get<uint32>();
        member.name           = fields[6].Get<std::string>();
        member.race           = fields[7].Get<uint8>();
        member.clazz          = fields[8].Get<uint8>();
        member.level          = fields[9].Get<uint32>();
        out.push_back(std::move(member));
    } while (result->NextRow());

    return true;
}

// --------------------------------------------------------------------------------------------------
// 渲染层
// --------------------------------------------------------------------------------------------------
void ArenaTopTeams::BuildLadderMenu(Player& player, Creature& creature, uint32 action) const
{
    uint32 const teamType = TeamTypeFromAction(action);
    if (teamType == 0)
        return;   // 不可达: 只有上面那三个 `case` 会调进来。留着是为了让"未知 action"有确定行为。

    std::vector<ArenaTopLadderRow> rows;
    if (!LoadLadder(teamType, rows))
    {
        // 旧 `if (!result)`: 只放一条"返回", 正文用**默认文本 1**(不是 90086)。
        AddGossipItemFor(&player, GOSSIP_ICON_TALK, "返回", GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_GOODBYE);
        SendMenu(player, creature, ARENA_TOP_TEXT_EMPTY_LADDER);
        return;
    }

    AddGossipItemFor(&player, GOSSIP_ICON_CHAT, "顶级竞技场名单 - 角斗士:",
        GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_GOODBYE);

    uint32 rank = 1;
    for (ArenaTopLadderRow const& row : rows)
    {
        // 旧核心用 `stringstream` 拼成 "N. 队名: |cFF1E90FF评级|r 评级!" —— 注意句末那个"评级!"
        // 与前面的数字重复, 是旧文案, **逐字保留**。
        AddGossipItemFor(&player, GOSSIP_ICON_INTERACT_1,
            Acore::StringFormat("{}. {}: |cFF1E90FF{}|r 评级!", rank, row.name, row.rating),
            GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_TEAM_LOOKUP + row.teamId);
        ++rank;
    }

    AddGossipItemFor(&player, GOSSIP_ICON_TALK, "返回", GOSSIP_SENDER_MAIN, ARENA_TOP_ACTION_GOODBYE);
    SendMenu(player, creature, ARENA_TOP_TEXT_LADDER_LIST);
}

void ArenaTopTeams::BuildTeamDetailMenu(Player& player, Creature& creature, uint32 teamId) const
{
    ArenaTopTeamDetail team;
    if (!LoadTeamDetail(teamId, team))
    {
        // 旧核心: `SendNotification("竞技场队未找到...")` + 关菜单 + return。
        // ⚠️ 显式 `std::string_view` 的理由见文件头"刻意偏离 (a)"。
        ChatHandler(player.GetSession()).SendNotification(std::string_view("竞技场队未找到..."));
        CloseGossipMenuFor(&player);
        return;
    }

    // 详情页每一行的 action 都填"上一级天梯" ⇒ 点任意一行都回到那个列表(旧核心的导航手法)。
    uint32 const parentAction = ParentActionFromTeamType(team.type);

    // 四条"信息行"(旧核心的 `ADD_GOSSIP_ITEM` 图标: 队名 7, 其余 4) —— 文案逐字保留。
    AddGossipItemFor(&player, GOSSIP_ICON_TALK,
        Acore::StringFormat("战队名字: |cFF1E90FF{}|r", team.name),
        GOSSIP_SENDER_MAIN, parentAction);
    AddGossipItemFor(&player, GOSSIP_ICON_INTERACT_1,
        Acore::StringFormat("等级: |cFF1E90FF{}|r (排名: |cFF1E90FF{}|r, Type: |cFF1E90FF{}v{}|r)",
            team.rating, team.rank, team.type, team.type),
        GOSSIP_SENDER_MAIN, parentAction);
    AddGossipItemFor(&player, GOSSIP_ICON_INTERACT_1,
        Acore::StringFormat("本周: |cFF1E90FF{}-{}|r ({}win)",
            team.weekWins, team.weekLosses, FormatWinPercent(team.weekWins, team.weekLosses)),
        GOSSIP_SENDER_MAIN, parentAction);
    AddGossipItemFor(&player, GOSSIP_ICON_INTERACT_1,
        Acore::StringFormat("全赛季: |cFF1E90FF{}-{}|r ({} win)",
            team.seasonWins, team.seasonLosses, FormatWinPercent(team.seasonWins, team.seasonLosses)),
        GOSSIP_SENDER_MAIN, parentAction);

    std::vector<ArenaTopMember> members;
    if (!LoadTeamMembers(teamId, team.captainGuid, members))
    {
        AddGossipItemFor(&player, GOSSIP_ICON_TALK, "没有发现团队成员…？",
            GOSSIP_SENDER_MAIN, parentAction);
    }
    else
    {
        // 等价简化 (c): 旧核心的表头是 `((memberCount == 1) ? " 成员" : " 成员")` —— 两个分支
        // 完全相同, 已收成单串; 渲染结果逐字不变(含前缀那 6 个空格)。
        AddGossipItemFor(&player, GOSSIP_ICON_CHAT,
            Acore::StringFormat("      --- {} 团队 成员 发现 ---", uint32(members.size())),
            GOSSIP_SENDER_MAIN, parentAction);

        uint32 position = 1;
        for (ArenaTopMember const& member : members)
        {
            // 旧核心把三行拼在同一个 `stringstream` 里(每行前 `buf.str("")` 清空) ⇒ 这里用
            // "先拼名字行, 再各发一行"的等价写法, 避免复用可变缓冲。
            std::string line = Acore::StringFormat("{}. ", position);
            if (member.guid == team.captainGuid)
                line += "队 队长 ";   // 旧核心原文即 `"队 队长 "`(中间多一个空格, 未改)
            line += Acore::StringFormat("{} {}, |cFF1E90FF{}|r 个人等级!",
                RaceToString(member.race), ClassToString(member.clazz), member.personalRating);
            AddGossipItemFor(&player, GOSSIP_ICON_INTERACT_1, line, GOSSIP_SENDER_MAIN, parentAction);

            AddGossipItemFor(&player, GOSSIP_ICON_INTERACT_1,
                Acore::StringFormat("胜利: |cFF1E90FF{}-{}|r ({} 胜利), |cFF1E90FF{}|r played!",
                    member.weekWins, member.weekLosses,
                    FormatWinPercent(member.weekWins, member.weekLosses),
                    member.weekWins + member.weekLosses),
                GOSSIP_SENDER_MAIN, parentAction);
            AddGossipItemFor(&player, GOSSIP_ICON_INTERACT_1,
                Acore::StringFormat("赛季: |cFF1E90FF{}-{}|r ({} 胜利), |cFF1E90FF{}|r played!",
                    member.seasonWins, member.seasonLosses,
                    FormatWinPercent(member.seasonWins, member.seasonLosses),
                    member.seasonWins + member.seasonLosses),
                GOSSIP_SENDER_MAIN, parentAction);

            ++position;
        }
    }

    SendMenu(player, creature, ARENA_TOP_TEXT_TEAM_DETAIL);
}
