#include "Requirement.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>

#include "Chat.h"
#include "CommonFunc.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Map.h"
#include "MyString.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "QuestDef.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "UpdateFields.h"
#include "WorldSession.h"

namespace
{
    using ReqTable = std::unordered_map<uint32, ReqTemplate>;

    // ★ 热重载: "原子换指针 + 旧表永不释放" —— 与 base 的 CoreString / Switch 同款。
    //   为什么不用互斥量: `sReq->Check()` 被**地图线程**在热路径调用(击杀/装备/拾取, 见
    //   CreatureMod / AntiFarm / Gift / SpellMod / CharMod), 且读者拿到 `iter->second` 后会在
    //   **锁外**遍历其中的 vector 并回调核心(HasSpell / GetQuestStatus / HasAchieved / 发物品 /
    //   发邮件) ⇒ 持锁遍历不可行。双缓冲下读者只做一次 acquire load, 零阻塞; 且旧表永不释放
    //   ⇒ 读者手上的 `iter` 跨越 swap 依然有效。
    std::atomic<ReqTable*> g_reqTable{ nullptr };
    std::vector<std::unique_ptr<ReqTable>> g_reqGraveyard;
    std::mutex g_reqLoadMutex;

    // 未装载时的兜底空表 —— 保证读者永远拿到有效引用(等价旧实现的"查不到 ⇒ 走默认分支")。
    ReqTable const g_reqEmpty;

    // 取当前表引用。**每个函数只取一次**并存入局部名 `ReqMap`(遮蔽已删除的同名全局) ——
    // 这样既保证同一次查找的 `find` / `end` 指向同一张表, 又让各函数体**一行都不用改**。
    ReqTable const& ReqTableRef()
    {
        ReqTable const* t = g_reqTable.load(std::memory_order_acquire);
        return t ? *t : g_reqEmpty;
    }
}

// ★ 热重载: 跨文件读者的入口(见 `Requirement.h`)。本文件内的读者**不用**它, 直接局部名遮蔽。
std::unordered_map<uint32, ReqTemplate> const& Req::GetTable()
{
    return ReqTableRef();
}

void Req::Load()
{
    std::lock_guard<std::mutex> guard(g_reqLoadMutex);

    g_reqGraveyard.emplace_back(std::make_unique<ReqTable>());
    ReqTable* table = g_reqGraveyard.back().get();

    // 列序(与线上表 _模板_需求 一致):
    // 0~7:   需求模板ID,会员等级,军衔等级,成就点数,金币数量,积分数量,荣誉点数,竞技点数
    //        ★ 第 7 列线上列名是 `竞技点数`(**不是** `竞技场点数`) —— 见 features.txt 修复 (a)。
    //          旧核心 `Requirement.cpp:26` 的中文分支写的就是 `竞技点数`, 与 `_模板_奖励` 的第 5 列同名。
    // 8~27:  物品ID1..物品ID10, 物品数量1..物品数量10
    // 28~39: 经验数量,是否在副本,等级,自定义等级,自定义阵营ID,GM命令组,灵力值,转生等级,地图组,技能或光环组,任务组,成就组
    QueryResult result = WorldDatabase.Query("SELECT 需求模板ID,会员等级,军衔等级,成就点数,金币数量,积分数量,荣誉点数,竞技点数,"
        "物品ID1,物品数量1,物品ID2,物品数量2,物品ID3,物品数量3,物品ID4,物品数量4,物品ID5,物品数量5,"
        "物品ID6,物品数量6,物品ID7,物品数量7,物品ID8,物品数量8,物品ID9,物品数量9,物品ID10,物品数量10,"
        "经验数量,是否在副本,等级,自定义等级,自定义阵营ID,GM命令组,灵力值,转生等级,地图组,技能或光环组,任务组,成就组"
        " FROM `_模板_需求`");

    if (!result)
    {
        LOG_INFO("module.zhframework", "Requirement: `_模板_需求` 表不存在或数据为空, 跳过加载");
        // ⚠️ 旧实现在此 `return`(容器已在开头 clear ⇒ 等价于"空表") —— 这里发布一张空表复刻该语义。
        g_reqTable.store(table, std::memory_order_release);
        return;
    }

    do
    {
        Field* fields = result->Fetch();
        uint32 reqId = fields[0].Get<uint32>();
        ReqTemplate ReqTemp;

        ReqTemp.meetVipLevel          = fields[1].Get<int32>();
        ReqTemp.meetHRRank            = fields[2].Get<int32>();
        ReqTemp.meetAchievementPoints = fields[3].Get<uint32>();
        ReqTemp.desGoldCount          = fields[4].Get<uint32>() * GOLD;
        ReqTemp.desTokenCount         = fields[5].Get<uint32>();
        ReqTemp.desHRPoints           = fields[6].Get<uint32>();
        ReqTemp.desArenaPoints        = fields[7].Get<uint32>();

        for (size_t i = 0; i < REQ_ITEM_MAX; i++)
        {
            ReqTemp.desItem[i]        = fields[8 + 2 * i].Get<uint32>();
            ReqTemp.desItemCount[i]   = fields[9 + 2 * i].Get<uint32>();
        }

        ReqTemp.desXp                 = fields[28].Get<uint32>();
        ReqTemp.inInstance            = fields[29].Get<bool>();
        ReqTemp.meetLevel             = fields[30].Get<uint32>();
        ReqTemp.meetRankLevel         = fields[31].Get<int32>();
        ReqTemp.meetFaction           = fields[32].Get<int32>();

        // GM命令组: "命令$图标$备注#命令$图标$备注"
        for (std::string const& cmdGroup : SplitStr(fields[33].Get<std::string>(), "#"))
        {
            std::vector<std::string> commands = SplitStr(cmdGroup, "$");
            ReqCommandTemplate temp;
            if (commands.size() > 0)
                temp.command = commands[0];
            if (commands.size() > 1)
                temp.icon = commands[1];
            if (commands.size() > 2)
                temp.des = commands[2];
            ReqTemp.CommandDataVec.push_back(std::move(temp));
        }

        ReqTemp.desSpiritPower        = fields[34].Get<uint32>();
        ReqTemp.reincarnation          = fields[35].Get<int32>();

        // 地图组: "地图,区域,地区" 每项可只填地图
        for (std::string const& mapStr : SplitStr(fields[36].Get<std::string>(), "#"))
        {
            std::vector<std::string> parts = SplitStr(mapStr, ",");
            if (parts.empty())
                continue;

            ReqMapData loc;
            loc.map  = uint32(std::strtol(parts[0].c_str(), nullptr, 10));
            loc.zone = parts.size() > 1 ? uint32(std::strtol(parts[1].c_str(), nullptr, 10)) : 0;
            loc.area = parts.size() > 2 ? uint32(std::strtol(parts[2].c_str(), nullptr, 10)) : 0;
            ReqTemp.MapDataVec.push_back(std::move(loc));
        }

        // 技能或光环组: 正=技能, 负=光环
        for (std::string const& spellStr : SplitStr(fields[37].Get<std::string>(), "#"))
        {
            int32 spell = int32(std::strtol(spellStr.c_str(), nullptr, 10));
            if (sSpellMgr->GetSpellInfo(uint32(std::abs(spell))))
                ReqTemp.SpellDataVec.push_back(spell);
        }

        // 任务组: 正=未完成任务, 负=已完成
        for (std::string const& questStr : SplitStr(fields[38].Get<std::string>(), "#"))
        {
            int32 quest = int32(std::strtol(questStr.c_str(), nullptr, 10));
            if (sObjectMgr->GetQuestTemplate(uint32(std::abs(quest))))
                ReqTemp.QuestDataVec.push_back(quest);
        }

        // 成就组
        for (std::string const& achStr : SplitStr(fields[39].Get<std::string>(), "#"))
        {
            uint32 achievement = uint32(std::strtoul(achStr.c_str(), nullptr, 10));
            if (sAchievementStore.LookupEntry(achievement))
                ReqTemp.AchieveDataVec.push_back(achievement);
        }

        table->insert(std::make_pair(reqId, ReqTemp));
    } while (result->NextRow());

    g_reqTable.store(table, std::memory_order_release);

    LOG_INFO("module.zhframework", "Requirement: loaded {} requirement templates", table->size());
}

std::string Req::Notice(Player* player, uint32 reqId, std::string generalText, std::string text, uint32 count, uint32 chance, uint32 vipRateType, uint32 hrRateType)
{
    ReqTable const& ReqMap = ReqTableRef();
    (void)vipRateType;
    (void)hrRateType;

    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return "";

    ReqTemplate const& t = iter->second;

    uint32 desXp         = t.desXp;
    uint32 desGoldCount  = count * t.desGoldCount;
    uint32 desTokenCount = count * t.desTokenCount;
    uint32 desHRPoints   = count * t.desHRPoints;
    uint32 desArenaPoints = count * t.desArenaPoints;

    uint32 desItem[REQ_ITEM_MAX];
    uint32 desItemCount[REQ_ITEM_MAX];
    for (size_t i = 0; i < REQ_ITEM_MAX; ++i)
    {
        desItem[i]      = t.desItem[i];
        desItemCount[i] = count * t.desItemCount[i];
    }

    std::ostringstream oss;
    oss << generalText << text;

    if (std::abs(t.meetVipLevel) > 0 || std::abs(t.meetHRRank) > 0 || t.meetAchievementPoints > 0
        || t.meetLevel > 0 || std::abs(t.meetRankLevel) > 0 || std::abs(t.reincarnation) > 0 || std::abs(t.meetFaction) > 0)
    {
        oss << "\n\n|cFFFF1717需要满足|r\n\n";

        if (t.meetLevel > 0)
            oss << "|cFFFFCC00[等级" << t.meetLevel << "]|r";

        if (std::abs(t.meetHRRank) > 0)
        {
            uint32 rankNum = (player->GetTeamId() == TEAM_ALLIANCE) ? uint32(std::abs(t.meetHRRank)) : uint32(std::abs(t.meetHRRank)) + 14;
            std::string title;
            std::string icon;
            sCF->GetHRTitle(nullptr, title, icon, true, uint8(rankNum));

            if (t.meetHRRank > 0)
                oss << title;
            else
                oss << "当前是" << title;
        }

        if (std::abs(t.meetVipLevel) > 0)
        {
            uint32 absVip = uint32(std::abs(t.meetVipLevel));
            std::string title = m_vipNameReader ? m_vipNameReader(int32(absVip)) : Acore::StringFormat("会员{}", absVip);

            if (t.meetVipLevel > 0)
                oss << title;
            else
                oss << "当前是" << title;
        }

        if (std::abs(t.meetRankLevel) > 0)
        {
            uint32 absRank = uint32(std::abs(t.meetRankLevel));
            std::string title = m_rankNameReader ? m_rankNameReader(int32(absRank)) : Acore::StringFormat("自定义等级{}", absRank);

            if (t.meetRankLevel > 0)
                oss << "|cFFFFCC00" << title << "|r";
            else
                oss << "当前是|cFFFFCC00" << title << "|r";
        }

        if (std::abs(t.reincarnation) > 0)
        {
            if (t.reincarnation > 0)
                oss << "|cFFFFCC00转生等级" << t.reincarnation << "|r";
            else
                oss << "当前是|cFFFFCC00转生等级" << std::abs(t.reincarnation) << "|r";
        }

        if (std::abs(t.meetFaction) > 0)
        {
            uint32 absFaction = uint32(std::abs(t.meetFaction));
            std::string title = m_factionNameReader ? m_factionNameReader(int32(absFaction)) : Acore::StringFormat("自定义阵营{}", absFaction);

            if (t.meetFaction > 0)
                oss << "|cFFFFCC00" << title << "|r";
            else
                oss << "当前是|cFFFFCC00" << title << "|r";
        }

        if (t.meetAchievementPoints > 0)
            oss << "|cFFFFCC00[成就点" << t.meetAchievementPoints << "]|r";

        if (t.inInstance)
            oss << "|cFFFFCC00[在副本中]|r";

        oss << "\n";
    }

    bool hasItem = false;
    for (size_t i = 0; i < REQ_ITEM_MAX; i++)
        if (sObjectMgr->GetItemTemplate(desItem[i]) && desItemCount[i] > 0)
            hasItem = true;

    if (desGoldCount > 0 || desXp > 0 || desTokenCount > 0 || desHRPoints > 0 || desArenaPoints > 0 || hasItem)
    {
        oss << "\n|cFFFF1717将消耗|r\n\n";

        if (desTokenCount > 0)
            oss << "|cFF0030FF" << desTokenCount << "|r|cFFFFCC00" << sString->GetText(CORE_STR_TYPES(STR_TOKEN)) << "|r";
        if (desHRPoints > 0)
            oss << "|cFF0030FF" << desHRPoints << "|r|cFFFFCC00荣誉|r";
        if (desArenaPoints > 0)
            oss << "|cFF0030FF" << desArenaPoints << "|r|cFFFFCC00竞技点|r";
        if (desXp > 0)
            oss << "|cFF0030FF" << desXp << "|r|cFFFFCC00经验|r";
        if (desGoldCount > 0)
            oss << "|cFF0030FF" << desGoldCount / GOLD << "|r|cFFFFCC00金币|r";

        if (desGoldCount > 0 || desXp > 0 || desTokenCount > 0 || desHRPoints > 0 || desArenaPoints > 0)
            oss << "\n\n";

        for (size_t i = 0; i < REQ_ITEM_MAX; i++)
            if (sObjectMgr->GetItemTemplate(desItem[i]) && desItemCount[i] > 0)
                oss << sCF->GetItemLink(desItem[i]) << " X |cFFFF1717" << desItemCount[i] << "|r\n\n";

        if (chance < 100)
        {
            int32 vipRate = m_vipRateReader ? m_vipRateReader(player) : 0;
            int32 hrRate  = m_hrRateReader  ? m_hrRateReader(player)  : 0;

            oss << "成功几率是" << (int32(chance) + vipRate + hrRate) << "%";
            if (vipRate > 0 || hrRate > 0)
            {
                oss << "(";
                if (vipRate > 0)
                    oss << "会员 +" << vipRate << "%";
                if (hrRate > 0)
                    oss << "军衔 +" << hrRate << "%";
                oss << ")";
            }
        }

        oss << "\n\n";
    }

    return oss.str();
}

uint32 Req::Golds(uint32 reqId, uint32 count)
{
    ReqTable const& ReqMap = ReqTableRef();
    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);

    if (iter != ReqMap.end())
        return count * iter->second.desGoldCount;

    return 0;
}

bool Req::Check(Player* player, uint32 reqId, uint32 count, bool notice)
{
    ReqTable const& ReqMap = ReqTableRef();
    if (reqId == 0)
        return true;

    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
    {
        if (notice)
            ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717需求模板未配置|r");
        return false;
    }

    ReqTemplate const& t = iter->second;
    bool legal = true;

    // 必须在副本内
    if (t.inInstance && !player->GetMap()->IsDungeon())
    {
        if (notice)
            ChatHandler(player->GetSession()).PSendSysMessage(sString->GetText(CORE_STR_TYPES(STR_REQ_INSTANCE)));
        legal = false;
    }

    // 人物等级
    if (t.meetLevel > 0 && player->GetLevel() < uint8(t.meetLevel))
    {
        if (notice)
            ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_LEVEL)), uint32(player->GetLevel()), t.meetLevel));
        legal = false;
    }

    // 会员等级(正=大于等于, 负=等于)
    if (std::abs(t.meetVipLevel) > 0)
    {
        int32 curVip = m_vipLevelReader ? m_vipLevelReader(player) : 0;

        bool vipOk = (t.meetVipLevel > 0) ? (curVip >= t.meetVipLevel) : (curVip == std::abs(t.meetVipLevel));
        if (!vipOk)
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(Acore::StringFormat("当前{}，需达到{}",
                    m_vipNameReader ? m_vipNameReader(curVip) : Acore::StringFormat("会员{}", curVip),
                    m_vipNameReader ? m_vipNameReader(std::abs(t.meetVipLevel)) : Acore::StringFormat("会员{}", std::abs(t.meetVipLevel))));
            legal = false;
        }
    }

    // 军衔等级(正=大于等于, 负=等于)
    if (std::abs(t.meetHRRank) > 0)
    {
        uint32 curRank = uint32(m_hrLevelReader ? m_hrLevelReader(player) : 0);
        uint32 needRank = uint32(std::abs(t.meetHRRank));

        bool hrOk = (t.meetHRRank > 0) ? (curRank >= needRank) : (curRank == needRank);
        if (!hrOk)
        {
            std::string curTitle;
            std::string needTitle;
            std::string icon;

            uint32 showCur  = curRank;
            uint32 showNeed = needRank;
            if (player->GetTeamId() == TEAM_HORDE)
            {
                showCur  += 14;
                showNeed += 14;
            }

            sCF->GetHRTitle(nullptr, curTitle, icon, true, uint8(showCur));
            sCF->GetHRTitle(nullptr, needTitle, icon, true, uint8(showNeed));

            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(Acore::StringFormat("当前{}，需达到{}",
                    curTitle.empty() ? "未获得" : curTitle, needTitle.empty() ? "未获得" : needTitle));
            legal = false;
        }
    }

    // 成就点数
    if (t.meetAchievementPoints > 0)
    {
        uint32 curPoints = sCF->GetAchievementPoints(player);
        if (curPoints < t.meetAchievementPoints)
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_ACHIEVE)), curPoints, t.meetAchievementPoints));
            legal = false;
        }
    }

    // 自定义等级
    if (std::abs(t.meetRankLevel) > 0)
    {
        int32 curRank = m_rankLevelReader ? m_rankLevelReader(player) : 0;
        bool rankOk = (t.meetRankLevel > 0) ? (curRank >= t.meetRankLevel) : (curRank == std::abs(t.meetRankLevel));
        if (!rankOk)
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(Acore::StringFormat("当前{}，需达到{}",
                    m_rankNameReader ? m_rankNameReader(curRank) : Acore::StringFormat("自定义等级{}", curRank),
                    m_rankNameReader ? m_rankNameReader(std::abs(t.meetRankLevel)) : Acore::StringFormat("自定义等级{}", std::abs(t.meetRankLevel))));
            legal = false;
        }
    }

    // 转生等级(正=大于等于, 负=等于)
    if (std::abs(t.reincarnation) > 0)
    {
        int32 curRe = m_reincarnationReader ? m_reincarnationReader(player) : 0;
        bool reOk = (t.reincarnation > 0) ? (curRe >= t.reincarnation) : (curRe == std::abs(t.reincarnation));
        if (!reOk)
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(Acore::StringFormat("当前转生等级{}，需达到{}", curRe, std::abs(t.reincarnation)));
            legal = false;
        }
    }

    // 自定义阵营(等于)
    if (t.meetFaction > 0)
    {
        int32 curFaction = m_factionReader ? m_factionReader(player) : 0;
        if (curFaction != int32(t.meetFaction))
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(Acore::StringFormat("当前{}，需要{}",
                    m_factionNameReader ? m_factionNameReader(curFaction) : Acore::StringFormat("自定义阵营{}", curFaction),
                    m_factionNameReader ? m_factionNameReader(int32(t.meetFaction)) : Acore::StringFormat("自定义阵营{}", t.meetFaction)));
            legal = false;
        }
    }

    // 消耗经验
    if (t.desXp > 0 && player->GetUInt32Value(PLAYER_XP) < t.desXp)
    {
        if (notice)
            ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_XP)),
                player->GetUInt32Value(PLAYER_XP), t.desXp));
        legal = false;
    }

    // 消耗金币
    uint32 desGold = count * t.desGoldCount;
    if (desGold > 0 && !player->HasEnoughMoney(desGold))
    {
        if (notice)
            ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_GOLD)),
                player->GetMoney() / GOLD, desGold / GOLD));
        legal = false;
    }

    // 消耗灵力
    uint32 desSpirit = count * t.desSpiritPower;
    if (desSpirit > 0)
    {
        int32 curSpirit = m_spiritReader ? m_spiritReader(player) : 0;
        if (curSpirit < int32(desSpirit))
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(Acore::StringFormat("当前[灵力]{}，需消耗[灵力]{}", curSpirit, desSpirit));
            legal = false;
        }
    }

    // 消耗积分
    uint32 desToken = count * t.desTokenCount;
    if (desToken > 0)
    {
        int32 tokenAmount = m_tokenReader ? m_tokenReader(player) : 0;
        if (tokenAmount < int32(desToken))
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_TOKEN)),
                    tokenAmount, desToken));
            legal = false;
        }
    }

    // 消耗荣誉
    uint32 desHR = count * t.desHRPoints;
    if (desHR > 0 && player->GetHonorPoints() < desHR)
    {
        if (notice)
            ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_HONOR)),
                player->GetHonorPoints(), desHR));
        legal = false;
    }

    // 消耗竞技场点数
    uint32 desArena = count * t.desArenaPoints;
    if (desArena > 0 && player->GetArenaPoints() < desArena)
    {
        if (notice)
            ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_ARENA)),
                player->GetArenaPoints(), desArena));
        legal = false;
    }

    // 消耗物品
    for (size_t i = 0; i < REQ_ITEM_MAX; i++)
    {
        uint32 itemNeed = count * t.desItemCount[i];
        if (t.desItem[i] != 0 && itemNeed > 0 && player->GetItemCount(t.desItem[i]) < itemNeed)
        {
            if (notice)
                ChatHandler(player->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_ITEM)),
                    sCF->GetItemLink(t.desItem[i]).c_str(), itemNeed - player->GetItemCount(t.desItem[i])));
            legal = false;
        }
    }

    // 任务/地图/技能/成就子项
    if (!CheckQuest(player, reqId, notice))
        legal = false;

    if (!CheckMap(player, reqId, notice))
        legal = false;

    if (!CheckSpell(player, reqId, notice))
        legal = false;

    if (!CheckAchieve(player, reqId, notice))
        legal = false;

    if (!legal && notice)
        ChatHandler(player->GetSession()).SendNotification(sString->GetText(CORE_STR_TYPES(STR_REQ_NOTICE)));

    return legal;
}

void Req::Des(Player* player, uint32 reqId, uint32 count, uint32 expItemId)
{
    ReqTable const& ReqMap = ReqTableRef();
    if (reqId == 0)
        return;

    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return;

    ReqTemplate const& t = iter->second;

    // 执行命令组
    for (auto const& cmd : t.CommandDataVec)
        if (!cmd.command.empty() && m_cmdRunner)
            m_cmdRunner(player, cmd.command);

    // 扣经验
    if (t.desXp > 0)
        player->SetUInt32Value(PLAYER_XP, player->GetUInt32Value(PLAYER_XP) - t.desXp);

    // 扣积分
    uint32 desToken = count * t.desTokenCount;
    if (desToken > 0 && m_tokenSpender)
        m_tokenSpender(player, desToken, "[REQ]扣除");

    // 扣荣誉
    uint32 desHR = count * t.desHRPoints;
    if (desHR > 0)
        player->ModifyHonorPoints(-int32(desHR));

    // 扣竞技场点数
    uint32 desArena = count * t.desArenaPoints;
    if (desArena > 0)
        player->ModifyArenaPoints(-int32(desArena));

    // 扣灵力
    uint32 desSpirit = count * t.desSpiritPower;
    if (desSpirit > 0 && m_spiritSpender)
        m_spiritSpender(player, desSpirit, "[REQ]扣除");

    uint32 desItem[REQ_ITEM_MAX];
    uint32 desItemCount[REQ_ITEM_MAX];
    for (size_t i = 0; i < REQ_ITEM_MAX; i++)
    {
        desItem[i]      = t.desItem[i];
        desItemCount[i] = count * t.desItemCount[i];
    }

    // 消耗物品与奖励满同一物品时, 奖励部分不重复扣除
    if (expItemId != 0)
        for (size_t i = 0; i < REQ_ITEM_MAX; i++)
            if (expItemId == desItem[i] && desItemCount[i] > 0)
            {
                desItemCount[i]--;
                break;
            }

    // 扣物品
    for (size_t i = 0; i < REQ_ITEM_MAX; i++)
        if (sObjectMgr->GetItemTemplate(desItem[i]) && desItemCount[i] > 0)
            player->DestroyItemCount(desItem[i], desItemCount[i], true, false);

    // 扣金币
    uint32 desGold = count * t.desGoldCount;
    if (desGold > 0)
        player->ModifyMoney(-int32(desGold));
}

bool IsSpecialChar(char ch)
{
    // 与输入法有关的字符
    const char* punc = "0123456789ABCDEFabcdef|r[]";
    for (int i = 0, len = int(std::strlen(punc)); i < len; i++)
        if (*(punc + i) == ch)
            return true;
    return false;
}

void RemovePunc(std::string& word)
{
    std::string::iterator first = std::find_if(word.begin(), word.end(), IsSpecialChar);
    while (first != word.end())
    {
        first = word.erase(first);
        first = std::find_if(first, word.end(), IsSpecialChar);
    }
}

std::string Req::GetDescription(uint32 reqId, Player* player, uint32 count)
{
    ReqTable const& ReqMap = ReqTableRef();
    (void)player;

    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return "";

    ReqTemplate const& t = iter->second;
    std::ostringstream oss;

    if (t.meetLevel > 0)
        oss << "    |cFF660066[等级]|r |cFF660066[" << t.meetLevel << "]|r\n";

    if (std::abs(t.meetRankLevel) > 0)
    {
        std::string name = m_rankNameReader ? m_rankNameReader(int32(std::abs(t.meetRankLevel))) : Acore::StringFormat("自定义等级{}", std::abs(t.meetRankLevel));
        if (t.meetRankLevel > 0)
            oss << "    |cFF660066" << name << "|r\n";
        else
            oss << "    |cFF660066[自定义等级]|r |cFF660066当前必须是[" << name << "]|r\n";
    }

    if (std::abs(t.reincarnation) > 0)
    {
        if (t.reincarnation > 0)
            oss << "    |cFF660066转生等级" << t.reincarnation << "|r\n";
        else
            oss << "    |cFF660066[自定义等级]|r |cFF660066当前必须是[转生等级" << std::abs(t.reincarnation) << "]|r\n";
    }

    if (t.meetFaction > 0)
    {
        std::string name = m_factionNameReader ? m_factionNameReader(int32(t.meetFaction)) : Acore::StringFormat("自定义阵营{}", t.meetFaction);
        oss << "    |cFF660066" << name << "|r\n";
    }

    if (std::abs(t.meetVipLevel) > 0)
    {
        std::string name = m_vipNameReader ? m_vipNameReader(int32(std::abs(t.meetVipLevel))) : Acore::StringFormat("会员{}", std::abs(t.meetVipLevel));
        RemovePunc(name);

        if (t.meetVipLevel > 0)
            oss << "    |cFF660066[会员]|r |cFF660066[" << name << "]|r\n";
        else
            oss << "    |cFF660066[会员]|r |cFF660066当前会员必须是[" << name << "]|r\n";
    }

    if (std::abs(t.meetHRRank) > 0)
    {
        std::string title = sCF->GetHRTitle(uint32(std::abs(t.meetHRRank)));
        if (t.meetHRRank > 0)
            oss << "    |cFF660066[军衔]|r |cFF660066[" << title << "]|r\n";
        else
            oss << "    |cFF660066[军衔]|r |cFF660066当前军衔必须是[" << title << "]|r\n";
    }

    uint32 desGold  = count * t.desGoldCount;
    uint32 desHR    = count * t.desHRPoints;
    uint32 desArena = count * t.desArenaPoints;

    if (t.desXp > 0)
        oss << "    |cFF660066[经验]|r x |cFF660066" << t.desXp << "|r\n";
    if (desGold > 0)
        oss << "    |cFF660066[金币]|r x |cFF660066" << desGold / GOLD << "|r\n";
    if (desArena > 0)
        oss << "    |cFF660066[竞技点]|r x |cFF660066" << desArena << "|r\n";
    if (desHR > 0)
        oss << "    |cFF660066[荣誉]|r x |cFF660066" << desHR << "|r\n";
    if (t.meetAchievementPoints > 0)
        oss << "    |cFF660066[成就点]|r x |cFF660066" << t.meetAchievementPoints << "|r\n";
    if (count > 0 && t.desTokenCount > 0)
        oss << "    |cFF660066[" << sString->GetText(CORE_STR_TYPES(STR_TOKEN)) << "]|r x |cFF660066" << count * t.desTokenCount << "|r\n";

    for (size_t i = 0; i < REQ_ITEM_MAX; i++)
    {
        ItemTemplate const* itemProto = sObjectMgr->GetItemTemplate(t.desItem[i]);
        if (itemProto && count * t.desItemCount[i] > 0)
            oss << "    |cFF660066[" << itemProto->Name1 << "] x |cFF660066" << count * t.desItemCount[i] << "|r\n";
    }

    return oss.str();
}

bool Req::IsExist(uint32 reqId)
{
    ReqTable const& ReqMap = ReqTableRef();
    return ReqMap.find(reqId) != ReqMap.end();
}

std::string Req::GetExtraDes(uint32 reqId, uint32 count)
{
    ReqTable const& ReqMap = ReqTableRef();
    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return "";

    ReqTemplate const& t = iter->second;
    std::ostringstream oss;

    if (t.meetLevel > 0)
        oss << "|cFFFFCC00[等级" << t.meetLevel << "]|r";

    if (std::abs(t.reincarnation) > 0)
    {
        if (t.reincarnation > 0)
            oss << "   |cFFFFCC00转生等级" << t.reincarnation << "|r\n";
        else
            oss << "   |cFFFFCC00当前转生等级必须是" << std::abs(t.reincarnation) << "|r\n";
    }

    if (std::abs(t.meetVipLevel) > 0)
    {
        std::string name = m_vipNameReader ? m_vipNameReader(int32(std::abs(t.meetVipLevel))) : Acore::StringFormat("会员{}", std::abs(t.meetVipLevel));
        RemovePunc(name);

        if (t.meetVipLevel > 0)
            oss << "   |cFFFFCC00[" << name << "]|r\n";
        else
            oss << "   |cFFFFCC00当前会员必须是[" << name << "]|r\n";
    }

    if (std::abs(t.meetHRRank) > 0)
    {
        std::string title = sCF->GetHRTitle(uint32(std::abs(t.meetHRRank)));
        if (t.meetHRRank > 0)
            oss << "   |cFFFFCC00[军衔" << title << "]|r\n";
        else
            oss << "   |cFFFFCC00当前军衔必须是[" << title << "]|r\n";
    }

    if (t.meetFaction > 0)
    {
        std::string name = m_factionNameReader ? m_factionNameReader(int32(t.meetFaction)) : Acore::StringFormat("自定义阵营{}", t.meetFaction);
        oss << "   |cFFFFCC00" << name << "|r\n";
    }

    uint32 desGold  = count * t.desGoldCount;
    uint32 desHR    = count * t.desHRPoints;
    uint32 desArena = count * t.desArenaPoints;
    uint32 desToken = count * t.desTokenCount;

    if (t.desXp > 0)
        oss << "   |cFFFFCC00[经验]|r x |cFFFFCC00" << t.desXp << "|r\n";
    if (desGold > 0)
        oss << "   |cFFFFCC00[金币]|r x |cFFFFCC00" << desGold / GOLD << "|r\n";
    if (desArena > 0)
        oss << "   |cFFFFCC00[竞技点]|r x |cFFFFCC00" << desArena << "|r\n";
    if (desHR > 0)
        oss << "   |cFFFFCC00[荣誉]|r x |cFFFFCC00" << desHR << "|r\n";
    if (desToken > 0)
        oss << "   |cFFFFCC00[" << sString->GetText(CORE_STR_TYPES(STR_TOKEN)) << "]|r x |cFFFFCC00" << desToken << "|r\n";

    for (size_t i = 0; i < REQ_ITEM_MAX; i++)
        if (sObjectMgr->GetItemTemplate(t.desItem[i]) && count * t.desItemCount[i] > 0)
            oss << "   " << sCF->GetItemLink(t.desItem[i]) << " x |cFFFFCC00" << count * t.desItemCount[i] << "|r\n";

    return std::string(oss.str());
}

bool Req::CheckMap(Player* pl, uint32 reqId, bool notice)
{
    ReqTable const& ReqMap = ReqTableRef();
    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return true;

    if (iter->second.MapDataVec.empty())
        return true;

    uint32 mapId  = pl->GetMapId();
    uint32 zoneId = pl->GetZoneId();
    uint32 areaId = pl->GetAreaId();

    for (ReqMapData const& loc : iter->second.MapDataVec)
        if ((mapId == loc.map && loc.zone == 0 && loc.area == 0) ||
            (mapId == loc.map && zoneId == loc.zone && loc.area == 0) ||
            (mapId == loc.map && zoneId == loc.zone && areaId == loc.area))
            return true;

    if (notice)
        ChatHandler(pl->GetSession()).PSendSysMessage(sString->Format(sString->GetText(CORE_STR_TYPES(STR_REQ_ZONE)), "正确的区域"));
    return false;
}

bool Req::CheckSpell(Player* pl, uint32 reqId, bool notice)
{
    ReqTable const& ReqMap = ReqTableRef();
    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return true;

    if (iter->second.SpellDataVec.empty())
        return true;

    uint8 locale = uint8(pl->GetSession()->GetSessionDbLocaleIndex());

    for (int32 spell : iter->second.SpellDataVec)
    {
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(uint32(std::abs(spell)));
        if (!spellInfo)
            continue;

        if (spell > 0 && pl->HasSpell(uint32(spell)))
            return true;

        if (spell < 0 && pl->HasAura(uint32(std::abs(spell))))
            return true;
    }

    if (notice)
        for (int32 spell : iter->second.SpellDataVec)
        {
            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(uint32(std::abs(spell)));
            if (!spellInfo)
                continue;

            if (spell > 0)
            {
                if (!pl->HasSpell(uint32(spell)))
                    ChatHandler(pl->GetSession()).PSendSysMessage("你不拥有技能[{}]", spellInfo->SpellName[locale]);
            }
            else if (!pl->HasAura(uint32(std::abs(spell))))
                ChatHandler(pl->GetSession()).PSendSysMessage("你不拥有光环[{}]", spellInfo->SpellName[locale]);
        }

    return false;
}

bool Req::CheckQuest(Player* pl, uint32 reqId, bool notice)
{
    ReqTable const& ReqMap = ReqTableRef();
    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return true;

    if (iter->second.QuestDataVec.empty())
        return true;

    for (int32 quest : iter->second.QuestDataVec)
    {
        Quest const* questProto = sObjectMgr->GetQuestTemplate(uint32(std::abs(quest)));
        if (!questProto)
            continue;

        if (quest > 0 && pl->GetQuestStatus(uint32(quest)) == QUEST_STATUS_INCOMPLETE)
            return true;

        if (quest < 0 && pl->GetQuestStatus(uint32(std::abs(quest))) == QUEST_STATUS_REWARDED)
            return true;
    }

    if (notice)
        for (int32 quest : iter->second.QuestDataVec)
        {
            Quest const* questProto = sObjectMgr->GetQuestTemplate(uint32(std::abs(quest)));
            if (!questProto)
                continue;

            if (quest > 0)
            {
                if (!pl->HasQuest(uint32(quest)))
                    ChatHandler(pl->GetSession()).PSendSysMessage("你不拥有任务[{}]", questProto->GetTitle());
            }
            else if (pl->GetQuestStatus(uint32(std::abs(quest))) != QUEST_STATUS_REWARDED)
                ChatHandler(pl->GetSession()).PSendSysMessage("你未完成任务[{}]", questProto->GetTitle());
        }

    return false;
}

bool Req::CheckAchieve(Player* pl, uint32 reqId, bool notice)
{
    ReqTable const& ReqMap = ReqTableRef();
    std::unordered_map<uint32, ReqTemplate>::const_iterator iter = ReqMap.find(reqId);
    if (iter == ReqMap.end())
        return true;

    if (iter->second.AchieveDataVec.empty())
        return true;

    for (uint32 entryId : iter->second.AchieveDataVec)
    {
        if (!sAchievementStore.LookupEntry(entryId))
            continue;

        if (pl->HasAchieved(entryId))
            return true;
    }

    if (notice)
        ChatHandler(pl->GetSession()).SendNotification("你未达成相关成就");
    return false;
}

void Req::RegisterVipLevelReader(ReqValueGetter readLevel, ReqValueName readName)
{
    m_vipLevelReader = std::move(readLevel);
    m_vipNameReader  = std::move(readName);
}

void Req::RegisterHrLevelReader(ReqValueGetter readLevel)
{
    m_hrLevelReader = std::move(readLevel);
}

void Req::RegisterRankLevelReader(ReqValueGetter readLevel, ReqValueName readName)
{
    m_rankLevelReader = std::move(readLevel);
    m_rankNameReader  = std::move(readName);
}

void Req::RegisterFactionReader(ReqValueGetter readFaction, ReqValueName readName)
{
    m_factionReader     = std::move(readFaction);
    m_factionNameReader = std::move(readName);
}

// 已注册玩家状态的只读出口(见 Requirement.h 的同名声明): 与需求校验读的是**同一份**注册值。
// 未注册(对应的域尚未迁移)时返回 0。
int32 Req::GetFaction(Player* player) const
{
    return m_factionReader ? m_factionReader(player) : 0;
}

void Req::RegisterReincarnationReader(ReqValueGetter readLevel)
{
    m_reincarnationReader = std::move(readLevel);
}

void Req::RegisterSpiritPowerReader(ReqValueGetter readSpirit, ReqValueSpender spendSpirit)
{
    m_spiritReader  = std::move(readSpirit);
    m_spiritSpender = std::move(spendSpirit);
}

void Req::RegisterTokenReader(ReqValueGetter readToken, ReqValueSpender spendToken)
{
    m_tokenReader  = std::move(readToken);
    m_tokenSpender = std::move(spendToken);
}

void Req::RegisterCmdRunner(ReqCmdRunner runner)
{
    m_cmdRunner = std::move(runner);
}

void Req::RegisterRateReader(ReqRateGetter vipRate, ReqRateGetter hrRate)
{
    // ★ 2026-09-18(序位 39 HonorRank 落地时改): 形参为 nullptr 的一方**不再覆盖**已注册的值。
    //   原本两个域必须"一次性同时注册", 而军衔(序位 39)与 VIP(序位 41)分两批落地
    //   ⇒ 后落地那个会把先落地的整对覆盖掉, 先落地的加成率静默失效。
    //   改成"只覆盖非空的那一半"后, 两个域可以各注册一次、互不干扰(与 base 的
    //   `RegisterLootRateProvider` 是同一个"多播"口径)。
    if (vipRate)
        m_vipRateReader = std::move(vipRate);

    if (hrRate)
        m_hrRateReader = std::move(hrRate);
}