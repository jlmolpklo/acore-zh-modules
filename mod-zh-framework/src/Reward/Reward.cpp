#include "Reward.h"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <sstream>

#include "CharacterCache.h"
#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Mail.h"
#include "MyString.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "Switch.h"
#include "UpdateFields.h"
#include "World.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

namespace
{
    using RewTable = std::unordered_map<uint32, RewTemplate>;

    // ★ 热重载: "原子换指针 + 旧表永不释放" —— 与 base 的 CoreString / Switch 同款。
    //   为什么不用互斥量: `sRew->Rew()` 被**地图线程**在热路径调用(击杀奖励 / 副本结算,
    //   见 CreatureMod:397/407 / AntiFarm:166 / Gift:164), 且读者拿到 `iter->second` 后会在
    //   **锁外**遍历其中的 vector 并回调核心(发物品 / 发邮件 / 学技能) ⇒ 持锁遍历不可行。
    //   双缓冲下读者只做一次 acquire load, 零阻塞; 且旧表永不释放 ⇒ 读者手上的 `iter`
    //   跨越 swap 依然有效。
    std::atomic<RewTable*> g_rewTable{ nullptr };
    std::vector<std::unique_ptr<RewTable>> g_rewGraveyard;
    std::mutex g_rewLoadMutex;

    // 未装载时的兜底空表 —— 保证读者永远拿到有效引用(等价旧实现的"查不到 ⇒ 提示未配置")。
    RewTable const g_rewEmpty;

    // 取当前表引用。**每个函数只取一次**并存入局部名 `RewMap`(遮蔽已删除的同名全局) ——
    // 这样既保证同一次查找的 `find` / `end` 指向同一张表, 又让各函数体**一行都不用改**。
    RewTable const& RewTableRef()
    {
        RewTable const* t = g_rewTable.load(std::memory_order_acquire);
        return t ? *t : g_rewEmpty;
    }
}

// ★ 热重载: 跨文件读者的入口(见 `Reward.h`)。本文件内的读者**不用**它, 直接局部名遮蔽。
std::unordered_map<uint32, RewTemplate> const& Reward::GetTable()
{
    return RewTableRef();
}

void Reward::Load()
{
    std::lock_guard<std::mutex> guard(g_rewLoadMutex);

    g_rewGraveyard.emplace_back(std::make_unique<RewTable>());
    RewTable* table = g_rewGraveyard.back().get();

    // 列序(与线上表 _模板_奖励 一致):
    // 0~8:  奖励模板ID,金币数量,积分数量,经验数量,荣誉点数,竞技点数,斗气点数,技能或光环组,GM命令组
    // 9~28: 物品ID1..物品ID10, 物品数量1..物品数量10
    QueryResult result = WorldDatabase.Query("SELECT 奖励模板ID,金币数量,积分数量,经验数量,荣誉点数,竞技点数,斗气点数,技能或光环组,GM命令组,"
        "物品ID1,物品数量1,物品ID2,物品数量2,物品ID3,物品数量3,物品ID4,物品数量4,物品ID5,物品数量5,"
        "物品ID6,物品数量6,物品ID7,物品数量7,物品ID8,物品数量8,物品ID9,物品数量9,物品ID10,物品数量10"
        " FROM `_模板_奖励`");

    if (!result)
    {
        LOG_INFO("module.zhframework", "Reward: `_模板_奖励` 表不存在或数据为空, 跳过加载");
        // ⚠️ 旧实现在此 `return`(容器已在开头 clear ⇒ 等价于"空表") —— 这里发布一张空表复刻该语义。
        g_rewTable.store(table, std::memory_order_release);
        return;
    }

    do
    {
        Field* fields = result->Fetch();
        uint32 rewId = fields[0].Get<uint32>();
        RewTemplate RewTemp;

        RewTemp.goldCount   = fields[1].Get<uint32>() * GOLD;
        RewTemp.tokenCount  = fields[2].Get<uint32>();
        RewTemp.xp          = fields[3].Get<uint32>();
        RewTemp.hrPoints    = fields[4].Get<uint32>();
        RewTemp.arenaPoints = fields[5].Get<uint32>();
        RewTemp.statPoints  = fields[6].Get<uint32>();

        // 技能或光环组: 正=学习技能, 负=施放光环, # 分隔
        for (std::string const& spellStr : SplitStr(fields[7].Get<std::string>(), "#"))
        {
            int32 spell = int32(std::strtol(spellStr.c_str(), nullptr, 10));
            if (sSpellMgr->GetSpellInfo(uint32(std::abs(spell))))
                RewTemp.SpellDataVec.push_back(spell);
        }

        // GM命令组: "命令$图标$备注#命令$图标$备注"
        for (std::string const& cmdGroup : SplitStr(fields[8].Get<std::string>(), "#"))
        {
            std::vector<std::string> commands = SplitStr(cmdGroup, "$");
            RewCommandTemplate temp;
            if (commands.size() > 0)
                temp.command = commands[0];
            if (commands.size() > 1)
                temp.icon = commands[1];
            if (commands.size() > 2)
                temp.des = commands[2];
            RewTemp.CommandDataVec.push_back(std::move(temp));
        }

        for (size_t i = 0; i < REW_ITEM_MAX; i++)
        {
            uint32 entry = fields[9 + 2 * i].Get<uint32>();
            uint32 count = fields[10 + 2 * i].Get<uint32>();

            if (sObjectMgr->GetItemTemplate(entry) && count > 0)
            {
                RewItemTemplate temp;
                temp.itemId = entry;
                temp.itemCount = count;
                RewTemp.ItemDataVec.push_back(std::move(temp));
            }
        }

        table->insert(std::make_pair(rewId, RewTemp));
    } while (result->NextRow());

    g_rewTable.store(table, std::memory_order_release);

    LOG_INFO("module.zhframework", "Reward: loaded {} reward templates", table->size());
}

void Reward::Rew(Player* player, uint32 rewId, uint32 muilt)
{
    RewTable const& RewMap = RewTableRef();
    if (rewId == 0)
        return;

    std::unordered_map<uint32, RewTemplate>::const_iterator iter = RewMap.find(rewId);
    if (iter == RewMap.end())
    {
        sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, "数据表[_模板_奖励]未正常配置");
        return;
    }

    uint32 xp         = muilt * iter->second.xp;
    uint32 goldCount  = muilt * iter->second.goldCount;
    uint32 tokenCount = muilt * iter->second.tokenCount;
    uint32 hrPoints   = muilt * iter->second.hrPoints;
    uint32 arenaPoints = muilt * iter->second.arenaPoints;
    uint32 statPoints = muilt * iter->second.statPoints;

    // 经验(带升级判断, 超过经验上限等级后不再升级只攒经验)
    if (xp > 0)
    {
        uint32 curXP     = player->GetUInt32Value(PLAYER_XP);
        uint32 nextLvlXP = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
        uint32 newXP     = curXP + xp;
        uint32 maxLvl    = uint32(sWorld->getIntConfig(CONFIG_MAX_PLAYER_LEVEL));
        uint32 xpMaxLv   = uint32(sSwitch->GetValue(ST_XP_MAX_LV));
        uint32 level     = player->GetLevel();
        bool flag        = false;

        while (newXP >= nextLvlXP && level < maxLvl)
        {
            newXP -= nextLvlXP;

            if (level < xpMaxLv)
                player->GiveLevel(uint8(level + 1));
            else
                flag = true;

            level     = player->GetLevel();
            nextLvlXP = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
        }

        if (flag)
            newXP = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);

        player->SetUInt32Value(PLAYER_XP, newXP);

        player->GetSession()->SendAreaTriggerMessage("获得|cFFFFCC00[经验]|r X {}", xp);
    }

    // 金币(ModifyMoney 内部处理金额上限)
    if (goldCount > 0)
    {
        player->ModifyMoney(int32(goldCount));
        player->GetSession()->SendAreaTriggerMessage("获得|cFFFFCC00[金币]|r X {}", goldCount / GOLD);
    }

    // 积分(由积分功能模块注册的在线增减回调处理, 未注册时降级仅记日志)
    if (tokenCount > 0)
    {
        if (m_tokenRewarder)
            m_tokenRewarder(player, int32(tokenCount), true, "[REW]奖励");
        else
            LOG_DEBUG("module.zhframework", "Reward: TokenRewarder 未注册, 跳过在线积分发放 {}", tokenCount);

        player->GetSession()->SendAreaTriggerMessage("获得|cFFFFCC00[{}]|r X {}", sString->GetText(CORE_STR_TYPES(STR_TOKEN)), tokenCount);
    }

    if (hrPoints > 0)
    {
        player->ModifyHonorPoints(int32(hrPoints));
        player->GetSession()->SendAreaTriggerMessage("获得|cFFFFCC00[荣誉]|r X {}", hrPoints);
    }

    if (arenaPoints > 0)
    {
        player->ModifyArenaPoints(int32(arenaPoints));
        player->GetSession()->SendAreaTriggerMessage("获得|cFFFFCC00[竞技点]|r X {}", arenaPoints);
    }

    // 斗气点(养成模块注册回调处理, 未注册降级)
    if (statPoints > 0)
    {
        if (m_statPointsRewarder)
        {
            m_statPointsRewarder(player, int32(statPoints));
            player->GetSession()->SendAreaTriggerMessage("获得|cFFFFCC00[斗气点]|r X {}", statPoints);
        }
        else
            LOG_DEBUG("module.zhframework", "Reward: StatPointsRewarder 未注入, 跳过在线斗气点发放 {}", statPoints);
    }

    for (auto const& item : iter->second.ItemDataVec)
        RewItem(player, item.itemId, item.itemCount);

    // 学习技能(先移除同链旧技能再学)
    for (int32 spellId : iter->second.SpellDataVec)
    {
        if (spellId < 0)
            continue;

        if (!sSpellMgr->GetSpellInfo(uint32(spellId)))
            continue;

        uint32 firstSpellId = sSpellMgr->GetFirstSpellInChain(uint32(spellId));
        for (PlayerSpellMap::const_iterator spellItr = player->GetSpellMap().begin(); spellItr != player->GetSpellMap().end(); ++spellItr)
            if (firstSpellId == sSpellMgr->GetFirstSpellInChain(spellItr->first))
                player->removeSpell(spellItr->first, SPEC_MASK_ALL, false);

        player->learnSpell(uint32(spellId));
    }

    // 施放光环
    for (int32 spellId : iter->second.SpellDataVec)
    {
        if (spellId > 0)
            continue;

        player->CastSpell(player, uint32(std::abs(spellId)), false);
    }

    // GM命令组(由 Command 模块注册执行回调, 未注册降级)
    for (auto const& cmd : iter->second.CommandDataVec)
        if (!cmd.command.empty() && m_cmdRunner)
            m_cmdRunner(player, cmd.command);
}

void Reward::RewItem(Player* player, uint32 itemId, uint32 itemCount)
{
    uint32 count = itemCount;
    uint32 noSpaceForCount = 0;
    ItemPosCountVec dest;
    InventoryResult msg = player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemId, count, &noSpaceForCount);
    if (msg != EQUIP_ERR_OK)
        count -= noSpaceForCount;

    if (count > 0 && !dest.empty())
    {
        Item* item = player->StoreNewItem(dest, itemId, true, Item::GenerateItemRandomPropertyId(itemId));
        if (item)
            player->SendNewItem(item, count, true, false);
    }

    itemCount -= count;

    if (itemCount > 0)
    {
        if (ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(itemId))
        {
            ChatHandler(player->GetSession()).PSendSysMessage("你收到新邮件:{} X {}", sCF->GetItemLink(itemId), itemCount);
            MailSender sender(MAIL_NORMAL, 0, MAIL_STATIONERY_GM);
            MailDraft draft("遗失的物品", "虚空中发现了你遗失的物品，请收好。");
            SQLTransaction trans = CharacterDatabase.BeginTransaction();

            uint32 stack = pProto->Stackable > 0 ? pProto->Stackable : 1;

            while (itemCount > stack)
            {
                if (Item* item = Item::CreateItem(itemId, stack))
                {
                    item->SaveToDB(trans);
                    draft.AddItem(item);
                }
                itemCount -= stack;
            }

            if (Item* item = Item::CreateItem(itemId, itemCount))
            {
                item->SaveToDB(trans);
                draft.AddItem(item);
            }

            draft.SendMailTo(trans, MailReceiver(player->GetGUID().GetCounter()), sender);
            CharacterDatabase.CommitTransaction(trans);
        }
    }
}

void Reward::MailRew(Player* senderPlayer, uint32 receiverGuidLow, uint32 rewId, std::string titleText, std::string content)
{
    RewTable const& RewMap = RewTableRef();
    if (rewId == 0)
        return;

    std::unordered_map<uint32, RewTemplate>::const_iterator iter = RewMap.find(rewId);
    if (iter == RewMap.end())
    {
        sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, "数据表[_模板_奖励]未正常配置");
        return;
    }

    uint32 receiverAccId = sCharacterCache->GetCharacterAccountIdByGuid(ObjectGuid::Create<HighGuid::Player>(receiverGuidLow));
    Player* receiver     = ObjectAccessor::FindPlayerByLowGUID(receiverGuidLow);

    uint32 xp          = iter->second.xp;
    uint32 goldCount   = iter->second.goldCount;
    uint32 tokenCount  = iter->second.tokenCount;
    uint32 hrPoints    = iter->second.hrPoints;
    uint32 arenaPoints = iter->second.arenaPoints;
    uint32 statPoints  = iter->second.statPoints;

    // 积分/斗气点: 在线走在线回调, 离线走离线回调(未注册降级)
    if (tokenCount > 0)
    {
        if (receiver && m_tokenRewarder)
            m_tokenRewarder(receiver, int32(tokenCount), true, "招募奖励");
        else if (m_tokenOfflineRewarder && receiverAccId > 0)
            m_tokenOfflineRewarder(receiverAccId, int32(tokenCount), "招募奖励");
        else
            LOG_DEBUG("module.zhframework", "Reward: TokenRewarder 未注入, 跳过邮件积分发放 {}", tokenCount);
    }

    if (statPoints > 0)
    {
        if (receiver && m_statPointsRewarder)
            m_statPointsRewarder(receiver, int32(statPoints));
        else if (m_statPointsOfflineRewarder)
            m_statPointsOfflineRewarder(receiverGuidLow, int32(statPoints));
        else
            LOG_DEBUG("module.zhframework", "Reward: StatPointsRewarder 未注入, 跳过邮件斗气点发放 {}", statPoints);
    }

    if (hrPoints > 0)
    {
        if (receiver)
            receiver->ModifyHonorPoints(int32(hrPoints));
        else
            CharacterDatabase.DirectExecute("UPDATE characters SET totalHonorPoints = totalHonorPoints + {} WHERE guid = {}", hrPoints, receiverGuidLow);
    }

    if (arenaPoints > 0)
    {
        if (receiver)
            receiver->ModifyArenaPoints(int32(arenaPoints));
        else
            CharacterDatabase.DirectExecute("UPDATE characters SET arenaPoints = arenaPoints + {} WHERE guid = {}", arenaPoints, receiverGuidLow);
    }

    MailSender sender(MAIL_NORMAL, senderPlayer ? senderPlayer->GetGUID().GetCounter() : 0, MAIL_STATIONERY_GM);
    MailDraft draft(titleText, content);
    SQLTransaction trans = CharacterDatabase.BeginTransaction();

    if (goldCount > 0)
    {
        if (receiver)
            receiver->ModifyMoney(int32(goldCount));
        else
            draft.AddMoney(goldCount);
    }

    for (auto const& item : iter->second.ItemDataVec)
    {
        ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(item.itemId);
        uint32 itemCount = item.itemCount;

        if (pProto && itemCount > 0)
        {
            uint32 stack = pProto->Stackable > 0 ? pProto->Stackable : 1;

            while (itemCount > stack)
            {
                if (Item* itemObj = Item::CreateItem(item.itemId, stack))
                {
                    itemObj->SaveToDB(trans);
                    draft.AddItem(itemObj);
                }
                itemCount -= stack;
            }

            if (Item* itemObj = Item::CreateItem(item.itemId, itemCount))
            {
                itemObj->SaveToDB(trans);
                draft.AddItem(itemObj);
            }
        }
    }

    draft.SendMailTo(trans, MailReceiver(receiverGuidLow), sender);
    CharacterDatabase.CommitTransaction(trans);

    if (receiver)
    {
        // 在线收件人: 直接学技能/施放增益, 不再进邮件
        for (int32 spellId : iter->second.SpellDataVec)
        {
            if (spellId < 0)
                continue;

            if (!sSpellMgr->GetSpellInfo(uint32(spellId)))
                continue;

            uint32 firstSpellId = sSpellMgr->GetFirstSpellInChain(uint32(spellId));
            for (PlayerSpellMap::const_iterator spellItr = receiver->GetSpellMap().begin(); spellItr != receiver->GetSpellMap().end(); ++spellItr)
                if (firstSpellId == sSpellMgr->GetFirstSpellInChain(spellItr->first))
                    receiver->removeSpell(spellItr->first, SPEC_MASK_ALL, false);

            receiver->learnSpell(uint32(spellId));
        }

        for (int32 spellId: iter->second.SpellDataVec)
        {
            if (spellId > 0)
                continue;

            receiver->CastSpell(receiver, uint32(std::abs(spellId)), false);
        }

        for (auto const& cmd : iter->second.CommandDataVec)
            if (!cmd.command.empty() && m_cmdRunner)
                m_cmdRunner(receiver, cmd.command);

        receiver->GetSession()->SendAreaTriggerMessage("你收到新邮件:{}", titleText);
    }
}

std::string Reward::GetDescription(uint32 rewId, bool quest)
{
    RewTable const& RewMap = RewTableRef();
    (void)quest;

    std::unordered_map<uint32, RewTemplate>::const_iterator iter = RewMap.find(rewId);
    if (iter == RewMap.end())
        return "";

    RewTemplate const& t = iter->second;
    std::ostringstream oss;

    if (t.xp > 0)
        oss << "    |cFF0000FF[经验]|r x |cFF0000FF" << t.xp << "|r\n";

    if (t.goldCount > 0)
        oss << "    |cFF0000FF[金币]|r x |cFF0000FF" << t.goldCount / GOLD << "|r\n";

    if (t.tokenCount > 0)
        oss << "    |cFF0000FF[" << sString->GetText(CORE_STR_TYPES(STR_TOKEN)) << "]|r x |cFF0000FF" << t.tokenCount << "|r\n";

    if (t.hrPoints > 0)
        oss << "    |cFF0000FF[荣誉]|r x |cFF0000FF" << t.hrPoints << "|r\n";

    if (t.arenaPoints > 0)
        oss << "    |cFF0000FF[竞技点]|r x |cFF0000FF" << t.arenaPoints << "|r\n";

    if (t.statPoints > 0)
        oss << "    |cFF0000FF[斗气点]|r x |cFF0000FF" << t.statPoints << "|r\n";

    for (auto const& item : t.ItemDataVec)
        if (ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(item.itemId))
            oss << "    |cFF0000FF[" << pProto->Name1 << "]|r x |cFF0000FF" << item.itemCount << "|r\n";

    for (int32 spellId : t.SpellDataVec)
    {
        if (spellId < 0)
            continue;

        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(uint32(spellId)))
            oss << "    |cFF0000FF[技能] [" << spellInfo->SpellName[4] << "]|r\n";
    }

    for (int32 spellId : t.SpellDataVec)
    {
        if (spellId > 0)
            continue;

        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(uint32(std::abs(spellId))))
            oss << "    |cFF0000FF[增益] [" << spellInfo->SpellName[4] << "]|r\n";
    }

    for (auto const& cmd : t.CommandDataVec)
        if (!cmd.command.empty())
            oss << "    |cFF0000FF[其他] " << cmd.des << "\n";

    return oss.str();
}

bool Reward::IsExist(uint32 rewId)
{
    RewTable const& RewMap = RewTableRef();
    return RewMap.find(rewId) != RewMap.end();
}

std::string Reward::GetAnounceText(uint32 rewId)
{
    RewTable const& RewMap = RewTableRef();
    std::unordered_map<uint32, RewTemplate>::const_iterator iter = RewMap.find(rewId);
    if (iter == RewMap.end())
        return "";

    RewTemplate const& t = iter->second;
    std::ostringstream oss;

    if (t.goldCount > 0)
        oss << "|cFFFFCC00[金币]|rx|cFFFFCC00" << t.goldCount / GOLD << " ";
    if (t.tokenCount > 0)
        oss << "|cFFFFCC00[" << sString->GetText(CORE_STR_TYPES(STR_TOKEN)) << "]|rx|cFFFFCC00" << t.tokenCount << " ";
    if (t.xp > 0)
        oss << "|cFFFFCC00[经验]|rx|cFFFFCC00" << t.xp << " ";
    if (t.hrPoints > 0)
        oss << "|cFFFFCC00[荣誉]|rx|cFFFFCC00" << t.hrPoints << " ";
    if (t.arenaPoints > 0)
        oss << "|cFFFFCC00[竞技点]|rx|cFFFFCC00" << t.arenaPoints << " ";
    if (t.statPoints > 0)
        oss << "|cFFFFCC00[斗气点]|rx|cFFFFCC00" << t.statPoints << " ";

    for (auto const& item : t.ItemDataVec)
        oss << "" << sCF->GetItemLink(item.itemId) << "x|cFFFFCC00" << item.itemCount << " ";

    for (int32 spellId : t.SpellDataVec)
    {
        if (spellId < 0)
            continue;

        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(uint32(spellId)))
            oss << "已学会技能|cFFFFCC00[" << spellInfo->SpellName[4] << "] ";
    }

    for (int32 spellId : t.SpellDataVec)
    {
        if (spellId > 0)
            continue;

        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(uint32(std::abs(spellId))))
            oss << "获得增益|cFFFFCC00[" << spellInfo->SpellName[4] << "] ";
    }

    oss << "|r";
    return oss.str();
}

void Reward::RegisterTokenRewarder(RewardTokenFn fn)
{
    m_tokenRewarder = std::move(fn);
}

void Reward::RegisterTokenRewarderOffline(RewardTokenOfflineFn fn)
{
    m_tokenOfflineRewarder = std::move(fn);
}

void Reward::RegisterStatPointsRewarder(RewardStatPointsFn fn)
{
    m_statPointsRewarder = std::move(fn);
}

void Reward::RegisterStatPointsRewarderOffline(RewardStatPointsOfflineFn fn)
{
    m_statPointsOfflineRewarder = std::move(fn);
}

void Reward::RegisterCmdRunner(RewCmdRunner fn)
{
    m_cmdRunner = std::move(fn);
}

// --------------------------------------------------------------------------------------------------
// 击杀奖励的法宝值 / 自定义等级值(依赖注入)
//
// 旧核心 `UnitMod/CreatureMod.cpp:181-208` 直调 `sTalisman->AddTalismanValue` /
// `sTalisman->SaveTalisManValue`(同款写法也用于 `sRank->Update`)。新架构里这两个状态由
// 各自的领域模块持有(mod-zh-chars / mod-zh-chars), 而 CreatureMod 在 mod-zh-combat ——
// 领域模块之间禁止互相 #include ⇒ 走本注册表。
//
// 未注册时**静默跳过**: 旧核心这两个功能与 CreatureMod 同属一个编译单元, 必然存在;
// 新架构下模块可被单独禁用(-DDISABLED_AC_MODULES), 回调为空是合法状态, 不能崩。
// --------------------------------------------------------------------------------------------------
void Reward::RegisterKillTalismanValueFn(RewardKillValueFn fn)
{
    m_killTalismanValueFn = std::move(fn);
}

void Reward::RegisterKillRankValueFn(RewardKillValueFn fn)
{
    m_killRankValueFn = std::move(fn);
}

void Reward::AddKillTalismanValue(Player* player, int32 value, bool saveNow)
{
    if (!player || value == 0 || !m_killTalismanValueFn)
        return;

    // 契约上 value 已取绝对值(旧核心正负分支各自调用了 abs); 这里再兜一次,
    // 避免误传负数在 Talisman::AddTalismanValue(uint32) 处被隐式转成巨值。
    if (value < 0)
        value = -value;

    m_killTalismanValueFn(player, value, saveNow);
}

void Reward::AddKillRankValue(Player* player, int32 value, bool saveNow)
{
    if (!player || value == 0 || !m_killRankValueFn)
        return;

    if (value < 0)
        value = -value;

    m_killRankValueFn(player, value, saveNow);
}