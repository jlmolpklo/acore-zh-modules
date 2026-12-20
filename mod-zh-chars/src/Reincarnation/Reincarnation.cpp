#include "Reincarnation.h"

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GossipDef.h"
#include "Log.h"
#include "MainFunc.h"
#include "MyString.h"
#include "Object.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "WorldPacket.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 序位 29 Reincarnation —— 数据层 + 业务层
//
// 与旧核心 Custom/Reincarnation/Reincarnation.cpp 逐函数对应, 只做三类替换:
//   1) player->reincarnationLv              -> 本模块自管 _levels;
//   2) characters.reincarnationLv 列        -> 模块自管角色库表 `_转生`;
//   3) MainFunc 里硬编码的两个 case         -> sMF->RegisterHandler / RegisterSender(见本文件尾)。
// 其它一律照抄 —— 包括"两个分支加的是同一个 gossip 条目"这种看起来冗余但属于旧核心既有行为的写法。
//
// 钩子接入见 ReincarnationHooks.cpp。
// ==================================================================================================

namespace
{
    // 旧核心 GOSSIP_ACTION_INFO_DEF(核心 GossipDef.h 的既有常量, 值 1000)
    constexpr uint32 GOSSIP_ACTION_FIRST = GOSSIP_ACTION_INFO_DEF;
}

// 旧 Reincarnation::Load() —— 世界库表 `__转生`(中文分支即线上真实表名)
void Reincarnation::Load()
{
    std::unordered_map<uint32, ReincarnationTemplate> loaded;

    // 旧核心: SELECT 转生等级,需求模板ID,奖励模板ID,菜单文本 from __转生
    if (QueryResult result = WorldDatabase.Query("SELECT `转生等级`,`需求模板ID`,`奖励模板ID`,`菜单文本` FROM `__转生`"))
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 level = fields[0].Get<uint32>();

            ReincarnationTemplate temp;
            temp.reqId      = fields[1].Get<uint32>();
            temp.rewId      = fields[2].Get<uint32>();
            temp.gossipText = fields[3].Get<std::string>();

            loaded.insert(std::make_pair(level, temp));
        } while (result->NextRow());
    }

    uint32 count = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        _map = std::move(loaded);
        count = uint32(_map.size());
    }

    LOG_INFO("server.loading", ">> 已装载 {} 条转生配置。", count);
}

// 旧 Reincarnation::Load(Player*) —— 登录读角色库
void Reincarnation::OnLogin(Player* player)
{
    if (!player)
        return;

    // 旧核心: SELECT reincarnationLv FROM characters WHERE guid = '%u'
    QueryResult result = CharacterDatabase.Query("SELECT `转生等级` FROM `_转生` WHERE `角色GUID` = {}",
                                                 player->GetGUID().GetCounter());

    std::lock_guard<std::mutex> guard(_mutex);

    // 旧核心是 `if (result) player->reincarnationLv = ...` —— 查不到时保留 Player 构造的 0
    _levels[player->GetGUID()] = result ? result->Fetch()[0].Get<uint32>() : 0;
}

void Reincarnation::OnLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _levels.erase(player->GetGUID());
}

// 旧 Reincarnation::GetMaxLevel()
uint32 Reincarnation::GetMaxLevel() const
{
    std::lock_guard<std::mutex> guard(_mutex);

    uint32 maxLevel = 0;

    if (_map.empty())
        return maxLevel;

    for (auto const& [level, temp] : _map)
    {
        (void)temp;

        if (maxLevel < level)
            maxLevel = level;
    }

    return maxLevel;
}

uint32 Reincarnation::GetLevel(Player* player) const
{
    if (!player)
        return 0;

    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _levels.find(player->GetGUID());
    return itr != _levels.end() ? itr->second : 0;
}

void Reincarnation::SetLevel(Player* player, uint32 level)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _levels[player->GetGUID()] = level;
}

// 旧 Reincarnation::GetGossipText(Player*)
std::string Reincarnation::GetGossipText(Player* player)
{
    if (!player)
        return "";

    std::lock_guard<std::mutex> guard(_mutex);

    auto const lvItr = _levels.find(player->GetGUID());
    uint32 const level = lvItr != _levels.end() ? lvItr->second : 0;

    for (auto const& [cfgLevel, temp] : _map)
        if (level == cfgLevel)
            return temp.gossipText;

    return "";
}

// 旧 Reincarnation::GetParams(Player*, uint32& rewId, uint32& reqId)
void Reincarnation::GetParams(Player* player, uint32& rewId, uint32& reqId)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);

    auto const lvItr = _levels.find(player->GetGUID());
    uint32 const level = lvItr != _levels.end() ? lvItr->second : 0;

    for (auto const& [cfgLevel, temp] : _map)
    {
        if (level + 1 == cfgLevel)
        {
            rewId = temp.rewId;
            reqId = temp.reqId;
        }
    }
}

// 旧 Reincarnation::AddGossip(Player*, Object*)
void Reincarnation::AddGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    // 旧核心从 player->reincarnationLv 取, 新核心从模块自管状态取
    uint32 const level = GetLevel(player);

    if (!_map.empty())
    {
        // 旧核心两个分支加的是**同一个** gossip 条目(等级已满时只少加"点击转生"那条),
        // 看起来冗余, 但是既有行为, 逐字保留。
        if (level >= GetMaxLevel())
        {
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetGossipText(player),
                             SENDER_REINCARNATION, GOSSIP_ACTION_FIRST);
        }
        else
        {
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetGossipText(player),
                             SENDER_REINCARNATION, GOSSIP_ACTION_FIRST);

            uint32 rewId = 0;
            uint32 reqId = 0;
            GetParams(player, rewId, reqId);

            // 旧核心: sString->Format(GetText(STR_REICARNATION_REQ), player->reincarnationLv + 1)
            std::string const text = sString->Format(sString->GetText(CORE_STR_TYPES(STR_REICARNATION_REQ)), level + 1);

            // 旧核心: ADD_GOSSIP_ITEM_EXTENDED(..., sReq->Notice(...), sReq->Golds(reqId), 0)
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, sString->GetText(CORE_STR_TYPES(STR_REICARNATION_CLICK)),
                             SENDER_REINCARNATION, GOSSIP_ACTION_FIRST + 1,
                             sReq->Notice(player, reqId, text, ""), sReq->Golds(reqId), false);
        }
    }

    // 旧核心: obj->ToCreature() ? SEND_GOSSIP_MENU(obj->GetEntry(), ...) : SEND_GOSSIP_MENU(DEFAULT_GOSSIP_MESSAGE, ...)
    if (obj->IsCreature())
        SendGossipMenuFor(player, obj->GetEntry(), obj->GetGUID());
    else
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
}

// 旧 Reincarnation::DoAction(Player*, Object*, uint32 action)
void Reincarnation::DoAction(Player* player, Object* obj, uint32 action)
{
    if (!player)
        return;

    if (action == GOSSIP_ACTION_FIRST)
    {
        AddGossip(player, obj);
    }
    else if (action == GOSSIP_ACTION_FIRST + 1)
    {
        uint32 rewId = 0;
        uint32 reqId = 0;
        GetParams(player, rewId, reqId);

        if (sReq->Check(player, reqId))
        {
            sRew->Rew(player, rewId);
            sReq->Des(player, reqId);

            uint32 level = 0;
            {
                std::lock_guard<std::mutex> guard(_mutex);
                uint32& slot = _levels[player->GetGUID()];
                ++slot;
                level = slot;
            }

            Save(player);

            // 旧核心: sWorld->SendScreenMessage(text) —— 全服广播(CHAT_MSG_RAID_BOSS_EMOTE)
            std::string const text = sString->Format(sString->GetText(CORE_STR_TYPES(STR_REICARNATION_ANNOUNCE)),
                                                     sCF->GetNameLink(player).c_str(), level);
            BroadcastScreenMessage(text);
        }

        CloseGossipMenuFor(player);
    }
}

// 旧 Reincarnation::Save(Player*)
void Reincarnation::Save(Player* player)
{
    if (!player)
        return;

    uint32 level = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        auto const itr = _levels.find(player->GetGUID());
        level = itr != _levels.end() ? itr->second : 0;
    }

    // 旧核心: UPDATE characters SET reincarnationLv = '%u' WHERE guid = '%u'
    // 新核心 `characters` 表没有该列(零核心改动) ⇒ 落到模块自管表。
    // 用 INSERT ... ON DUPLICATE KEY UPDATE 而非裸 UPDATE: 旧核心 UPDATE 的是必然存在的
    // characters 行, 而本模块的表行是登录后按需创建的, 裸 UPDATE 在新角色上会静默不生效。
    CharacterDatabase.Execute("INSERT INTO `_转生` (`角色GUID`, `转生等级`) VALUES ({}, {}) "
                              "ON DUPLICATE KEY UPDATE `转生等级` = {}",
                              player->GetGUID().GetCounter(), level, level);
}

// 旧核心 World::SendScreenMessage(text)(旧 World.cpp:2451) —— 等价复刻:
// 组一个 CHAT_MSG_RAID_BOSS_EMOTE / LANG_UNIVERSAL 的聊天包, 空发送者, 全服广播。
void Reincarnation::BroadcastScreenMessage(std::string const& text)
{
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                 static_cast<WorldObject const*>(nullptr),
                                 static_cast<WorldObject const*>(nullptr), text);
    sWorldSessionMgr->SendGlobalMessage(&data);
}

// 旧 MainFunc.cpp:526 (case MF_REINCARNATION) 与 MainFunc.cpp:335 (case SENDER_REINCARNATION)
void Reincarnation::RegisterToMainFunc()
{
    sMF->RegisterHandler(MF_REINCARNATION, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sReincarnation->AddGossip(pl, obj);
    }, "转生");

    sMF->RegisterSender(SENDER_REINCARNATION, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 action)
    {
        sReincarnation->DoAction(pl, obj, action);
    }, "转生");
}

// 旧核心 Requirement.cpp:538-551 直接读 player->reincarnationLv
void Reincarnation::RegisterToRequirement()
{
    sReq->RegisterReincarnationReader([](Player* player) -> int32
    {
        return int32(sReincarnation->GetLevel(player));
    });
}
