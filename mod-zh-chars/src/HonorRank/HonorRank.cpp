#include "HonorRank.h"

#include <sstream>
#include <string>
#include <utility>

#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "GCAddon.h"
// ⚠️ 下一行是本仓**唯一一处"领域模块之间互相 #include"**(惯例是零 #include, 接缝一律走
//    mod-zh-base)。它给 mod-zh-chars 引入了一条**编译期依赖**: 本文件与 VIP.cpp 能不能编,
//    取决于 `mod-zh-items` 是否出现在构建树里。三种情况会让这里报
//    `C1083 无法打开包括文件: "ItemMod.h"`(而**不是**报 sItemMod 未定义, 别顺着 sItemMod 查):
//      ① `modules/mod-zh-items/` 不在(部署漏包 / 被手工删掉);
//      ② 它被配成 disabled(`-DMODULE_MOD-ZH-ITEMS=disabled` ⇒ 不进 `modules` 目标的 include 路径);
//      ③ 它是在上一次 CMake 配置**之后**才放进去的 —— `modules/CMakeLists.txt` 用 `file(GLOB)`
//         扫模块目录, 不重跑配置就看不见(改完记得重新 Generate 一次, 不是只 Build)。
//    排查顺序: 先 `ls modules/` 看有没有 mod-zh-items, 再看重跑 CMake 后的 "Modules configuration"
//    打印里有没有 `+- worldserver / +- mod-zh-items`。
//    根治办法(尚未做): 把倍率注入口搬到 mod-zh-base 的 CommonFunc 接缝, 两侧就都不认识对方了。
//    详见 features.txt 序位 39「四、跨模块改动」第 3 条。
#include "ItemMod.h"
#include "Log.h"
#include "MainFunc.h"
#include "MyString.h"
#include "Object.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "Switch.h"
#include "WorldSession.h"

// ==================================================================================================
// 军衔头衔 id 的取值规则(旧核心通篇的隐含约定, 这里集中说一次)
//
//   联盟 = 1..14,  部落 = 15..28 —— 直接就是 `CharTitles.dbc` 的 bit_index,
//   所以 `sCharTitlesStore.LookupEntry(id)` 拿到的就是对应阵营的那个头衔。
//   `GetHRRank()` 把 15..28 折算回 1..14(供需求模板的 `meetHRRank` 比较),
//   `GetHRTiteId()` 保留原值(供 `GC_S_CHAR` 下发与 `__军衔` 表主键 `军衔ID` 比对)。
// ==================================================================================================

// ==================================================================================================
// 数据加载(旧 DataLoader.cpp:216)
// ==================================================================================================
void HonorRank::Load()
{
    std::vector<HRUpTemplate> vec;

    // 旧核心双分支: 中文 `__军衔` / 英文 `_hr`。线上跑 CONFIG_ZHCN_DB = true
    // ⇒ 中文分支是线上真实表名(CONVENTIONS.md §4.0), 沿用、**零迁移**。
    // ⚠️ 列序必须与下面逐字一致 —— 旧 `Load()` 是 `fields[0..8]` 按位置取, 列一动就整体串位。
    if (QueryResult result = WorldDatabase.Query(
            "SELECT `军衔ID`,`升级需求模板ID`,`升级后奖励模板ID`,`掉落倍率`,"
            "`物品升级模式0增加成功百分比`,`物品升级模式1增加成功百分比`,`物品强化增加成功百分比`,"
            "`符印强化增加成功百分比`,`移除宝石增加成功百分比` FROM `__军衔`"))
    {
        do
        {
            Field* fields = result->Fetch();

            HRUpTemplate temp;
            temp.title           = fields[0].Get<uint32>();
            temp.reqId           = fields[1].Get<uint32>();
            temp.rewId           = fields[2].Get<uint32>();
            // ★ 旧核心第 4 列是 `fields[3].GetFloat()` 赋给 **uint32** 成员(小数被截断)。
            //   照抄该读法(用 Get<float> 再强转), 不"顺手"改成 Get<uint32> ——
            //   线上若真配了 1.5 这类值, 两种读法在负数/越界时的表现并不相同。
            temp.lootRate        = uint32(fields[3].Get<float>());
            temp.exchangeRate_0  = fields[4].Get<uint32>();
            temp.exchangeRate_1  = fields[5].Get<uint32>();
            temp.strengthenRate  = fields[6].Get<uint32>();
            temp.sigilRate       = fields[7].Get<uint32>();
            temp.removeGemRate   = fields[8].Get<uint32>();

            vec.push_back(temp);
        } while (result->NextRow());
    }

    uint32 count = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        _upVec = std::move(vec);
        count  = uint32(_upVec.size());
    }

    LOG_INFO("server.loading", ">> 已装载军衔配置: {} 条。", count);
}

// ==================================================================================================
// 军衔等级 / 头衔 id(旧 HonorRank.cpp:38 / :57)
// ==================================================================================================
uint32 HonorRank::GetHRRank(Player* player)
{
    // 旧核心逐字(14 级往下找, 命中即返回)。联盟 1..14 / 部落 15..28 折算回 1..14。
    if (player->HasTitle(14) || player->HasTitle(28)) return 14;
    if (player->HasTitle(13) || player->HasTitle(27)) return 13;
    if (player->HasTitle(12) || player->HasTitle(26)) return 12;
    if (player->HasTitle(11) || player->HasTitle(25)) return 11;
    if (player->HasTitle(10) || player->HasTitle(24)) return 10;
    if (player->HasTitle(9) || player->HasTitle(23))  return 9;
    if (player->HasTitle(8) || player->HasTitle(22))  return 8;
    if (player->HasTitle(7) || player->HasTitle(21))  return 7;
    if (player->HasTitle(6) || player->HasTitle(20))  return 6;
    if (player->HasTitle(5) || player->HasTitle(19))  return 5;
    if (player->HasTitle(4) || player->HasTitle(18))  return 4;
    if (player->HasTitle(3) || player->HasTitle(17))  return 3;
    if (player->HasTitle(2) || player->HasTitle(16))  return 2;
    if (player->HasTitle(1) || player->HasTitle(15))  return 1;

    return 0;
}

uint32 HonorRank::GetHRTiteId(Player* player)
{
    // 保留阵营偏移(联盟 1..14 / 部落 15..28), **不折算**。
    if (player->GetTeamId() == TEAM_ALLIANCE)
    {
        for (uint32 i = 14; i >= 1; --i)
            if (player->HasTitle(i))
                return i;

        return 0;
    }

    for (uint32 i = 28; i >= 15; --i)
        if (player->HasTitle(i))
            return i;

    return 0;
}

// ==================================================================================================
// 当前军阶的展示串(旧 HonorRank.cpp:137)
//
// ★ 已合并的重复代码(缺陷 (b)): 旧 `AddCurrHRMenu` 把这段 28 分支的 if/else **抄了两遍**
//   (与 `GetCurrHR` 一字不差)。本模块只保留这一份, `AddCurrHRMenu` 直接调它。
//   文案(含图标路径)逐字未改。
// ==================================================================================================
std::string HonorRank::GetCurrHR(Player* player)
{
    std::string hrName;

    if (player->GetTeamId() == TEAM_ALLIANCE)
    {
        if (player->HasTitle(14))      hrName = "|TInterface/ICONS/Achievement_PVP_O_14:30:30:0:0|t当前的军阶【大元帅】";
        else if (player->HasTitle(13)) hrName = "|TInterface/ICONS/Achievement_PVP_O_13:30:30:0:0|t当前的军阶【元帅】";
        else if (player->HasTitle(12)) hrName = "|TInterface/ICONS/Achievement_PVP_O_12:30:30:0:0|t当前的军阶【统帅】";
        else if (player->HasTitle(11)) hrName = "|TInterface/ICONS/Achievement_PVP_O_11:30:30:0:0|t当前的军阶【司令】";
        else if (player->HasTitle(10)) hrName = "|TInterface/ICONS/Achievement_PVP_O_10:30:30:0:0|t当前的军阶【少校】";
        else if (player->HasTitle(9))  hrName = "|TInterface/ICONS/Achievement_PVP_O_09:30:30:0:0|t当前的军阶【护卫骑士】";
        else if (player->HasTitle(8))  hrName = "|TInterface/ICONS/Achievement_PVP_O_08:30:30:0:0|t当前的军阶【骑士队长】";
        else if (player->HasTitle(7))  hrName = "|TInterface/ICONS/Achievement_PVP_O_07:30:30:0:0|t当前的军阶【骑士中尉】";
        else if (player->HasTitle(6))  hrName = "|TInterface/ICONS/Achievement_PVP_O_06:30:30:0:0|t当前的军阶【骑士】";
        else if (player->HasTitle(5))  hrName = "|TInterface/ICONS/Achievement_PVP_O_05:30:30:0:0|t当前的军阶【士官长】";
        else if (player->HasTitle(4))  hrName = "|TInterface/ICONS/Achievement_PVP_O_04:30:30:0:0|t当前的军阶【军士长】";
        else if (player->HasTitle(3))  hrName = "|TInterface/ICONS/Achievement_PVP_O_03:30:30:0:0|t当前的军阶【中士】";
        else if (player->HasTitle(2))  hrName = "|TInterface/ICONS/Achievement_PVP_O_02:30:30:0:0|t当前的军阶【下士】";
        else if (player->HasTitle(1))  hrName = "|TInterface/ICONS/Achievement_PVP_O_01:30:30:0:0|t当前的军阶【列兵】";
    }
    else
    {
        if (player->HasTitle(28))      hrName = "|TInterface/ICONS/Achievement_PVP_P_14:30:30:0:0|t当前的军阶【高阶督军】";
        else if (player->HasTitle(27)) hrName = "|TInterface/ICONS/Achievement_PVP_P_13:30:30:0:0|t当前的军阶【督军】";
        else if (player->HasTitle(26)) hrName = "|TInterface/ICONS/Achievement_PVP_P_12:30:30:0:0|t当前的军阶【将军】";
        else if (player->HasTitle(25)) hrName = "|TInterface/ICONS/Achievement_PVP_P_11:30:30:0:0|t当前的军阶【中将】";
        else if (player->HasTitle(24)) hrName = "|TInterface/ICONS/Achievement_PVP_P_10:30:30:0:0|t当前的军阶【勇士】";
        else if (player->HasTitle(23)) hrName = "|TInterface/ICONS/Achievement_PVP_P_09:30:30:0:0|t当前的军阶【百夫长】";
        else if (player->HasTitle(22)) hrName = "|TInterface/ICONS/Achievement_PVP_P_08:30:30:0:0|t当前的军阶【军团士兵】";
        else if (player->HasTitle(21)) hrName = "|TInterface/ICONS/Achievement_PVP_P_07:30:30:0:0|t当前的军阶【血卫士】";
        else if (player->HasTitle(20)) hrName = "|TInterface/ICONS/Achievement_PVP_P_06:30:30:0:0|t当前的军阶【石头守卫】";
        else if (player->HasTitle(19)) hrName = "|TInterface/ICONS/Achievement_PVP_P_05:30:30:0:0|t当前的军阶【一等军士长】";
        else if (player->HasTitle(18)) hrName = "|TInterface/ICONS/Achievement_PVP_P_04:30:30:0:0|t当前的军阶【高阶军士】";
        else if (player->HasTitle(17)) hrName = "|TInterface/ICONS/Achievement_PVP_P_03:30:30:0:0|t当前的军阶【中士】";
        else if (player->HasTitle(16)) hrName = "|TInterface/ICONS/Achievement_PVP_P_02:30:30:0:0|t当前的军阶【步兵】";
        else if (player->HasTitle(15)) hrName = "|TInterface/ICONS/Achievement_PVP_P_01:30:30:0:0|t当前的军阶【斥候】";
    }

    return hrName;
}

void HonorRank::AddCurrHRMenu(Player* player)
{
    // 旧核心: 只有"已有 1 级军衔"(联盟 HasTitle(1) / 部落 HasTitle(15))的玩家才显示这一条。
    // 没有军衔的玩家 `GetCurrHR` 返回空串, 旧代码正是靠这个守卫避免加一条空菜单项。
    std::string const hrName = GetCurrHR(player);

    if (player->HasTitle(1) || player->HasTitle(15))
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, hrName, SENDER_HR_MENU, 0);
}

// 旧 HonorRank.cpp:194 的自由函数 `GetGossipText(uint32 title)`(升级后的军阶文案)。
// 外部无调用点 ⇒ 收成本文件内的 static。
static std::string GetGossipText(uint32 title)
{
    switch (title)
    {
        case 1:  return "|TInterface/ICONS/Achievement_PVP_O_01:30:30:0:0|t升级后军阶【列兵】";
        case 2:  return "|TInterface/ICONS/Achievement_PVP_O_02:30:30:0:0|t升级后军阶【下士】";
        case 3:  return "|TInterface/ICONS/Achievement_PVP_O_03:30:30:0:0|t升级后军阶【中士】";
        case 4:  return "|TInterface/ICONS/Achievement_PVP_O_04:30:30:0:0|t升级后军阶【军士长】";
        case 5:  return "|TInterface/ICONS/Achievement_PVP_O_05:30:30:0:0|t升级后军阶【士官长】";
        case 6:  return "|TInterface/ICONS/Achievement_PVP_O_06:30:30:0:0|t升级后军阶【骑士】";
        case 7:  return "|TInterface/ICONS/Achievement_PVP_O_07:30:30:0:0|t升级后军阶【骑士中尉】";
        case 8:  return "|TInterface/ICONS/Achievement_PVP_O_08:30:30:0:0|t升级后军阶【骑士队长】";
        case 9:  return "|TInterface/ICONS/Achievement_PVP_O_09:30:30:0:0|t升级后军阶【护卫骑士】";
        case 10: return "|TInterface/ICONS/Achievement_PVP_O_10:30:30:0:0|t升级后军阶【少校】";
        case 11: return "|TInterface/ICONS/Achievement_PVP_O_11:30:30:0:0|t升级后军阶【司令】";
        case 12: return "|TInterface/ICONS/Achievement_PVP_O_12:30:30:0:0|t升级后军阶【统帅】";
        case 13: return "|TInterface/ICONS/Achievement_PVP_O_13:30:30:0:0|t升级后军阶【元帅】";
        case 14: return "|TInterface/ICONS/Achievement_PVP_O_14:30:30:0:0|t升级后军阶【大元帅】";
        case 15: return "|TInterface/ICONS/Achievement_PVP_P_01:30:30:0:0|t升级后军阶【斥候】";
        case 16: return "|TInterface/ICONS/Achievement_PVP_P_02:30:30:0:0|t升级后军阶【步兵】";
        case 17: return "|TInterface/ICONS/Achievement_PVP_P_03:30:30:0:0|t升级后军阶【中士】";
        case 18: return "|TInterface/ICONS/Achievement_PVP_P_04:30:30:0:0|t升级后军阶【高阶军士】";
        case 19: return "|TInterface/ICONS/Achievement_PVP_P_05:30:30:0:0|t升级后军阶【一等军士长】";
        case 20: return "|TInterface/ICONS/Achievement_PVP_P_06:30:30:0:0|t升级后军阶【石头守卫】";
        case 21: return "|TInterface/ICONS/Achievement_PVP_P_07:30:30:0:0|t升级后军阶【血卫士】";
        case 22: return "|TInterface/ICONS/Achievement_PVP_P_08:30:30:0:0|t升级后军阶【军团士兵】";
        case 23: return "|TInterface/ICONS/Achievement_PVP_P_09:30:30:0:0|t升级后军阶【百夫长】";
        case 24: return "|TInterface/ICONS/Achievement_PVP_P_10:30:30:0:0|t升级后军阶【勇士】";
        case 25: return "|TInterface/ICONS/Achievement_PVP_P_11:30:30:0:0|t升级后军阶【中将】";
        case 26: return "|TInterface/ICONS/Achievement_PVP_P_12:30:30:0:0|t升级后军阶【将军】";
        case 27: return "|TInterface/ICONS/Achievement_PVP_P_13:30:30:0:0|t升级后军阶【督军】";
        case 28: return "|TInterface/ICONS/Achievement_PVP_P_14:30:30:0:0|t升级后军阶【高阶督军】";
        default: return "";
    }
}

// ==================================================================================================
// 军衔升级菜单(旧 HonorRank.cpp:259)
// ==================================================================================================
void HonorRank::AddNextHRMenu(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    // 第 1 条: 当前军阶(只读, 点了没有动作 —— 旧 sender 是 SENDER_HR_MENU, 回执只是重建菜单)。
    AddCurrHRMenu(player);

    // 第 2 条: 下一级军阶。旧核心的找法是"沿本阵营的阶梯找第一个**还缺**的头衔"。
    uint32 title = 0;

    if (player->GetTeamId() == TEAM_ALLIANCE)
    {
        for (uint32 i = 1; i <= 14; ++i)
        {
            if (!player->HasTitle(i))
            {
                title = i;
                break;
            }
        }
    }
    else
    {
        for (uint32 i = 15; i <= 28; ++i)
        {
            if (!player->HasTitle(i))
            {
                title = i;
                break;
            }
        }
    }

    // 旧核心: `if (title != 0 && !GetGossipText(title).empty())`。
    // 满级(14 级全有)时 title 保持 0 ⇒ 只显示"当前军阶"一条。
    if (title != 0)
    {
        std::string const text = GetGossipText(title);

        if (!text.empty())
        {
            // 旧: ADD_GOSSIP_ITEM_EXTENDED(图标, 文本, sender, action, 确认框文本, 确认框金币, 是否输入框)
            //   —— 这里 chance 没传(默认 100) ⇒ 需求文案里不会出现"成功几率"。
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, text, SENDER_HR_UP, title,
                             sReq->Notice(player, GetReqId(title), text, ""),
                             sReq->Golds(GetReqId(title)), false);
        }
    }

    // 旧: `obj->ToCreature() ? SEND_GOSSIP_MENU(obj->GetEntry(), guid) : SEND_GOSSIP_MENU(DEFAULT_GOSSIP_MESSAGE, guid)`
    uint32 npcTextId = DEFAULT_GOSSIP_MESSAGE;

    if (obj->IsCreature())
        npcTextId = obj->GetEntry();

    SendGossipMenuFor(player, npcTextId, obj->GetGUID());
}

// ==================================================================================================
// 军衔名(纯文本, 旧 HonorRank.cpp:309 / :349)
// ==================================================================================================
std::string HonorRank::GetHRTitle(Player* player)
{
    if (player->GetTeamId() == TEAM_ALLIANCE)
    {
        if (player->HasTitle(14)) return "大元帅";
        if (player->HasTitle(13)) return "元帅";
        if (player->HasTitle(12)) return "统帅";
        if (player->HasTitle(11)) return "司令";
        if (player->HasTitle(10)) return "少校";
        if (player->HasTitle(9))  return "护卫骑士";
        if (player->HasTitle(8))  return "骑士队长";
        if (player->HasTitle(7))  return "骑士中尉";
        if (player->HasTitle(6))  return "骑士";
        if (player->HasTitle(5))  return "士官长";
        if (player->HasTitle(4))  return "军士长";
        if (player->HasTitle(3))  return "中士";
        if (player->HasTitle(2))  return "下士";

        return "列兵";
    }

    if (player->HasTitle(28)) return "高阶督军";
    if (player->HasTitle(27)) return "督军";
    if (player->HasTitle(26)) return "将军";
    if (player->HasTitle(25)) return "中将";
    if (player->HasTitle(24)) return "勇士";
    if (player->HasTitle(23)) return "百夫长";
    if (player->HasTitle(22)) return "军团士兵";
    if (player->HasTitle(21)) return "血卫士";
    if (player->HasTitle(20)) return "石头守卫";
    if (player->HasTitle(19)) return "一等军士长";
    if (player->HasTitle(18)) return "高阶军士";
    if (player->HasTitle(17)) return "中士";
    if (player->HasTitle(16)) return "步兵";

    return "斥候";
}

std::string HonorRank::GetHRTitle(Player* player, uint32 rank)
{
    // 旧核心是 `player->GetTeamId() == TEAM_ALLIANCE ? hr = "X" : hr = "Y";`
    // (三元式两边都是赋值表达式), 展开成 if/else 语义相同。
    bool const alliance = (player->GetTeamId() == TEAM_ALLIANCE);

    switch (rank)
    {
        case 14: return alliance ? "大元帅"     : "高阶督军";
        case 13: return alliance ? "元帅"       : "督军";
        case 12: return alliance ? "统帅"       : "将军";
        case 11: return alliance ? "司令"       : "中将";
        case 10: return alliance ? "少校"       : "勇士";
        case 9:  return alliance ? "护卫骑士"   : "百夫长";
        case 8:  return alliance ? "骑士队长"   : "军团士兵";
        case 7:  return alliance ? "骑士中尉"   : "血卫士";
        case 6:  return alliance ? "骑士"       : "石头守卫";
        case 5:  return alliance ? "士官长"     : "一等军士长";
        case 4:  return alliance ? "军士长"     : "高阶军士";
        case 3:  return alliance ? "中士"       : "中士";
        case 2:  return alliance ? "下士"       : "步兵";
        case 1:  return alliance ? "列兵"       : "斥候";
        default: return "";
    }
}

// ==================================================================================================
// 需求 / 奖励模板 id(旧 HonorRank.cpp:177 / :186)
// ==================================================================================================
uint32 HonorRank::GetReqId(uint32 title)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (HRUpTemplate const& up : _upVec)
        if (title == up.title)
            return up.reqId;

    return 0;
}

uint32 HonorRank::GetRewId(uint32 title)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (HRUpTemplate const& up : _upVec)
        if (title == up.title)
            return up.rewId;

    return 0;
}

// ==================================================================================================
// 各项加成率(旧 HonorRank.cpp:427)
// ==================================================================================================
uint32 HonorRank::GetRate(Player* player, HRRateTypes type)
{
    // 旧核心在循环里每次都重算 `GetHRTiteId(player)`; 结果与循环无关 ⇒ 提到循环外。
    uint32 const titleId = GetHRTiteId(player);

    std::lock_guard<std::mutex> guard(_mutex);

    for (HRUpTemplate const& up : _upVec)
    {
        if (titleId != up.title)
            continue;

        switch (type)
        {
            case HR_RATE_LOOT:              return up.lootRate;
            case HR_RATE_ITEM_EXCHANGE_0:   return up.exchangeRate_0;
            case HR_RATE_ITEM_EXCHANGE_1:   return up.exchangeRate_1;
            case HR_RATE_ITEM_STRENGTHEN:   return up.strengthenRate;
            case HR_RATE_SIGIL:             return up.sigilRate;
            case HR_RATE_GEM_REMOVE:        return up.removeGemRate;
            default:                        return 0;   // 旧核心 `return 0.0f;`
        }
    }

    return 0;   // 旧核心 `return 0.0f;`(该角色的军衔没配进 `__军衔` 表)
}

float HonorRank::GetLootRate(Player* player)
{
    // 旧 CommonFunc::SetLootRate: `hrRate = GetRate(player, HR_RATE_LOOT); if (hrRate == 0) hrRate = 1.0f;`
    // (HRUpVec 为空时 hrRate 也保持 1.0 ⇒ 两种情形合并成这里的一个兜底)。
    float const rate = float(GetRate(player, HR_RATE_LOOT));

    return (rate > 0.0f) ? rate : 1.0f;
}

std::vector<HRUpTemplate> HonorRank::GetUpVec() const
{
    std::lock_guard<std::mutex> guard(_mutex);
    return _upVec;
}

// ==================================================================================================
// 升级军衔(旧 HonorRank.cpp:401)
// ==================================================================================================
void HonorRank::SetHRTitle(Player* player, uint32 title)
{
    if (!player)
        return;

    CharTitlesEntry const* titleInfo = sCharTitlesStore.LookupEntry(title);

    if (!titleInfo)
        return;

    if (!sReq->Check(player, GetReqId(title)))
        return;

    sReq->Des(player, GetReqId(title));
    sRew->Rew(player, GetRewId(title));

    player->SetTitle(titleInfo);

    // 账号绑定开关打开时, 把新军衔同步到账号(旧 CommonFunc::updateHRTitle)。
    if (sSwitch->GetOnOff(ST_HR_ACCOUNT_BIND))
        UpdateAccountTitle(player);

    // 旧核心: 升级成功给玩家套一个 61456 的光环(视觉特效)。
    player->CastSpell(player, 61456, true, nullptr, nullptr, player->GetGUID());

    // 旧核心最后一行是 `sCF->SetLootRate(player)` —— 新核心该函数是空实现
    // (base 的倍率改为 `GetLootRate()` 即时汇总), 故这里不调用; 军衔一变, 下一次
    // 取掉率自然就是新值(见文件头 [已知差异 A])。

    std::string const text = sString->Format(sString->GetText(CORE_STR_TYPES(STR_HONORRANK_UP)),
                                             sCF->GetNameLink(player).c_str(), GetHRTitle(player).c_str());

    // 旧核心 `sWorld->SendScreenMessage(text)` —— 全服屏幕中央提示。
    sCF->SendMsGToAll(text);
}

// ==================================================================================================
// 账号级军衔等级(旧 `account.hrLevel` -> 登录库自管表 `_军衔_账号`)
// ==================================================================================================
uint32 HonorRank::GetAccountHrTitleLevel(Player* player)
{
    // 旧: `SELECT hrLevel FROM account WHERE id = '%u'`; 查不到行时返回 0(等价于"没有军衔")。
    if (QueryResult result = LoginDatabase.Query("SELECT `军衔等级` FROM `_军衔_账号` WHERE `账号ID` = {}",
                                                 player->GetSession()->GetAccountId()))
        return result->Fetch()[0].Get<uint32>();

    return 0;
}

void HonorRank::SetAccountHrTitleLevel(Player* player, uint32 level)
{
    // 旧: `UPDATE account SET hrLevel = '%u' WHERE id = '%u'`。
    // 自管表主键 = 账号ID ⇒ 用 REPLACE INTO 一步 upsert(与序位 38 `_斗气` 同款写法)。
    LoginDatabase.Execute("REPLACE INTO `_军衔_账号` (`账号ID`, `军衔等级`) VALUES ({}, {})",
                          player->GetSession()->GetAccountId(), level);
}

void HonorRank::UpdateAccountTitle(Player* player)
{
    // 旧 CommonFunc::updateHRTitle 的函数体, 逻辑未改:
    //   - 玩家等级 < 账号等级 ⇒ 把缺的头衔**补发**给本角色(换号登录的角色也能拿到军衔);
    //   - 玩家等级 > 账号等级 ⇒ 把新等级**回写**到账号(供该账号的其它角色登录时补发)。
    uint32 const playerLv  = sCF->getPlayerHrTitleLevel(player);
    uint32 const accountLv = GetAccountHrTitleLevel(player);

    if (playerLv == accountLv)
        return;

    if (playerLv < accountLv)
    {
        for (uint32 i = playerLv + 1; i < accountLv + 1; ++i)
        {
            // 联盟 1..14 / 部落 15..28 —— 旧核心用 `player->realTeam`(旧核心自定义字段),
            // 新核心用 `GetTeamId()`。
            CharTitlesEntry const* titleInfo =
                sCharTitlesStore.LookupEntry(player->GetTeamId() == TEAM_ALLIANCE ? i : i + 14);

            // ★ 旧核心这里是 `return`(不是 `continue`)。1..14 / 15..28 在 DBC 里都存在
            //   ⇒ 该分支**不可达**; 本模块原样保留, 不修不可达的分支(见文件头 [已知差异 C])。
            if (!titleInfo)
                return;

            player->SetTitle(titleInfo);
        }
    }
    else
    {
        SetAccountHrTitleLevel(player, playerLv);
    }
}

void HonorRank::OnLogin(Player* player)
{
    if (!player)
        return;

    // 旧 OnLogin.cpp:20-21。
    if (sSwitch->GetOnOff(ST_HR_ACCOUNT_BIND))
        UpdateAccountTitle(player);

    // 旧 OnLogin.cpp:24 `sCF->SetLootRate(player)` —— 新核心是空实现, 不调用
    // (倍率由 `RegisterToCommonFunc()` 常驻提供, 见文件头 [已知差异 A])。
}

// ==================================================================================================
// 注册到 framework / 其它模块
// ==================================================================================================
void HonorRank::RegisterToGCAddon()
{
    // 旧 GCAddon.cpp:935-945 `SendHRData()` —— 登录与 `GC_C_RELOAD` 时逐行下发 `GC_S_HR`。
    // ⚠️ 旧 `GC_S_CHAR`(SendCharData)里还带一个 `sHR->GetHRTiteId(player)` 字段,
    //    但按 features.txt 的分工, **整个 `GC_S_CHAR` 数据段由序位 41 VIP 统一注册**
    //    ⇒ 本序位只暴露 `GetHRTiteId()` 供它取用, 不自己注册 `GC_S_CHAR`。
    //    ✅ 2026-09-18: 序位 41 已落地, 第 2 段即取这里的 `GetHRTiteId()`。
    sGCAddon->RegisterDataSender("HR", [](Player* player)
    {
        for (HRUpTemplate const& up : sHR->GetUpVec())
        {
            std::ostringstream oss;
            oss << up.title << " ";
            oss << up.reqId << " ";
            oss << up.rewId;

            sGCAddon->SendPacketTo(player, "GC_S_HR", oss.str());
        }
    });
}

void HonorRank::RegisterToMainFunc()
{
    // 旧 MainFunc.cpp:513 `case MF_UPGRADE_HR: sHR->AddNextHRMenu(pl, obj);`
    // (第 7 步分发: framework 已先 ClearMenu(pl) 并展示过 curMenu, 这里**不**再清菜单。)
    sMF->RegisterHandler(MF_UPGRADE_HR, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sHR->AddNextHRMenu(pl, obj);
    }, "军衔");

    // 旧 MainFunc.cpp:313 `case SENDER_HR_MENU: sHR->AddNextHRMenu(pl, obj); return;`
    // ⚠️ 旧 `DoAction` 开头就 `ClearMenu(pl)`; 新架构把"已注册的 sender"提到最前面分发,
    //    **还没清菜单** ⇒ 这里补一次 ClearMenu, 否则旧菜单项会残留在面板上。
    sMF->RegisterSender(SENDER_HR_MENU, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sMF->ClearMenu(pl);
        sHR->AddNextHRMenu(pl, obj);
    }, "军衔");

    // 旧 MainFunc.cpp:316-319 `case SENDER_HR_UP: sHR->SetHRTitle(pl, action); CloseMenu(pl); return;`
    sMF->RegisterSender(SENDER_HR_UP, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 action)
    {
        sMF->ClearMenu(pl);
        sHR->SetHRTitle(pl, action);
        sMF->CloseMenu(pl);
    }, "军衔");
}

void HonorRank::RegisterToRequirement()
{
    // 旧 Requirement.cpp:452 `uint32 hrRank = sHR->GetHRRank(player);`(需求模板的 meetHRRank 校验)
    sReq->RegisterHrLevelReader([](Player* player) -> int32
    {
        return int32(sHR->GetHRRank(player));
    });

    // 旧 Requirement.cpp:323-329 需求文案里的 "军衔 +N%"。
    // ⚠️ [已知差异 B]: framework 的 `Req::Notice()` 把 `hrRateType` 形参丢弃了 ⇒ 只能提供
    //    **一个**不区分类型的加成率。旧核心实际用到 hrRateType 的展示点共 4 处
    //    (ItemMod.cpp:737 / :760 物品升级模式0, :762 模式1, :1337 移除宝石),
    //    其中"物品升级模式0"出现 2 次、是最主要的展示路径 ⇒ 取 `HR_RATE_ITEM_EXCHANGE_0`。
    //    真正的**计算**路径(ItemMod.cpp:1124/1132/1222/1227/1408)走下面的 `RegisterToItemMod()`,
    //    那条路是带 rateType 的, 不受本差异影响。
    //    VIP 那一半(nullptr)留给序位 41 —— 已把 `Req::RegisterRateReader` 改成
    //    "nullptr 不覆盖已注册的一方", 两个域可以分先后各注册一次。
    sReq->RegisterRateReader(nullptr, [](Player* player) -> int32
    {
        return int32(sHR->GetRate(player, HR_RATE_ITEM_EXCHANGE_0));
    });
}

void HonorRank::RegisterToCommonFunc()
{
    // 旧 CommonFunc.cpp:871-872 `if (!HRUpVec.empty()) hrRate = sHR->GetRate(player, HR_RATE_LOOT);`
    // base 的 `GetLootRate()` 把各提供者**相乘**汇总 ⇒ 无加成时必须返回 1.0f(不能返回 0)。
    sCF->RegisterLootRateProvider([](Player* player) -> float
    {
        return sHR->GetLootRate(player);
    });
}

void HonorRank::RegisterToItemMod()
{
    // 旧 ItemMod.cpp:1124 / :1132 / :1222 / :1227 / :1408 的成功率加成
    //   `rate = chance + sVIP->GetRate(...) + sHR->GetRate(player, HR_RATE_*)`
    // mod-zh-items 已预留 `ItemMod::RegisterRateProvider`(且 `ItemModRateType` 与
    // `HRRateTypes` **同序**, 见 ItemMod.h:190)⇒ 这里注入军衔那一半, VIP 那一半留给序位 41。
    sItemMod->RegisterRateProvider([](Player* player, uint32 rateType, uint32& /*vipRate*/, uint32& hrRate)
    {
        hrRate += sHR->GetRate(player, HRRateTypes(rateType));
    });
}
