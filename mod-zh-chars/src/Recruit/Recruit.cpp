#include "Recruit.h"

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "Chat.h"
#include "CharacterCache.h"
#include "Common.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "GossipDef.h"
#include "Group.h"
#include "GuildMgr.h"
#include "Item.h"
#include "Log.h"
#include "LootMgr.h"
#include "MainFunc.h"
#include "Map.h"              // GetMap()->GetCreature(判定掉落源是否为"已死生物") —— Player.h 不传递包含它
#include "Object.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Opcodes.h"
#include "Pet.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"   // sWorldSessionMgr(全服广播) —— WorldSession.h **不**传递包含它

// ==================================================================================================
// 序位 37 Recruit —— 招募(师徒 / 伙伴关系)
//
// gossip API 替换(旧宏 -> 新核心函数, 见 src/server/game/AI/ScriptedAI/ScriptedGossip.h):
//   player->ADD_GOSSIP_ITEM(icon, text, sender, action)
//     -> AddGossipItemFor(player, icon, text, sender, action)
//   player->ADD_GOSSIP_ITEM_EXTENDED(icon, text, sender, action, box, money, coded)
//     -> AddGossipItemFor(player, icon, text, sender, action, box, money, coded)
//   player->SEND_GOSSIP_MENU(textId, guid)      -> SendGossipMenuFor(player, textId, guid)
//   player->CLOSE_GOSSIP_MENU()                 -> CloseGossipMenuFor(player)
//   player->PlayerTalkClass->ClearMenus()       -> ClearGossipMenuFor(player)
//   player->PlayerTalkClass->GetGossipMenu().SetMenuId(MENU_ID)  保持不变
//
// 状态替换:
//   player->recruiterGUIDLow          -> _pendingRecruiter(一次性令牌)
//   sWorld->GetGlobalPlayerData(low)  -> sCharacterCache->GetCharacterCacheByGuid(...)
//   sWorld->GetGlobalPlayerGUID(name) -> sCharacterCache->GetCharacterGuidByName(name)
//   MAKE_NEW_GUID(low,0,HIGHGUID_PLAYER) -> ObjectGuid::Create<HighGuid::Player>(low)
//   ObjectAccessor::FindPlayerInOrOutOfWorld(guid) -> ObjectAccessor::FindPlayerByLowGUID(low)
//   player->GetGUIDLow()              -> player->GetGUID().GetCounter()
//   player->SetLevel(lv, true)        -> player->GiveLevel(uint8(lv))
//   sWorld->SendScreenMessage(text)   -> BroadcastScreenMessage(text)(见本文件尾)
//   CharacterDatabase.DirectPExecute  -> CharacterDatabase.Execute(Acore::StringFormat(...))
//
// 详细的三段式留痕(旧行为 / 修复 / 影响面)见 modules/mod-zh-chars/features.txt 的序位 37 节。
// ==================================================================================================

namespace
{
    // "确认招募"这个 gossip 条目的 sender。
    // 旧核心没有这个常量 —— 它靠 `MiscHandler.cpp:112` 的 **menuId 早派发**驱动假面板,
    // 新架构改为真实 gossip 菜单, 由 RecruitHooks 的 `OnPlayerGossipSelect` 按
    // `menu_id == RECRUIT_MENU_ID` 判定; sender 仅作标识。
    // 取值避开 6000-6006(旧 sender)与 4001 / 7777(framework 已注册的 sender)。
    constexpr uint32 SENDER_RECRUIT_ACCEPT = 6010;

    // 旧 `World::SendScreenMessage`(World.cpp:... )的等价实现:
    //   ChatHandler::BuildChatPacket(CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL, NULL, target, text)
    //   + SendGlobalMessage
    // 与 Reincarnation::BroadcastScreenMessage 用的是同一手法(同一批次的既有先例)。
    // 注意**不要**改用 sCF->SendMsGToAll(): 那个发的是 AreaTriggerMessage(type=0)或
    // SMSG_NOTIFICATION(type!=0), 与旧核心"屏幕中央大号表情文字"不是同一种呈现。
    void BroadcastScreenMessage(std::string const& text)
    {
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                     static_cast<WorldObject const*>(nullptr),
                                     static_cast<WorldObject const*>(nullptr), text);
        sWorldSessionMgr->SendGlobalMessage(&data);
    }
}

// ==================================================================================================
// 数据加载
// ==================================================================================================
void Recruit::Load()
{
    // ---- 1) 角色库: 招募关系(存量表 character_recruit, 见本文件尾"数据表决策") ----
    std::vector<RecruitTemplate> loadedInfo;

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `recruiterGUID`, `friendGUID`, `friendPlayedTime`, "
            "`timeRewarded1`, `timeRewarded2`, `timeRewarded3` FROM `character_recruit`"))
    {
        do
        {
            Field* fields = result->Fetch();

            RecruitTemplate temp;
            temp.recruiterGUIDLow  = fields[0].Get<uint32>();
            temp.friendGUIDLow     = fields[1].Get<uint32>();
            temp.friendPlayedTime  = fields[2].Get<uint32>();
            temp.timeRewarded1     = fields[3].Get<bool>();
            temp.timeRewarded2     = fields[4].Get<bool>();
            temp.timeRewarded3     = fields[5].Get<bool>();
            loadedInfo.push_back(temp);
        } while (result->NextRow());
    }
    else
    {
        // ⚠️ 更正(2026-09-22): 本分支**只在"表存在但 0 行"时才会走到** ——
        //   旧注释写的"走到这个分支 = 模块 SQL 没导入"是**错的**: 表不存在时
        //   `MySQLConnection::_Query` 在 `mysql_query` 失败后调 `_HandleMySQLErrno`,
        //   `ER_NO_SUCH_TABLE` 落到 `case ER_NO_SUCH_TABLE`(MySQLConnection.cpp:628-635)
        //   ⇒ **LOG_FATAL + ABORT() 直接终止进程** ⇒ worldserver 起不来, 根本走不到这里。
        //   ⇒ 本表**必须存在**(DDL 已并入 `mod_zh_chars_characters.sql` 的「存量表」段)。
        //   (同仓另有 12 处同类降级文案写着"未找到 `X`" —— 2026-09-22 已**全部**改为
        //    ">> `X` 表内无数据, ...", 并就地补了同样的更正注释。)
        LOG_INFO("server.loading", ">> `character_recruit` 表内无数据, 序位 37 的招募关系不生效。");
    }

    // ---- 2) 世界库: 招募 / 解除招募配置 ----
    // 旧核心是 `sWorld->getBoolConfig(CONFIG_ZHCN_DB) ? 中文 : 英文` 双分支;
    //   线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 采用**中文分支**(线上真实表名/列名), 沿用、零迁移。
    //   英文表 `_recruit` 不迁移(与序位 29/36 的处理一致)。
    std::vector<RecruitOrDissTemplate> loadedOrDiss;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `招募需求模板ID`, `招募者奖励模板ID`, `被招募者奖励模板ID`, "
            "`招募者解除招募需求模板ID`, `被招募者解除招募需求模板ID`, `招募数量上限`, "
            "`是否允许跨阵营招募`, `被招募者立即提升等级`, "
            "`招募者获取奖励累计时间1`, `招募者获取奖励模板ID1`, "
            "`招募者获取奖励累计时间2`, `招募者获取奖励模板ID2`, "
            "`招募者获取奖励累计时间3`, `招募者获取奖励模板ID3` FROM `__招募`"))
    {
        do
        {
            Field* fields = result->Fetch();

            RecruitOrDissTemplate temp;
            temp.recruitReqId    = fields[0].Get<uint32>();
            temp.rewId1          = fields[1].Get<uint32>();
            temp.rewId2          = fields[2].Get<uint32>();
            temp.disReqId1       = fields[3].Get<uint32>();
            temp.disReqId2       = fields[4].Get<uint32>();
            temp.playersLimit    = fields[5].Get<uint32>();
            temp.crossFaction    = fields[6].Get<uint32>();
            temp.insLevel        = fields[7].Get<uint32>();
            temp.timeForRew1     = fields[8].Get<uint32>();
            temp.timeForRewId1   = fields[9].Get<uint32>();
            temp.timeForRew2     = fields[10].Get<uint32>();
            temp.timeForRewId2   = fields[11].Get<uint32>();
            temp.timeForRew3     = fields[12].Get<uint32>();
            temp.timeForRewId3   = fields[13].Get<uint32>();
            loadedOrDiss.push_back(temp);
        } while (result->NextRow());
    }

    // ---- 3) 世界库: 掉落共享配置 ----
    std::unordered_map<uint32, RucruitLootShareTemplate> loadedLoot;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `物品ID`, `共享数量上限`, `共享几率`, `被招募者同时获取奖励几率`, "
            "`被招募者同时获取奖励物品上限` FROM `__招募_掉落共享`"))
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 const entry = fields[0].Get<uint32>();

            RucruitLootShareTemplate temp;
            temp.shareCountLimit  = fields[1].Get<uint32>();
            temp.shareChance      = fields[2].Get<float>();
            temp.rewChanceOnShare = fields[3].Get<float>();
            temp.rewCountLimit    = fields[4].Get<uint32>();
            loadedLoot.emplace(entry, temp);
        } while (result->NextRow());
    }

    size_t const infoCount = loadedInfo.size();

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        // 旧核心是三个容器各自 clear() 后逐条 insert ⇒ 重载时整表替换(等价于 swap)。
        _info.swap(loadedInfo);
        _orDissVec.swap(loadedOrDiss);
        _lootMap.swap(loadedLoot);
    }

    LOG_INFO("modules.mod-zh-chars", "招募: 装载招募关系 {} 条 / 招募配置 {} 条 / 掉落共享 {} 条",
             infoCount, loadedOrDiss.size(), loadedLoot.size());
}

// ==================================================================================================
// 查询
// ==================================================================================================
bool Recruit::IsRecruited(Player* player)
{
    if (!player)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 const friendGUIDLow = player->GetGUID().GetCounter();

    for (RecruitTemplate const& row : _info)
        if (friendGUIDLow == row.friendGUIDLow)
            return true;

    return false;
}

bool Recruit::IsRecruitYourRecruiter(uint32 recruiterGUIDLow, uint32 friendGUIDLow)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    // 旧核心的双层循环逐字保留 —— 内层其实只依赖外层命中与否, 与 j 无关。
    // 保持原结构便于与旧核心对照(行为完全相同)。
    for (size_t i = 0; i < _info.size(); i++)
    {
        if (friendGUIDLow == _info[i].recruiterGUIDLow)
        {
            for (size_t j = 0; j < _info.size(); j++)
            {
                if (recruiterGUIDLow == _info[i].friendGUIDLow)
                    return false;
            }
        }
    }

    return true;
}

uint32 Recruit::GetFriendAmount(Player* recruiter)
{
    if (!recruiter)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 const recruiterGUIDLow = recruiter->GetGUID().GetCounter();
    uint32 friendAmount = 0;

    for (RecruitTemplate const& row : _info)
        if (recruiterGUIDLow == row.recruiterGUIDLow)
            ++friendAmount;

    return friendAmount;
}

CharacterCacheEntry const* Recruit::GetRecruiterData(Player* player)
{
    if (!player)
        return nullptr;

    uint32 recruiterGUIDLow = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        uint32 const friendGUIDLow = player->GetGUID().GetCounter();

        for (RecruitTemplate const& row : _info)
        {
            if (row.friendGUIDLow == friendGUIDLow)
            {
                recruiterGUIDLow = row.recruiterGUIDLow;
                break;
            }
        }
    }

    // 旧核心: `sWorld->GetGlobalPlayerData(recruiterGUIDLow)`。
    //   recruiterGUIDLow == 0 时 GetCharacterCacheByGuid(空 GUID) 同样返回 nullptr ⇒ 等价。
    return sCharacterCache->GetCharacterCacheByGuid(
        ObjectGuid::Create<HighGuid::Player>(recruiterGUIDLow));
}

void Recruit::GetFriendsDataList(std::vector<CharacterCacheEntry const*>& friendsDataList, Player* player)
{
    friendsDataList.clear();

    if (!player)
        return;

    std::vector<uint32> friendGuidLows;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        uint32 const recruiterGUIDLow = player->GetGUID().GetCounter();

        for (RecruitTemplate const& row : _info)
            if (row.recruiterGUIDLow == recruiterGUIDLow)
                friendGuidLows.push_back(row.friendGUIDLow);
    }

    // 锁外查缓存(CharacterCache 有自己的锁, 不要嵌套在 _mutex 里做外部查询)。
    for (uint32 const friendGUIDLow : friendGuidLows)
    {
        if (CharacterCacheEntry const* friendPlayerData =
                sCharacterCache->GetCharacterCacheByGuid(ObjectGuid::Create<HighGuid::Player>(friendGUIDLow)))
        {
            friendsDataList.push_back(friendPlayerData);
        }
    }
}

// ==================================================================================================
// 假面板 PopMsg —— 重构为真实 gossip 菜单
//
// 旧核心手搓 SMSG_GOSSIP_MESSAGE:
//     data << uint64(player->GetGUID());   // 载具 GUID = 玩家自己
//     data << uint32(menuId);              // 8000
//     data << uint32(1);                   // titleTextId = 1
//     data << uint32(1);                   // 选项数 = 1
//     data << uint32(1) << uint8(1) << uint8(0) << uint32(0) << "公告" << text;
//                                          // index / icon / coded / boxMoney / Message / BoxMessage
// 它靠 `MiscHandler.cpp:112` 的 menuId 早派发生效; 新核心没有该派发点。
// 本实现改为真实 gossip 菜单, 但**字段归属逐字照抄**(Message="公告"、BoxMessage=text,
// coded=false、boxMoney=0、titleTextId=1), 不改动客户端呈现。
// ==================================================================================================
void Recruit::PopMsg(Player* player, uint32 menuId, std::string text)
{
    if (!player)
        return;

    ClearGossipMenuFor(player);

    // ① menuId 显式写入 GossipMenu —— 核心 `guid.IsPlayer()` 分支要求
    //    `guid == _player->GetGUID() && menuId == GetGossipMenu().GetMenuId()`(MiscHandler.cpp:147);
    // ② 载具 GUID 仍写玩家自己 ⇒ 该分支通过后落到 else
    //    -> `sScriptMgr->OnPlayerGossipSelect(_player, menuId, sender, action)`;
    // ③ 回执由 RecruitHooks.cpp 的 PlayerScript::OnPlayerGossipSelect 转回 RecruitAcceptOrCancel。
    player->PlayerTalkClass->GetGossipMenu().SetMenuId(menuId);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "公告", SENDER_RECRUIT_ACCEPT, GOSSIP_ACTION_INFO_DEF,
                     text, 0, false);

    player->PlayerTalkClass->SendGossipMenu(1, player->GetGUID());
}

// ==================================================================================================
// 确认招募
//
// ★ 与旧核心的差异: "谁在招募我"从 Player 字段改成了**一次性令牌** _pendingRecruiter。
//   旧核心的假面板可被同一个 CMSG_GOSSIP_SELECT_OPTION 反复发送而重复执行整套确认流程
//   (见 Recruit.h 的刻意偏离 (d)); 本实现在此**消费即 erase**, 重放时找不到令牌直接返回。
// ==================================================================================================
bool Recruit::RecruitAcceptOrCancel(Player* player, uint32 menuId)
{
    if (menuId != RECRUIT_MENU_ID)
        return false;

    // ★ 刻意偏离 (b): 旧核心在判空之前就先解引用了 player(取 player->recruiterGUIDLow)。
    if (!player)
        return true;

    uint32 recruiterGUIDLow = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        auto itr = _pendingRecruiter.find(player->GetGUID());

        if (itr != _pendingRecruiter.end())
        {
            recruiterGUIDLow = itr->second;
            _pendingRecruiter.erase(itr);      // ★ 刻意偏离 (d): 一次性令牌, 消费即失效
        }
    }

    if (!recruiterGUIDLow)
        return true;                            // 没有待确认的招募(含重放) ⇒ 什么都不做

    Player* recruiter = ObjectAccessor::FindPlayerByLowGUID(recruiterGUIDLow);

    if (recruiter)
    {
        sReq->Des(recruiter, GetRecReqId());
        sRew->Rew(recruiter, GetRewId1());
        sRew->Rew(player, GetRewId2());

        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);

            RecruitTemplate recruitTemp;

            // ★ 刻意偏离 (c): 旧核心只赋前两个字段, 其余四个是未初始化读(UB)。
            //    尤其 friendPlayedTime 会被 OnLogin 当基线, 脏值会让玩家登录时连收三封奖励邮件。
            recruitTemp.recruiterGUIDLow = recruiterGUIDLow;
            recruitTemp.friendGUIDLow    = player->GetGUID().GetCounter();
            recruitTemp.friendPlayedTime = 0;
            recruitTemp.timeRewarded1    = false;
            recruitTemp.timeRewarded2    = false;
            recruitTemp.timeRewarded3    = false;

            _info.push_back(recruitTemp);
        }

        if (UpdateRecruitDB(recruiterGUIDLow, player->GetGUID().GetCounter()))
        {
            if (player->GetLevel() < GetInsLevel())
            {
                // 等价升级 (g): 旧 `SetLevel(GetInsLevel(), true)`; 新核心无 SetLevel。
                player->GiveLevel(uint8(GetInsLevel()));
            }
        }

        std::ostringstream oss;
        oss << "|cFFFF1717[招募系统]|r大道无情人有情，[招募者]|cFF0177EC" << sCF->GetNameLink(recruiter)
            << "|r与|cFF0177EC" << sCF->GetNameLink(player) << "|r建立伙伴关系";
        BroadcastScreenMessage(oss.str());

        sCF->CompleteQuest(recruiter, 30003);
    }

    return true;
}

bool Recruit::UpdateRecruitDB(uint32 recruiterGUIDLow, uint32 friendGUIDLow)
{
    Player* recruiter = ObjectAccessor::FindPlayerByLowGUID(recruiterGUIDLow);
    Player* pFriend   = ObjectAccessor::FindPlayerByLowGUID(friendGUIDLow);

    if (!pFriend || !recruiter)
        return false;

    // 旧核心: CharacterDatabase.DirectPExecute("INSERT INTO character_recruit(...) VALUES('%s','%s','%u','%u','%u')")
    // 保留旧行为: **不做幂等**(见 Recruit.h 的"保留旧行为"一节)。
    CharacterDatabase.Execute(Acore::StringFormat(
        "INSERT INTO `character_recruit` (`recruiter`, `friend`, `recruiterGUID`, `friendGUID`, `friendPlayedTime`) "
        "VALUES ('{}', '{}', {}, {}, {})",
        recruiter->GetName(), pFriend->GetName(), recruiterGUIDLow, friendGUIDLow, pFriend->GetTotalPlayedTime()));

    return true;
}

void Recruit::DismissRecruit(uint32 recruiterGUIDLow, uint32 friendGUIDLow)
{
    CharacterDatabase.Execute(Acore::StringFormat(
        "DELETE FROM `character_recruit` WHERE `recruiterGUID` = {} AND `friendGUID` = {}",
        recruiterGUIDLow, friendGUIDLow));

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (std::vector<RecruitTemplate>::iterator itr = _info.begin(); itr != _info.end();)
    {
        if (itr->friendGUIDLow == friendGUIDLow && itr->recruiterGUIDLow == recruiterGUIDLow)
            itr = _info.erase(itr);
        else
            ++itr;
    }
}

// ==================================================================================================
// 共享掉落物品
//
// 旧调用点: Player.cpp:26328(Player::StoreLootItem, 紧跟在 SendNewItem 之后)。
// 新落点:   PlayerScript::OnPlayerLootItem(Player.cpp:13917, 同样紧跟在 SendNewItem 之后)。
//
// ⚠️ 注意 `recruiterItemCount` 在旧核心里**只是"是否触发共享"的开关**, 真正给招募者的数量是
//    `recruiterItemCount`; 而 `followerItemCount` 才是"被招募者额外奖励"。逐字保留。
// ==================================================================================================
void Recruit::RecruitItemReward(Player* player, Item* newItem, uint32 count)
{
    if (!player || !newItem)
        return;

    uint32 const entry = newItem->GetEntry();
    uint32 recruiterItemCount = 0;
    uint32 followerItemCount = 0;

    GetItemCount(entry, count, recruiterItemCount, followerItemCount);

    if (!recruiterItemCount)
        return;

    CharacterCacheEntry const* recruiterPlayerData = GetRecruiterData(player);

    if (!recruiterPlayerData)
        return;

    Player* recruiter = ObjectAccessor::FindPlayerByLowGUID(recruiterPlayerData->Guid.GetCounter());

    if (recruiter)
    {
        std::string const itemlink = sCF->GetItemLink(entry);

        ChatHandler(recruiter->GetSession()).PSendSysMessage(
            "|cFFFF1717[招募系统]|r你获得|cFF0177EC{}|r的共享掉落{} X {}",
            sCF->GetNameLink(player), itemlink, recruiterItemCount);
        recruiter->AddItem(entry, recruiterItemCount);

        if (followerItemCount)
        {
            player->AddItem(entry, followerItemCount);
            ChatHandler(player->GetSession()).PSendSysMessage(
                "|cFFFF1717[招募系统]|r|cFF0177EC{}|r获得你的共享掉落{} X {}，并且你获得额外奖励{} X {}",
                sCF->GetNameLink(recruiter), itemlink, recruiterItemCount, itemlink, followerItemCount);
        }
    }
}

// ==================================================================================================
// 共享金币
//
// 旧调用点: LootHandler.cpp:188/204(HandleLootMoneyOpcode)与 :384/400(HandleLootMoneyFarOpcode,
//           新核心已把 far 变体并入同一个处理器 ⇒ 不再有第二份拷贝)。
// 新落点:   PlayerScript::OnPlayerBeforeLootMoney(Player*, Loot*)(LootHandler.cpp:199)。
//
// ★ 为什么不用 `LootScript::OnLootMoney(Player*, uint32 gold)`(LootHandler.cpp:273):
//   它给的是**掉落总额**、且拿不到 `Loot*` ⇒ 无法还原"每人份额", 组队时招募者会多拿。
//   `OnPlayerBeforeLootMoney` 是**唯一同时拿到 `Loot*` 与"尚未清零的总额"**的钩子:
//   它排在 `loot->NotifyMoneyRemoved()`(:200)与 `loot->gold = 0`(:275)之前,
//   并且**只触发一次**(排在组队分支之前 —— 组队时成员各自 `ModifyMoney` 不会再触发它)。
// ==================================================================================================

// 把核心给的"掉落总额"还原成"拾取者本人实际到手的那一份"。
// 判据**逐字对齐** `WorldSession::HandleLootMoneyOpcode`(src/server/game/Handlers/LootHandler.cpp:188-269):
//     shareMoney && player->GetGroup()  ⇒  goldPerPlayer = loot->gold / playersNear.size()
//     否则                              ⇒  loot->gold
//
// `shareMoney` 是该处理器里的**局部变量**, 钩子看不到 ⇒ 用等价判据还原:
//   核心只在"掉落源是**生物**、且该生物**已死**"时才让 shareMoney 保持 true
//   (LootHandler.cpp:169-179 —— 拾取活着的生物=偷窃 ⇒ false; 物品容器 / 尸体骨头 / GameObject
//    走别的 case ⇒ false)。
//     · 拾取活着的生物(偷窃)         ⇒ 本判据 `!IsAlive()` ⇒ false  ✓
//     · 拾取物品容器(箱子 / 锁盒)    ⇒ sourceWorldObjectGUID 不是生物 ⇒ false  ✓
//     · 拾取玩家尸体骨头 / GameObject ⇒ 同上 ⇒ false  ✓
//   判据取 `loot->sourceWorldObjectGUID` —— 它在 `Creature::AddToWorld` 里被写成生物自己的 GUID
//   (src/server/game/Entities/Creature/Creature.cpp:331), 而物品容器 / 骨头 / GameObject 都不写这个字段。
//
// ⚠️ 人数统计必须用**新核心**的 `Player::IsAtLootRewardDistance`(Player.h:2144), 而不是旧核心的
//    `IsAtGroupRewardDistance` —— 因为核心分钱时用的就是前者(LootHandler.cpp:212);
//    我们要复刻的是"拾取者实际到手多少", 口径必须与核心一致。
// ⚠️ 核心在 `playersNear.size() == 0` 时会**除以零**(UB); 本实现加 `playersNear` 守卫, 退回总额。
// ⚠️ [已知差异 A'] 核心在 `PLAYER_FLAGS_NO_PLAY_TIME` 时于 :197 提前 return, **连钩子都不触发**
//    ⇒ 受限账号拾取时旧核心仍会共享、本实现不会(见 Recruit.h 文件头)。
void Recruit::RecruitLootMoney(Player* player, Loot* loot)
{
    if (!player || !loot)
        return;

    uint32 count = loot->gold;

    Group* group = player->GetGroup();

    if (group && loot->sourceWorldObjectGUID.IsAnyTypeCreature())
    {
        Creature* lootSource = player->GetMap()->GetCreature(loot->sourceWorldObjectGUID);

        // "掉落源是已死生物" ⇔ 核心的 shareMoney == true(此时才会按人头均分)
        if (lootSource && !lootSource->IsAlive())
        {
            uint32 playersNear = 0;

            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                if (Player* member = itr->GetSource())
                {
                    if (player->IsAtLootRewardDistance(member))
                        ++playersNear;
                }
            }

            if (playersNear)
                count /= playersNear;
        }
    }

    RecruitMoneyReward(player, count);
}

// ==================================================================================================
// 共享金币(发放)
// ==================================================================================================
void Recruit::RecruitMoneyReward(Player* player, uint32 count)
{
    if (!player)
        return;

    uint32 recruiterItemCount = 0;
    uint32 followerItemCount = 0;

    // 伪物品 ID 0 = 金币(见 __招募_掉落共享 的 `物品ID` 列)。
    GetItemCount(0, count, recruiterItemCount, followerItemCount);

    if (!recruiterItemCount)
        return;

    CharacterCacheEntry const* recruiterPlayerData = GetRecruiterData(player);

    if (!recruiterPlayerData)
        return;

    Player* recruiter = ObjectAccessor::FindPlayerByLowGUID(recruiterPlayerData->Guid.GetCounter());

    if (recruiter)
    {
        recruiter->ModifyMoney(int32(count));

        WorldPacket data(SMSG_LOOT_MONEY_NOTIFY, 4 + 1);
        data << uint32(count);
        data << uint8(1);
        recruiter->SendDirectMessage(&data);
    }
}

// ==================================================================================================
// 共享经验
//
// 旧调用点: Player.cpp:592(KillRewarder::_RewardPlayer, 击杀经验)
//           Player.cpp:8021(Player::RewardHonor 里"战场荣誉折算经验")
// 新落点:   PlayerScript::OnPlayerGiveXP(..., uint8 xpSource), 按 xpSource 收窄触发面
//           (只认 XPSOURCE_KILL / XPSOURCE_BATTLEGROUND, 见 RecruitHooks.cpp)。
// ==================================================================================================
void Recruit::RecruitXPReward(Player* player, uint32 xp, Unit* victim, float groupRate, Group* group)
{
    if (!player)
        return;

    uint32 recruiterItemCount = 0;
    uint32 followerItemCount = 0;

    // 伪物品 ID 2 = 经验。
    GetItemCount(2, xp, recruiterItemCount, followerItemCount);

    if (!recruiterItemCount)
        return;

    CharacterCacheEntry const* recruiterPlayerData = GetRecruiterData(player);

    if (!recruiterPlayerData)
        return;

    Player* recruiter = ObjectAccessor::FindPlayerByLowGUID(recruiterPlayerData->Guid.GetCounter());

    if (recruiter)
    {
        recruiter->GiveXP(xp, victim, groupRate);

        if (Pet* pet = recruiter->GetPet())
            pet->GivePetXP(group ? xp / 2 : xp);
    }
}

// ==================================================================================================
// 共享荣誉
//
// 旧调用点: Player.cpp:8007(Player::RewardHonor, 紧跟在 ModifyHonorPoints 之后)。
// [已知差异 B] 新核心**没有任何钩子**能拿到"本次获得的荣誉值"
//   (Player::RewardHonor 体内只有 OnPlayerVictimRewardBefore/After, 且后者的 honor_f 是
//    除以 groupsize / 乘光环 / 乘 RATE_HONOR **之前**的原始值, 且只在"击杀玩家"分支触发)
//   ⇒ 本序位**没有调用点**。保留实现与 public 接口, 备将来有钩子或命令批次时直接接线。
//   影响: `__招募_掉落共享` 里 `物品ID = 1` 那一行不生效。
// ==================================================================================================
void Recruit::RecruitHonorReward(Player* player, uint32 honor)
{
    if (!player)
        return;

    uint32 recruiterItemCount = 0;
    uint32 followerItemCount = 0;

    // 伪物品 ID 1 = 荣誉。
    GetItemCount(1, honor, recruiterItemCount, followerItemCount);

    if (!recruiterItemCount)
        return;

    CharacterCacheEntry const* recruiterPlayerData = GetRecruiterData(player);

    if (!recruiterPlayerData)
        return;

    Player* recruiter = ObjectAccessor::FindPlayerByLowGUID(recruiterPlayerData->Guid.GetCounter());

    if (recruiter)
    {
        recruiter->ModifyHonorPoints(int32(honor));
        recruiter->ApplyModUInt32Value(PLAYER_FIELD_TODAY_CONTRIBUTION, int32(honor), true);
    }
}

// ==================================================================================================
// 共享概率与数量(旧核心逐字保留)
//
// `shareChance` / `rewChanceOnShare` 是**百分数**, 用 `frand(0, 100) <= x` 判定
// (注意旧核心用的是 `<=` 而不是 `<`, 即 100 分制下多出一个整点的命中机会 —— 照抄)。
// ==================================================================================================
void Recruit::GetItemCount(uint32 entry, uint32 itemCount, uint32& recruiterItemCount, uint32& followerItemCount)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    std::unordered_map<uint32, RucruitLootShareTemplate>::iterator iter = _lootMap.find(entry);

    if (iter != _lootMap.end())
    {
        if (frand(0, 100) <= iter->second.shareChance)
        {
            recruiterItemCount = std::min(itemCount, iter->second.shareCountLimit);

            if (frand(0, 100) <= iter->second.rewChanceOnShare)
                followerItemCount = std::min(itemCount, iter->second.rewCountLimit);
        }
    }
}

// ==================================================================================================
// 传送支援
// ==================================================================================================
void Recruit::RecruitTelePort(Player* player, uint32 targetGUIDLow)
{
    if (!player)
        return;

    if (Player* target = ObjectAccessor::FindPlayerByLowGUID(targetGUIDLow))
    {
        if (target->InBattleground())
        {
            ChatHandler(player->GetSession()).SendNotification(std::string_view("传送失败，目标在战场中！"));
            return;
        }

        if (target->GetMap()->IsDungeon())
        {
            ChatHandler(player->GetSession()).SendNotification(std::string_view("传送失败，目标在副本中！"));
            return;
        }

        player->TeleportTo(target->GetWorldLocation());
    }
    else
    {
        ChatHandler(player->GetSession()).SendNotification(std::string_view("传送目标不在线！"));
    }
}

// ==================================================================================================
// 14 个配置读取器(旧核心逐字保留: 只读 _orDissVec[0], 空表一律返回 0 / false)
// ==================================================================================================
uint32 Recruit::GetRecReqId()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].recruitReqId;

    return 0;
}

uint32 Recruit::GetRewId1()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].rewId1;

    return 0;
}

uint32 Recruit::GetRewId2()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].rewId2;

    return 0;
}

uint32 Recruit::GetDissReqId1()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].disReqId1;

    return 0;
}

uint32 Recruit::GetDissReqId2()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].disReqId2;

    return 0;
}

uint32 Recruit::GetPlayersLimit()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].playersLimit;

    return 0;
}

bool Recruit::CrossFaction()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].crossFaction != 0;

    return false;
}

uint32 Recruit::GetInsLevel()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].insLevel;

    return 0;
}

uint32 Recruit::GetTimeForRew1()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].timeForRew1;

    return 0;
}

uint32 Recruit::GetTimeForRewId1()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].timeForRewId1;

    return 0;
}

uint32 Recruit::GetTimeForRew2()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].timeForRew2;

    return 0;
}

uint32 Recruit::GetTimeForRewId2()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].timeForRewId2;

    return 0;
}

uint32 Recruit::GetTimeForRew3()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].timeForRew3;

    return 0;
}

uint32 Recruit::GetTimeForRewId3()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    if (!_orDissVec.empty())
        return _orDissVec[0].timeForRewId3;

    return 0;
}

// ==================================================================================================
// 标记"该阶段的招募奖励已发"
//
// ⚠️ 拼写沿用旧核心(`UpdateHasRewad`), 逐字保留便于与旧核心逐行对照。
// 注意旧核心的 UPDATE **只按 friendGUID 过滤**(没有 recruiterGUID) ⇒ 同一个人只可能有一条
// 招募关系(IsRecruited 已保证), 语义上等价, 照抄。
// ==================================================================================================
void Recruit::UpdateHasRewad(Player* player, uint32 flag)
{
    if (!player)
        return;

    uint32 const friendGUIDLow = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (RecruitTemplate& row : _info)
    {
        if (row.friendGUIDLow != friendGUIDLow)
            continue;

        ChatHandler(player->GetSession()).SendNotification(std::string_view("|cFFFF1717[招募系统]|r招募你的人已获得奖励"));

        switch (flag)
        {
            case 1:
                CharacterDatabase.Execute(Acore::StringFormat(
                    "UPDATE `character_recruit` SET `timeRewarded1` = 1 WHERE `friendGUID` = {}", friendGUIDLow));
                row.timeRewarded1 = true;
                break;
            case 2:
                CharacterDatabase.Execute(Acore::StringFormat(
                    "UPDATE `character_recruit` SET `timeRewarded2` = 1 WHERE `friendGUID` = {}", friendGUIDLow));
                row.timeRewarded2 = true;
                break;
            case 3:
                CharacterDatabase.Execute(Acore::StringFormat(
                    "UPDATE `character_recruit` SET `timeRewarded3` = 1 WHERE `friendGUID` = {}", friendGUIDLow));
                row.timeRewarded3 = true;
                break;
            default:
                break;
        }
    }
}

// ==================================================================================================
// 状态生命周期: 登录 / 登出
// ==================================================================================================
void Recruit::OnLogin(Player* player)
{
    if (!player)
        return;

    // 防御: 上次会话若非正常登出, 令牌可能残留(ObjectGuid 会被复用)⇒ 登录时先清一次。
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        _pendingRecruiter.erase(player->GetGUID());
    }

    // 旧核心 `RecruitPlayerScript::OnLogin`:
    //   先要求"招募者能在缓存里查到", 再从 RecruitInfo 取该玩家那一行。
    if (!GetRecruiterData(player))
        return;

    uint32 playedTime     = 0;
    bool   hasReward1     = false;
    bool   hasReward2     = false;
    bool   hasReward3     = false;
    uint32 recruiterGUIDLow = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        RecruitTemplate row;

        if (!GetRecruitRow(player->GetGUID().GetCounter(), row))
            return;

        playedTime       = row.friendPlayedTime;
        hasReward1       = row.timeRewarded1;
        hasReward2       = row.timeRewarded2;
        hasReward3       = row.timeRewarded3;
        recruiterGUIDLow = row.recruiterGUIDLow;
    }

    uint32 const totalPlayedTime = player->GetTotalPlayedTime();

    // 三段"按累计游戏时长补发招募奖励邮件"(旧核心逐字)。
    // 邮件正文里的 `player->GetName()` 是**被招募者自己**的名字(旧核心如此, 看起来像笔误,
    // 但属"保留旧行为"范畴, 不顺手改)。第三段的 `"n\n"` 也是旧核心的笔误, 同样保留。
    if (!hasReward1 && (totalPlayedTime - playedTime > GetTimeForRew1()) && (GetTimeForRew1() > 0))
    {
        UpdateHasRewad(player, 1);

        std::ostringstream oss;
        oss << "\n\n这是来自玩家[|cFFFF1717" << player->GetName() << "|r]的第一次招募奖励"
            << "\n\n祝你在艾泽拉斯的冒险之旅充满乐趣！";
        sRew->MailRew(player, recruiterGUIDLow, GetTimeForRewId1(), "招募奖励(一)", oss.str());
    }

    if (!hasReward2 && (totalPlayedTime - playedTime > GetTimeForRew2()) && (GetTimeForRew2() > 0))
    {
        UpdateHasRewad(player, 2);

        std::ostringstream oss;
        oss << "\n\n这是来自玩家[|cFFFF1717" << player->GetName() << "|r]的第二次招募奖励"
            << "\n\n祝你在艾泽拉斯的冒险之旅充满乐趣！";
        sRew->MailRew(player, recruiterGUIDLow, GetTimeForRewId2(), "招募奖励(二)", oss.str());
    }

    if (!hasReward3 && (totalPlayedTime - playedTime > GetTimeForRew3()) && (GetTimeForRew3() > 0))
    {
        UpdateHasRewad(player, 3);

        std::ostringstream oss;
        oss << "n\n这是来自玩家[|cFFFF1717" << player->GetName() << "|r]的第三次招募奖励"
            << "\n\n祝你在艾泽拉斯的冒险之旅充满乐趣！";
        sRew->MailRew(player, recruiterGUIDLow, GetTimeForRewId3(), "招募奖励(三)", oss.str());
    }
}

void Recruit::OnLogout(Player* player)
{
    if (!player)
        return;

    // 旧核心把"待确认的招募者"放在 Player 字段上, 对象销毁即消失;
    // 新架构是模块全局容器 ⇒ 必须显式 erase, 否则 ObjectGuid 复用会造成串味。
    std::lock_guard<std::recursive_mutex> guard(_mutex);
    _pendingRecruiter.erase(player->GetGUID());
}

// ==================================================================================================
// gossip 菜单: 主菜单 / 子菜单
// ==================================================================================================
void Recruit::AddMainMenu(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    // 旧核心在这 4 条之后自己 SEND_GOSSIP_MENU; 新架构下 framework 的
    // `MainFunc::DoAction` 第 6 步已经发过一次菜单, 这里追加 4 条后必须**再发一次**,
    // 客户端以最后一个包为准 —— 与旧核心"两次 SEND_GOSSIP_MENU"的行为一致。
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "招募新的伙伴", SENDER_RECRUIT_NEW,
                     GOSSIP_ACTION_INFO_DEF, "", 0, true);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "解除招募关系", SENDER_RECRUIT_CHAR_DISS_LIST,
                     GOSSIP_ACTION_INFO_DEF);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "查看招募信息", SENDER_RECRUIT_CHAR_INFO_LIST,
                     GOSSIP_ACTION_INFO_DEF);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "支援在线伙伴", SENDER_RECRUIT_CHAR_TELE_LIST,
                     GOSSIP_ACTION_INFO_DEF);

    if (obj->IsCreature())
        SendGossipMenuFor(player, obj->GetEntry(), obj->GetGUID());
    else
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
}

bool Recruit::AddSubMenuOrDoAction(Player* player, Object* obj, uint32 sender, uint32 action)
{
    if (!player || !obj)
        return false;

    ClearGossipMenuFor(player);

    switch (sender)
    {
        case SENDER_RECRUIT_CHAR_INFO_LIST:
        {
            // 等价简化 (f): 旧核心在这段里连调 4 次 GetRecruiterData(player), 结果相同。
            if (CharacterCacheEntry const* recruiterData = GetRecruiterData(player))
            {
                std::ostringstream oss;

                if (ObjectAccessor::FindPlayerByLowGUID(recruiterData->Guid.GetCounter()))
                    oss << "[|cFF0177EC在线|r]";
                else
                    oss << "[|cFFFF1717离线|r]";

                oss << "|cFFFF1717";
                oss << recruiterData->Name;
                oss << "|r";
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_RECRUIT_CHAR_INFO,
                                 recruiterData->Guid.GetCounter());
            }

            std::vector<CharacterCacheEntry const*> friendsDataList;
            GetFriendsDataList(friendsDataList, player);

            for (size_t i = 0; i < friendsDataList.size(); i++)
            {
                std::ostringstream oss;

                if (ObjectAccessor::FindPlayerByLowGUID(friendsDataList[i]->Guid.GetCounter()))
                    oss << "[|cFF0177EC在线|r]";
                else
                    oss << "[|cFFFF1717离线|r]";

                oss << "|cFF0177EC";
                oss << friendsDataList[i]->Name;
                oss << "|r";
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_RECRUIT_CHAR_INFO,
                                 friendsDataList[i]->Guid.GetCounter());
            }

            SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
        }
        break;

        case SENDER_RECRUIT_CHAR_INFO:
        {
            // 旧核心: `sWorld->GetGlobalPlayerData(action)`, action = 目标 guidLow。
            // 保留旧行为: 本分支**不重发菜单**(旧核心如此)⇒ 客户端看不到这条信息。
            CharacterCacheEntry const* playerData = sCharacterCache->GetCharacterCacheByGuid(
                ObjectGuid::Create<HighGuid::Player>(action));

            if (playerData)
            {
                std::ostringstream oss;
                oss << "名字：" << playerData->Name << "\n";
                oss << "等级 :" << uint32(playerData->Level) << "\n";
                oss << "公会 :" << sGuildMgr->GetGuildNameById(uint32(playerData->GuildId)) << "\n";
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_RECRUIT_CHAR_INFO, action);
            }
        }
        break;

        case SENDER_RECRUIT_CHAR_DISS_LIST:
        {
            if (CharacterCacheEntry const* recruiterData = GetRecruiterData(player))
            {
                std::ostringstream oss;

                if (ObjectAccessor::FindPlayerByLowGUID(recruiterData->Guid.GetCounter()))
                    oss << "[|cFF0177EC在线|r]";
                else
                    oss << "[|cFFFF1717离线|r]";

                oss << "|cFFFF1717";
                oss << recruiterData->Name;
                oss << "|r";
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_RECRUIT_CHAR_DISMISS, 0,
                                 sReq->Notice(player, GetDissReqId2(), "移除", "招募关系"),
                                 sReq->Golds(GetDissReqId2()), false);
            }

            std::vector<CharacterCacheEntry const*> friendsDataList;
            GetFriendsDataList(friendsDataList, player);

            for (size_t i = 0; i < friendsDataList.size(); i++)
            {
                std::ostringstream oss;

                if (ObjectAccessor::FindPlayerByLowGUID(friendsDataList[i]->Guid.GetCounter()))
                    oss << "[|cFF0177EC在线|r]";
                else
                    oss << "[|cFFFF1717离线|r]";

                oss << "|cFF0177EC";
                oss << friendsDataList[i]->Name;
                oss << "|r";

                AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_RECRUIT_CHAR_DISMISS,
                                 friendsDataList[i]->Guid.GetCounter(),
                                 sReq->Notice(player, GetDissReqId1(), "移除", "招募关系"),
                                 sReq->Golds(GetDissReqId1()), false);
            }

            SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
        }
        break;

        case SENDER_RECRUIT_CHAR_DISMISS:
        {
            if (action == 0)
            {
                if (sReq->Check(player, GetDissReqId2()))
                {
                    sReq->Des(player, GetDissReqId2());

                    // ★ 刻意偏离 (a): 旧核心在此**不判空**就取 ->guidLow
                    //   ⇒ 招募者角色已被删除时空指针解引用。
                    if (CharacterCacheEntry const* recruiterData = GetRecruiterData(player))
                        DismissRecruit(recruiterData->Guid.GetCounter(), player->GetGUID().GetCounter());
                }
            }
            else
            {
                if (sReq->Check(player, GetDissReqId1()))
                {
                    sReq->Des(player, GetDissReqId1());
                    DismissRecruit(player->GetGUID().GetCounter(), action);
                }
            }

            CloseGossipMenuFor(player);
        }
        break;

        case SENDER_RECRUIT_CHAR_TELE_LIST:
        {
            if (CharacterCacheEntry const* recruiterData = GetRecruiterData(player))
            {
                if (ObjectAccessor::FindPlayerByLowGUID(recruiterData->Guid.GetCounter()))
                {
                    std::ostringstream oss;
                    oss << "[|cFF0177EC在线|r]";
                    oss << "|cFFFF1717";
                    oss << recruiterData->Name;
                    oss << "|r";
                    AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_RECRUIT_TELE,
                                     recruiterData->Guid.GetCounter());
                }
            }

            std::vector<CharacterCacheEntry const*> friendsDataList;
            GetFriendsDataList(friendsDataList, player);

            for (size_t i = 0; i < friendsDataList.size(); i++)
            {
                if (ObjectAccessor::FindPlayerByLowGUID(friendsDataList[i]->Guid.GetCounter()))
                {
                    std::ostringstream oss;
                    oss << "[|cFF0177EC在线|r]";
                    oss << "|cFF0177EC";
                    oss << friendsDataList[i]->Name;
                    oss << "|r";
                    AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), SENDER_RECRUIT_TELE,
                                     friendsDataList[i]->Guid.GetCounter());
                }
            }

            SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
        }
        break;

        case SENDER_RECRUIT_TELE:
        {
            RecruitTelePort(player, action);
            CloseGossipMenuFor(player);
        }
        break;

        default:
            return false;
    }

    return true;
}

// ==================================================================================================
// 招募新伙伴(输入框回调)
//
// 旧调用点: MainFunc.cpp:642/683/722(`if (sRecruit->RecruitFriend(player, sender, code)) return;`)。
// 新落点:   MainFunc 的 code 注册表 -> RecruitHooks 的 On*GossipSelectCode -> 本函数。
// ==================================================================================================
bool Recruit::RecruitFriend(Player* player, uint32 sender, char const* name)
{
    if (sender != SENDER_RECRUIT_NEW)
        return false;

    if (!player || !name)
        return true;

    ClearGossipMenuFor(player);

    if (!*name)
        return true;

    CloseGossipMenuFor(player);

    std::string pName = name;

    if (!normalizePlayerName(pName))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r输出的名字有误");
        return true;
    }

    // 旧核心: `sWorld->GetGlobalPlayerGUID(pName)` -> CharacterCache 的等价接口。
    uint32 const guidLow = sCharacterCache->GetCharacterGuidByName(pName).GetCounter();

    if (!guidLow)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r招募的玩家不存在");
        return true;
    }

    Player* pFriend = ObjectAccessor::FindPlayerByLowGUID(guidLow);

    if (!pFriend)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r招募的玩家不在线");
        return true;
    }

    // 等价简化 (h): 旧核心用 strcmp(ip1.c_str(), ip2.c_str()) == 0。
    std::string const& ip1 = pFriend->GetSession()->GetRemoteAddress();
    std::string const& ip2 = player->GetSession()->GetRemoteAddress();

    if (ip1 == ip2 && player->GetSession()->GetSecurity() < SEC_ADMINISTRATOR)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r同一IP的玩家不能招募");
        return true;
    }

    if (!CrossFaction() && player->GetTeamId() != pFriend->GetTeamId())
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r只能招募同一阵营玩家");
        return true;
    }

    if (IsRecruited(pFriend))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r|cFF0177EC{}|r已被招募",
                                                          sCF->GetNameLink(pFriend));
        return true;
    }

    if (GetFriendAmount(player) >= GetPlayersLimit())
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r你不能招募更多玩家");
        return true;
    }

    if (!IsRecruitYourRecruiter(player->GetGUID().GetCounter(), pFriend->GetGUID().GetCounter()))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r你不能招募你的招募者");
        return true;
    }

    if (!sReq->Check(player, GetRecReqId()))
        return true;

    // 旧核心: `pFriend->recruiterGUIDLow = player->GetGUIDLow();`
    // 新架构: 记成一次性令牌(由 PopMsg 的确认框消费, 见 RecruitAcceptOrCancel)。
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        _pendingRecruiter[pFriend->GetGUID()] = player->GetGUID().GetCounter();
    }

    std::ostringstream oss;
    oss << "|cFF0177EC";
    oss << sCF->GetNameLink(player);
    oss << "|r正在招募你";
    PopMsg(pFriend, RECRUIT_MENU_ID, oss.str());

    ChatHandler(player->GetSession()).PSendSysMessage("|cFFFF1717[招募系统]|r向|cFF0177EC{}|r发送招募申请成功！",
                                                      sCF->GetNameLink(pFriend));

    return true;
}

// ==================================================================================================
// 注册到 framework 的 MainFunc
//
// 旧核心的 7 个调用点(逐条对应):
//   MainFunc.cpp:517      `case MF_RECRUIT: sRecruit->AddMainMenu(pl, obj);`
//   MainFunc.cpp:626/665/705  item / creature / gameobject 的 gossip 选择
//                             `if (sRecruit->AddSubMenuOrDoAction(player, obj, sender, action)) return;`
//   MainFunc.cpp:642/683/722  同一三处的输入框分支
//                             `if (sRecruit->RecruitFriend(player, sender, code)) return;`
// 新架构下按 sender 各注册一次即可 —— 载体的 obj 由 framework 原样传回, 不再需要三个载体各写一遍。
// ==================================================================================================
void Recruit::RegisterToMainFunc()
{
    sMF->RegisterHandler(MF_RECRUIT, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sRecruit->AddMainMenu(pl, obj);
    }, "招募");

    auto const subMenuHandler = [](Player* pl, Object* obj, uint32 sender, uint32 action)
    {
        sRecruit->AddSubMenuOrDoAction(pl, obj, sender, action);
    };

    sMF->RegisterSender(SENDER_RECRUIT_CHAR_INFO_LIST, subMenuHandler, "招募");
    sMF->RegisterSender(SENDER_RECRUIT_CHAR_DISS_LIST, subMenuHandler, "招募");
    sMF->RegisterSender(SENDER_RECRUIT_CHAR_TELE_LIST, subMenuHandler, "招募");
    sMF->RegisterSender(SENDER_RECRUIT_CHAR_INFO,      subMenuHandler, "招募");
    sMF->RegisterSender(SENDER_RECRUIT_CHAR_DISMISS,   subMenuHandler, "招募");
    sMF->RegisterSender(SENDER_RECRUIT_TELE,           subMenuHandler, "招募");

    // 输入框(sender = SENDER_RECRUIT_NEW)。framework 的三个 All*Script::On*GossipSelectCode
    // 是空实现, 其注释明确写着"输入框类子功能 (兑换码/招募/彩票等) 由对应领域模块自行注册接管"
    // ⇒ 本序位补上 MainFunc 的 code 注册表(MFCodeHandler)并在此注册。
    sMF->RegisterCodeSender(SENDER_RECRUIT_NEW,
                            [](Player* pl, Object* /*obj*/, uint32 sender, uint32 /*action*/, char const* code)
    {
        sRecruit->RecruitFriend(pl, sender, code);
    }, "招募");
}

// ==================================================================================================
// 数据表决策(与 sql/base 的"序位 37"节一一对应)
//
//   A) `__招募`(世界库, 14 列)与 `__招募_掉落共享`(世界库, 5 列)
//      —— **沿用中文表名 + 中文列名 = 线上真实表名, 零迁移、不 DROP**。
//      依据: 旧 Load() 是 `sWorld->getBoolConfig(CONFIG_ZHCN_DB) ? 中文 : 英文` 双分支,
//            线上跑中文侧。英文表 `_recruit` / `_recruit_lootshare` 不迁移。
//      内容 = 运营手工配置(需求模板 / 奖励模板 / 数量上限 / 概率), **无法由 dump 复原**
//            ⇒ 只写 `CREATE TABLE IF NOT EXISTS`。
//      ⚠️ `__招募_掉落共享`.`物品ID` 不是真的物品 ID, 而是**伪条目**:
//            0 = 金币, 1 = 荣誉, 2 = 经验, 其余 = 真实物品 entry。
//            (旧 RecruitMoneyReward 传 0 / RecruitHonorReward 传 1 / RecruitXPReward 传 2。)
//
//   B) `character_recruit`(角色库, 8 列)
//      —— 旧核心遗留的**存量表**, 线上真实存在(旧核心有三处活代码在写它:
//            INSERT / DELETE / UPDATE timeRewardedN, 且重置指令 CustomCommand.cpp:701 会
//            `TRUNCATE character_recruit`), 但:
//              · 源码里**没有** CONFIG_ZHCN_DB 中文分支 ⇒ 线上表名**本来就是英文**,
//                硬改成中文名会建出一张空表、线上数据读不到且不报错(铁律 8 的例外段);
//              · 全仓(含旧核心 data/sql)**搜不到任何 DDL** ⇒ 不知道线上真实主键/列类型。
//      ⇒ 本模块**沿用英文原名**(零迁移), DDL 由本模块 SQL `mod_zh_chars_characters.sql` 提供
//        —— 2026-09-21 由"登记 verify_exempt 不建表"改判为**建表**(原因: 全新安装开服必报 [1146])。
//      ⚠️ 那份 DDL **不是权威结构**(列名 100% 由代码反推, 主键为推测); 线上环境请优先用
//        旧核心库 dump 覆盖 —— 线上已存在该表时 `CREATE TABLE IF NOT EXISTS` 是空操作。
//
//   C) 本序位**0 段迁移**: 两张世界库表沿用中文名(无需改名), 角色库表沿用英文名(无需改名)。
// ==================================================================================================
