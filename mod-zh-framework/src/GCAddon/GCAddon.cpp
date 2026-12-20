#include "GCAddon.h"

#include <cstdlib>
#include <sstream>

#include "Chat.h"
#include "Common.h"
#include "DBCStores.h"
#include "Item.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Switch.h"
#include "Tokenize.h"
#include "Util.h"
#include "WorldSession.h"

// ==================================================================================================
//  GC 客户端协议枢纽 (序位 14)
//  上行: 客户端以 LANG_ADDON 聊天形式发送 "opcode 参数1 参数2 ...",
//        经 PlayerScript::OnPlayerBeforeSendChatMessage 无核心改动接入 OnRecv 分发;
//  下行: SendPacketTo 以 LANG_ADDON whisper 形式回 "opcode\t数据"。
//  各领域模块通过 RegisterHandler 注册自己的 opcode 处理, 未注册 opcode 一律放行(返回 false)。
// ==================================================================================================

// ---- DBC 名称工具 (旧核心在 DBCStores 中提供, 新核心无, 在框架内本地实现) ----
namespace
{
std::string GetMapNameById(uint32 id)
{
    MapEntry const* mapEntry = sMapStore.LookupEntry(id);
    return mapEntry && mapEntry->name[LOCALE_zhCN] ? mapEntry->name[LOCALE_zhCN] : "";
}

std::string GetZoneNameById(uint32 id)
{
    AreaTableEntry const* zone = sAreaTableStore.LookupEntry(id);
    return zone && zone->area_name[LOCALE_zhCN] ? zone->area_name[LOCALE_zhCN] : "";
}

std::string GetAreaNameById(uint32 id)
{
    AreaTableEntry const* area = sAreaTableStore.LookupEntry(id);
    return area && area->area_name[LOCALE_zhCN] ? area->area_name[LOCALE_zhCN] : "";
}
}

void GCAddon::RegisterHandler(std::string opcode, GCAddonHandler handler, std::string name)
{
    if (!handler)
        return;

    HandlerEntry& entry = m_handlers[opcode];
    entry.handler = std::move(handler);
    entry.name    = std::move(name);

    LOG_DEBUG("module.zhframework", "GCAddon: 注册协议处理 [{}] -> {}", opcode, entry.name.empty() ? "匿名" : entry.name);
}

std::string GCAddon::SplitStr(std::string msg, uint32 index) const
{
    std::string::size_type idx = msg.find(" ");

    if (idx != std::string::npos)
    {
        std::vector<std::string_view> vec = Acore::Tokenize(msg, ' ', false);

        if (index >= vec.size())
            index = 0;

        return std::string(vec[index]);
    }
    else
        return msg;
}

std::string GCAddon::GetStrByIndex(uint32 index, std::string buff) const
{
    std::string::size_type idx = buff.find("#");

    if (idx != std::string::npos)
    {
        std::vector<std::string_view> vec = Acore::Tokenize(buff, '#', false);

        if (index > vec.size())
            return std::string(vec[0]);
        else
            return std::string(vec[index - 1]);
    }
    else
        return buff;
}

bool GCAddon::OnRecv(Player* player, std::string msg)
{
    if (!player)
        return false;

    stripLineInvisibleChars(msg);
    std::string opcode = SplitStr(msg, 0);

    auto itr = m_handlers.find(opcode);
    if (itr == m_handlers.end())
        return false;

    return itr->second.handler(player, msg);
}

void GCAddon::SendPacketTo(Player const* player, std::string opcodeString, std::string msg) const
{
    if (!player || !player->GetSession())
        return;

    msg = opcodeString + "\t" + msg;
    WorldPacket data(SMSG_MESSAGECHAT, 100);
    data << uint8(CHAT_MSG_WHISPER);
    data << int32(LANG_ADDON);
    data << player->GetGUID();
    data << uint32(0);
    data << player->GetGUID();
    data << uint32(msg.length() + 1);
    data << msg;
    data << uint8(0);
    player->GetSession()->SendPacket(&data);
}

// ---- 全量刷新 ----

void GCAddon::RegisterDataSender(std::string const& name, GCDataSender sender)
{
    if (!sender)
        return;

    // 同名数据段去重: 后注册覆盖先注册 (各模块加载顺序不固定)
    for (auto& pair : m_dataSenders)
    {
        if (pair.first == name)
        {
            pair.second = std::move(sender);
            LOG_DEBUG("module.zh", "GCAddon: 更新数据段 [{}]", name);
            return;
        }
    }

    m_dataSenders.emplace_back(name, std::move(sender));
    LOG_DEBUG("module.zh", "GCAddon: 注册数据段 [{}]", name);
}

void GCAddon::SendAllData(Player* player)
{
    if (!player)
        return;

    for (auto const& pair : m_dataSenders)
    {
        if (!pair.second)
            continue;
        pair.second(player);
    }
}

// ---- 积分(Token)下发 ----

void GCAddon::RegisterTokenDataSender(GCDataSender sender)
{
    m_tokenSender = std::move(sender);
}

void GCAddon::SendTokenData(Player* player)
{
    if (m_tokenSender)
        m_tokenSender(player);
}

void GCAddon::SendTokenUpdateData(Player* player, int64 count, bool add)
{
    if (!player)
        return;

    std::ostringstream oss;
    oss << (add ? count : -count);
    SendPacketTo(player, "GC_S_TOKEN_UPDATE", oss.str());
}

// ---- 框架内置数据段 (需求/奖励) ----

void GCAddon::SendReqData(Player* player)
{
    if (!player)
        return;

    // ★ 热重载(2026-09-28): `ReqMap` 已收为 `Requirement.cpp` 的匿名命名空间双缓冲 ⇒ 本处走公开出口。
    //   ⚠️ **只取一次**引用, 整段遍历用同一张表(否则 `begin()` / `end()` 可能跨 swap 来自不同表)。
    auto const& ReqMap = Req::GetTable();

    for (auto iter = ReqMap.begin(); iter != ReqMap.end(); ++iter)
    {
        std::ostringstream oss;
        ReqTemplate const& req = iter->second;

        oss << iter->first << "#";
        oss << req.meetLevel << "#";
        oss << req.meetVipLevel << "#";
        oss << req.meetHRRank << "#";
        oss << req.meetFaction << "#";
        oss << req.meetRankLevel << "#";
        oss << req.reincarnation << "#";
        oss << req.meetAchievementPoints << "#";
        oss << req.desGoldCount << "#";
        oss << req.desTokenCount << "#";
        oss << req.desXp << "#";
        oss << req.desHRPoints << "#";
        oss << req.desArenaPoints << "#";
        oss << req.desSpiritPower << "#";

        for (size_t i = 0; i < REQ_ITEM_MAX; ++i)
        {
            oss << req.desItem[i] << "#";
            oss << req.desItemCount[i] << "#";
        }

        // 地区
        if (req.MapDataVec.empty())
            oss << "0";
        else
        {
            for (auto const& mapData : req.MapDataVec)
            {
                std::string name = GetMapNameById(mapData.map);
                if (std::string zone = GetZoneNameById(mapData.zone); !zone.empty())
                    name += "/" + zone;
                if (std::string area = GetAreaNameById(mapData.area); !area.empty())
                    name += "/" + area;
                oss << name << ",";
            }
        }
        oss << "#";

        // 技能/光环
        if (req.SpellDataVec.empty())
            oss << "0";
        else
        {
            for (int32 spell : req.SpellDataVec)
            {
                if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(std::abs(spell)))
                {
                    if (spell > 0)
                        oss << 1 << "*" << spellInfo->SpellName[4] << ",";
                    else
                        oss << -1 << "*" << spellInfo->SpellName[4] << ",";
                }
            }
        }
        oss << "#";

        // 任务
        if (req.QuestDataVec.empty())
            oss << "0";
        else
        {
            for (int32 questId : req.QuestDataVec)
            {
                if (Quest const* quest = sObjectMgr->GetQuestTemplate(std::abs(questId)))
                {
                    if (questId > 0)
                        oss << 1 << "*" << quest->GetTitle() << "$";
                    else
                        oss << -1 << "*" << quest->GetTitle() << "$";
                }
            }
        }
        oss << "#";

        // 成就
        if (req.AchieveDataVec.empty())
            oss << "0";
        else
        {
            for (uint32 entryId : req.AchieveDataVec)
            {
                if (AchievementEntry const* achieve = sAchievementStore.LookupEntry(entryId))
                    oss << achieve->name[4] << ",";
            }
        }
        oss << "#";

        // 命令组
        uint32 count = 0;
        for (auto const& itr : req.CommandDataVec)
        {
            if (!itr.command.empty())
            {
                oss << itr.des << "#";
                oss << itr.icon << "#";
                ++count;
            }
        }
        for (size_t i = count; i < 10; ++i)
        {
            oss << 0 << "#";
            oss << 0 << "#";
        }

        SendPacketTo(player, "GC_S_REQ", oss.str());
    }
}

void GCAddon::SendRewData(Player* player)
{
    if (!player)
        return;

    // ★ 热重载(2026-09-28): 同 `SendReqData` —— 走 `Reward::GetTable()`, 且**只取一次**引用。
    auto const& RewMap = Reward::GetTable();

    for (auto iter = RewMap.begin(); iter != RewMap.end(); ++iter)
    {
        std::ostringstream oss;
        RewTemplate const& rew = iter->second;

        oss << iter->first << "#";
        oss << rew.goldCount << "#";
        oss << rew.tokenCount << "#";
        oss << rew.xp << "#";
        oss << rew.statPoints << "#";
        oss << rew.hrPoints << "#";
        oss << rew.arenaPoints << "#";

        // 物品
        uint32 count = 0;
        for (auto const& itr : rew.ItemDataVec)
        {
            if (count > 10)
                continue;

            oss << itr.itemId << "#";
            oss << itr.itemCount << "#";
            ++count;
        }
        for (size_t i = count; i < 10; ++i)
        {
            oss << 0 << "#";
            oss << 0 << "#";
        }

        // 技能
        count = 0;
        for (int32 spell : rew.SpellDataVec)
        {
            if (spell < 0 || count > 10)
                continue;

            oss << spell << "#";
            ++count;
        }
        for (size_t i = count; i < 10; ++i)
            oss << 0 << "#";

        // 光环
        count = 0;
        for (int32 spell : rew.SpellDataVec)
        {
            if (spell > 0 || count > 10)
                continue;

            oss << std::abs(spell) << "#";
            ++count;
        }
        for (size_t i = count; i < 10; ++i)
            oss << 0 << "#";

        // 命令组
        count = 0;
        for (auto const& itr : rew.CommandDataVec)
        {
            if (!itr.command.empty())
            {
                oss << itr.des << "#";
                oss << itr.icon << "#";
                ++count;
            }
        }
        for (size_t i = count; i < 10; ++i)
        {
            oss << 0 << "#";
            oss << 0 << "#";
        }

        SendPacketTo(player, "GC_S_REW", oss.str());
    }
}

// 单项需求核对 (地图/任务/技能/成就)
void GCAddon::SendReqCheck(Player* player, uint32 reqId, bool pop)
{
    if (!player)
        return;

    if (!sReq->IsExist(reqId))
        return;

    std::ostringstream oss;
    oss << reqId << " ";
    oss << (sReq->CheckMap(player, reqId, false) ? 1 : -1) << " ";
    oss << (sReq->CheckQuest(player, reqId, false) ? 1 : -1) << " ";
    oss << (sReq->CheckSpell(player, reqId, false) ? 1 : -1) << " ";
    oss << (sReq->CheckAchieve(player, reqId, false) ? 1 : -1);

    SendPacketTo(player, pop ? "GC_S_REQ_CHECK_POP" : "GC_S_REQ_CHECK_PANEL", oss.str());
}

// ---- 展示串 ----

std::string GCAddon::GetReqString(Player* player, uint32 reqId) const
{
    return sReq->GetDescription(reqId, player);
}

std::string GCAddon::GetRewString(Player* player, uint32 rewId) const
{
    std::ostringstream oss;

    // ★ 热重载(2026-09-28): 走 `Reward::GetTable()`, 且 `find` 与 `end()` 必须同表 ⇒ **只取一次**。
    auto const& RewMap = Reward::GetTable();

    auto itr = RewMap.find(rewId);
    if (itr == RewMap.end())
        return oss.str();

    RewTemplate const& rew = itr->second;

    // 荣誉/竞技场/积分/经验/金币(铜) — 以配置的物品ID+图标向客户端展示货币
    if (rew.hrPoints > 0)
        oss << sSwitch->GetValue(ST_BG_QUEQUE_INTERVALS) << "-" << GetItemIcon(static_cast<uint32>(sSwitch->GetValue(ST_BG_QUEQUE_INTERVALS))) << "-" << rew.hrPoints << ":";

    if (rew.arenaPoints > 0)
        oss << sSwitch->GetValue(ST_TALISMAN) << "-" << GetItemIcon(static_cast<uint32>(sSwitch->GetValue(ST_TALISMAN))) << "-" << rew.arenaPoints << ":";

    if (rew.tokenCount > 0)
        oss << sSwitch->GetValue(ST_TOKEN_ID) << "-" << GetItemIcon(static_cast<uint32>(sSwitch->GetValue(ST_TOKEN_ID))) << "-" << rew.tokenCount << ":";

    if (rew.xp > 0)
        oss << sSwitch->GetValue(ST_CF_GROUP) << "-" << GetItemIcon(static_cast<uint32>(sSwitch->GetValue(ST_CF_GROUP))) << "-" << rew.xp << ":";

    if (rew.goldCount > 0)
        oss << sSwitch->GetValue(ST_BG_FIXTIME_ENABLE) << "-" << GetItemIcon(static_cast<uint32>(sSwitch->GetValue(ST_BG_FIXTIME_ENABLE))) << "-" << rew.goldCount / GOLD << ":";

    for (auto const& item : rew.ItemDataVec)
        oss << item.itemId << "-" << GetItemIcon(item.itemId) << "-" << item.itemCount << ":";

    return oss.str();
}

uint32 GCAddon::GetItemEntry(std::string itemLink) const
{
    std::string::size_type idx = itemLink.find(":");

    if (idx != std::string::npos)
    {
        std::vector<std::string_view> vec = Acore::Tokenize(itemLink, ':', false);

        if (vec.size() > 2)
            return atoi(std::string(vec[1]).c_str());
    }

    return 0;
}

std::string GCAddon::GetItemLink(Item* item, WorldSession* session) const
{
    if (!item || !session)
        return "";

    int loc_idx = session->GetSessionDbLocaleIndex();
    const ItemTemplate* temp = item->GetTemplate();
    std::string name = temp->Name1;

    if (int32 itemRandPropId = item->GetItemRandomPropertyId())
    {
        char const* suffixText = nullptr;
        if (itemRandPropId < 0)
        {
            if (ItemRandomSuffixEntry const* itemRandEntry = sItemRandomSuffixStore.LookupEntry(-itemRandPropId))
                suffixText = itemRandEntry->Name[loc_idx];
        }
        else
        {
            if (ItemRandomPropertiesEntry const* itemRandEntry = sItemRandomPropertiesStore.LookupEntry(itemRandPropId))
                suffixText = itemRandEntry->Name[loc_idx];
        }

        if (suffixText)
        {
            name += ' ';
            name += suffixText;
        }
    }

    std::ostringstream oss;
    oss << "|c" << std::hex << ItemQualityColors[temp->Quality] << std::dec <<
        "|Hitem:" << temp->ItemId << ":" <<
        item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) << ":" <<
        item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT) << ":" <<
        item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_2) << ":" <<
        item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_3) << ":" <<
        item->GetEnchantmentId(BONUS_ENCHANTMENT_SLOT) << ":" <<
        item->GetItemRandomPropertyId() << ":" << item->GetItemSuffixFactor() << ":" <<
        (item->GetOwner() ? item->GetOwner()->GetLevel() : 0) << "|h[" << name << "]|h|r";

    return oss.str();
}

std::string GCAddon::GetItemIcon(uint32 entry) const
{
    const ItemTemplate* temp = sObjectMgr->GetItemTemplate(entry);
    if (!temp)
        return "";

    if (ItemDisplayInfoEntry const* dispInfo = sItemDisplayInfoStore.LookupEntry(temp->DisplayInfoID))
        return dispInfo->inventoryIcon;

    return "";
}

// ---- 内置 opcode / 数据段 ----
void GCAddon::RegisterFramework()
{
    // 全量刷新: 客户端登录/打开插件时请求, 服务端依次回发全部已注册数据段
    RegisterHandler("GC_C_RELOAD", [this](Player* player, std::string const& /*msg*/) {
        SendAllData(player);
        return true;
    }, "全量刷新");

    RegisterHandler("GC_C_CHECK_REQ_POP", [this](Player* player, std::string const& msg) {
        SendReqCheck(player, atoi(SplitStr(msg, 1).c_str()), true);
        return true;
    }, "需求核对-弹窗");

    RegisterHandler("GC_C_CHECK_REQ_PANEL", [this](Player* player, std::string const& msg) {
        SendReqCheck(player, atoi(SplitStr(msg, 1).c_str()), false);
        return true;
    }, "需求核对-面板");

    // 默认数据段: 需求/奖励模板 (框架内置, 各功能模块追加自己的段)
    RegisterDataSender("REQ", [this](Player* player) { SendReqData(player); });
    RegisterDataSender("REW", [this](Player* player) { SendRewData(player); });
}

// ==================================================================================================
//  接入: PlayerScript 钩子 (不改核心)
// ==================================================================================================
// 旧核心在 ChatHandler::HandleMessagechatOpcode 里直接断 sGCAddon->OnRecv 处理 GC 协议的干净明文包
// (LANG_ADDON 聊天通道, 不涉及任何核心源码改动)。
// 新核心已提供公共 PlayerScript hook: OnPlayerBeforeSendChatMessage(广播前回调), 本模块在此识别
// GC 上行协议: 命中注册的 opcode 即消费消息(清空), 避免其继续进入聊天广播。

class GCAddonPlayerScript : public PlayerScript
{
public:
    GCAddonPlayerScript() : PlayerScript("GCAddonPlayerScript") { }

    void OnPlayerBeforeSendChatMessage(Player* player, uint32& /*type*/, uint32& lang, std::string& msg) override
    {
        if (lang != LANG_ADDON)
            return;

        // 命中已注册的 GC 协议 opcode 则消费掉消息, 避免其继续进入聊天广播
        if (sGCAddon->OnRecv(player, msg))
            msg.clear();
    }
};

void AddSC_zh_framework_gcaddon()
{
    sGCAddon->RegisterFramework();
    new GCAddonPlayerScript();
}