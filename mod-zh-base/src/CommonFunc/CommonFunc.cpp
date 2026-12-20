#include "CommonFunc.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ranges>
#include <sstream>

#include "AchievementMgr.h"
#include "Chat.h"
#include "Common.h"
#include "DBCStores.h"
#include "Group.h"
#include "InstanceSaveMgr.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Mail.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "Random.h"
#include "SharedDefines.h"
#include "Switch.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

bool CommonFunc::IsInclude(uint32 mask, uint32 totalMask)
{
    return (totalMask & mask) == mask;
}

// 弹窗（仅负责封包，事件处理下放到各功能模块）
void CommonFunc::SendAcceptOrCancel(Player* player, uint32 id, std::string text, bool quest)
{
    if (quest)
    {
        WorldPacket data(SMSG_QUEST_CONFIRM_ACCEPT, (4 + text.size() + 8));
        data << uint32(id);
        data << text;
        data << uint64(player->GetGUID().GetRawValue());
        player->GetSession()->SendPacket(&data);
        return;
    }

    WorldPacket data(SMSG_GOSSIP_MESSAGE, 100);
    data << uint64(player->GetGUID().GetRawValue());
    data << uint32(id);
    data << uint32(1);
    data << uint32(1);
    data << uint32(1);
    data << uint8(1);
    data << uint8(0);
    data << uint32(0);
    data << "";
    data << text;
    player->GetSession()->SendPacket(&data);
}

// 播放声音
void CommonFunc::PlayCustomSound(uint32 soundId)
{
    if (!sSoundEntriesStore.LookupEntry(soundId))
    {
        return;
    }

    WorldPacket data(SMSG_PLAY_SOUND, 4);
    data << uint32(soundId);
    sWorldSessionMgr->SendGlobalMessage(&data);
}

void CommonFunc::CompleteQuest(Player* player, uint32 questId)
{
    Quest const* quest = sObjectMgr->GetQuestTemplate(questId);
    if (quest && player->GetQuestStatus(questId) == QUEST_STATUS_INCOMPLETE)
    {
        player->CompleteQuest(questId);
    }
}

// 物品图标
std::string CommonFunc::GetItemIcon(uint32 entry, uint32 width, uint32 height, int x, int y)
{
    std::ostringstream ss;
    ss << "|TInterface";
    const ItemTemplate* temp = sObjectMgr->GetItemTemplate(entry);
    const ItemDisplayInfoEntry* dispInfo = nullptr;
    if (temp)
    {
        dispInfo = sItemDisplayInfoStore.LookupEntry(temp->DisplayInfoID);
        if (dispInfo)
        {
            ss << "/ICONS/" << dispInfo->inventoryIcon;
        }
    }
    if (!dispInfo)
    {
        ss << "/InventoryItems/WoWUnknownItem01";
    }
    ss << ":" << width << ":" << height << ":" << x << ":" << y << "|t";
    return ss.str();
}

// 中立接缝 (8): 物品图标的**唯一实现**(见 CommonFunc.h 文件上方说明)。
// 纯查表, 不碰任何模块状态 ⇒ 不加锁, 可从任何线程调用。
// ⚠️ 与上面的 `GetItemIcon` 的区别: 本函数返回**裸图标名**(不带 `|T...|t` 富文本包装),
//    且兜底串由调用方给 —— 抽奖/法宝要的是裸名。
std::string CommonFunc::GetItemInventoryIcon(uint32 entry, std::string const& fallback) const
{
    ItemTemplate const* temp = sObjectMgr->GetItemTemplate(entry);
    if (!temp)
        return fallback;

    ItemDisplayInfoEntry const* info = sItemDisplayInfoStore.LookupEntry(temp->DisplayInfoID);
    if (!info)
        return fallback;

    return info->inventoryIcon;
}

// 物品链接（带随机附魔后缀）
std::string CommonFunc::GetItemLink(Item* item, WorldSession* session)
{
    const ItemTemplate* temp = item->GetTemplate();
    std::string name = temp->Name1;

    if (int32 itemRandPropId = item->GetItemRandomPropertyId())
    {
        char const* suffixText = nullptr;
        if (itemRandPropId < 0)
        {
            if (ItemRandomSuffixEntry const* itemRandEntry = sItemRandomSuffixStore.LookupEntry(-itemRandPropId))
            {
                suffixText = itemRandEntry->Name[session->GetSessionDbLocaleIndex()];
            }
        }
        else
        {
            if (ItemRandomPropertiesEntry const* itemRandEntry = sItemRandomPropertiesStore.LookupEntry(itemRandPropId))
            {
                suffixText = itemRandEntry->Name[session->GetSessionDbLocaleIndex()];
            }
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

// 物品链接（按 entry）
std::string CommonFunc::GetItemLink(uint32 entry)
{
    const ItemTemplate* temp = sObjectMgr->GetItemTemplate(entry);
    if (!temp)
    {
        return "";
    }

    std::ostringstream oss;
    oss << "|c" << std::hex << ItemQualityColors[temp->Quality] << std::dec <<
        "|Hitem:" << entry << ":0:0:0:0:0:0:0:0:0|h[" << temp->Name1 << "]|h|r";
    return oss.str();
}

// 成就点数
uint32 CommonFunc::GetAchievementPoints(Player* player)
{
    uint32 points = 0;
    for (auto const& [achievementId, _] : player->GetAchievementMgr()->GetCompletedAchievements())
    {
        if (AchievementEntry const* ach = sAchievementStore.LookupEntry(achievementId))
        {
            points += ach->points;
        }
    }
    return points;
}

// 队伍奖励（各模块注册 RewardHandler 后生效）
void CommonFunc::GroupReward(Player* player, uint32 rewardTemplateId, uint32 chance)
{
    if (!m_rewardHandler)
    {
        return;
    }

    Group* grp = player->GetGroup();
    if (!grp)
    {
        if (urand(1, 100) <= chance)
        {
            m_rewardHandler(player, rewardTemplateId);
        }
        return;
    }

    for (GroupReference* itr = grp->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        if (Player* member = itr->GetSource())
        {
            if (member->GetDistance(player) > 75.0f)
            {
                continue;
            }

            if (urand(1, 100) <= chance)
            {
                m_rewardHandler(member, rewardTemplateId);
            }
        }
    }
}

// additem 背包满时发邮件
void CommonFunc::AddOrMailItem(Player* player, uint32 itemId, uint32 count)
{
    if (player->AddItem(itemId, count))
    {
        return;
    }

    if (Item* item = Item::CreateItem(itemId, count, player))
    {
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        item->SaveToDB(trans);

        MailDraft draft("背包已满", "背包已满，物品已通过邮件退回。");
        draft.AddItem(item);
        draft.SendMailTo(trans, MailReceiver(player), MailSender(player), MAIL_CHECK_MASK_NONE);
        CharacterDatabase.CommitTransaction(trans);
    }
}

void CommonFunc::SetSpeed(Player* player, float multi)
{
    player->SetSpeed(MOVE_WALK, multi, true);
    player->SetSpeed(MOVE_RUN, multi, true);
    player->SetSpeed(MOVE_SWIM, multi, true);
    player->SetSpeed(MOVE_FLIGHT, multi, true);
}

void CommonFunc::SendMsGToAll(std::string const& str, uint32 type)
{
    for (auto const& [_, session] : sWorldSessionMgr->GetAllSessions())
    {
        Player* player = session ? session->GetPlayer() : nullptr;
        if (!player)
        {
            continue;
        }

        if (type == 0)
        {
            player->GetSession()->SendAreaTriggerMessage(str);
        }
        else
        {
            WorldPacket data(SMSG_NOTIFICATION, (str.size() + 1));
            data << str;
            player->SendDirectMessage(&data);
        }
    }
}

// 旧 `sWorld->SendScreenMessage(text)` 的等价实现(见 CommonFunc.h 的说明)。
// 手法与 `Reincarnation::BroadcastScreenMessage`(Reincarnation.cpp:284) 逐字一致:
// 用 `CHAT_MSG_RAID_BOSS_EMOTE` 走 `SendGlobalMessage`, 呈现为"屏幕中央大号表情文字"。
void CommonFunc::BroadcastScreenMessage(std::string const& text) const
{
    WorldPacket data;
    ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                 static_cast<WorldObject const*>(nullptr),
                                 static_cast<WorldObject const*>(nullptr), text);
    sWorldSessionMgr->SendGlobalMessage(&data);
}

// 种族文本与图标
void CommonFunc::GetRace(Player* player, std::string& race, std::string& raceIcon, bool fakeplayer, uint8 fakerace, uint8 gender)
{
    uint8 player_race = fakeplayer ? fakerace : player->getRace();
    uint8 player_gender = fakeplayer ? gender : player->getGender();

    switch (player_race)
    {
    case RACE_BLOODELF:
        race = "|cFFFF1717[血精灵]|r";
        raceIcon = (player_gender == GENDER_MALE) ?
            "|TInterface/ICONS/Achievement_Character_Bloodelf_Male:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Bloodelf_Female:14:14:0:-2|t";
        break;
    case RACE_DRAENEI:
        race = "|cFF0177EC[德莱尼]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Draenei_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Draenei_Male:14:14:0:-2|t";
        break;
    case RACE_DWARF:
        race = "|cFF0177EC[矮人]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Dwarf_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Dwarf_Male:14:14:0:-2|t";
        break;
    case RACE_GNOME:
        race = "|cFF0177EC[侏儒]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Gnome_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Gnome_Male:14:14:0:-2|t";
        break;
    case RACE_HUMAN:
        race = "|cFF0177EC[人类]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Human_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Human_Male:14:14:0:-2|t";
        break;
    case RACE_NIGHTELF:
        race = "|cFF0177EC[暗夜精灵]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Nightelf_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Nightelf_Male:14:14:0:-2|t";
        break;
    case RACE_ORC:
        race = "|cFFFF1717[兽人]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Orc_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Orc_Male:14:14:0:-2|t";
        break;
    case RACE_TAUREN:
        race = "|cFFFF1717[牛头人]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Tauren_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Tauren_Male:14:14:0:-2|t";
        break;
    case RACE_TROLL:
        race = "|cFFFF1717[巨魔]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Troll_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Troll_Male:14:14:0:-2|t";
        break;
    case RACE_UNDEAD_PLAYER:
        race = "|cFFFF1717[亡灵]|r";
        raceIcon = (player_gender == GENDER_FEMALE) ?
            "|TInterface/ICONS/Achievement_Character_Undead_Female:14:14:0:-2|t" :
            "|TInterface/ICONS/Achievement_Character_Undead_Male:14:14:0:-2|t";
        break;
    default:
        break;
    }
}

// 职业图标
void CommonFunc::GetClass(Player* player, std::string& _class, std::string& classIcon, bool fakeplayer, uint8 fakeclass)
{
    uint8 player_class = fakeplayer ? fakeclass : player->getClass();

    switch (player_class)
    {
    case CLASS_DEATH_KNIGHT:
        classIcon = "|TInterface\\ICONS\\Spell_Deathknight_ClassIcon:14:14:0:-2|t";
        _class = "|cffC41F3B[死亡骑士]|r";
        break;
    case CLASS_DRUID:
        classIcon = "|TInterface\\ICONS\\Ability_Druid_Maul:14:14:0:-2|t";
        _class = "|cffFF7D0A[德鲁伊]|r";
        break;
    case CLASS_HUNTER:
        classIcon = "|TInterface\\ICONS\\INV_Weapon_Bow_07:14:14:0:-2|t";
        _class = "|cffABD473[猎人]|r";
        break;
    case CLASS_MAGE:
        classIcon = "|TInterface\\ICONS\\INV_Staff_13:14:14:0:-2|t";
        _class = "|cff69CCF0[法师]|r";
        break;
    case CLASS_PALADIN:
        classIcon = "|TInterface\\ICONS\\INV_Hammer_01:14:14:0:-2|t";
        _class = "|cffF58CBA[圣骑士]|r";
        break;
    case CLASS_PRIEST:
        classIcon = "|TInterface\\ICONS\\INV_Staff_30:14:14:0:-2|t";
        _class = "|cffFFFFFF[牧师]|r";
        break;
    case CLASS_ROGUE:
        classIcon = "|TInterface\\ICONS\\INV_ThrowingKnife_04:14:14:0:-2|t";
        _class = "|cffFFF569[盗贼]|r";
        break;
    case CLASS_SHAMAN:
        classIcon = "|TInterface\\ICONS\\Spell_Shaman_ClassIcon:14:14:0:-2|t";
        _class = "|cff0070DE[萨满祭司]|r";
        break;
    case CLASS_WARLOCK:
        classIcon = "|TInterface\\ICONS\\Spell_Warlock_Corruption:14:14:0:-2|t";
        _class = "|cff9482C9[术士]|r";
        break;
    case CLASS_WARRIOR:
        classIcon = "|TInterface\\ICONS\\INV_Sword_27.png:14:14:0:-2|t";
        _class = "|cffC79C6E[战士]|r";
        break;
    default:
        break;
    }
}

std::string CommonFunc::GetNameLink(Player* player)
{
    std::string name = player->GetName();
    return "|Hplayer:" + name + "|h[" + name + "]|h";
}

void CommonFunc::GetNameLink(Player* player, std::string& nameLink, std::string& nameLinkWithColor, bool fakeplayer, uint8 fakeclass, std::string fakename)
{
    std::string color = "";

    uint8 player_class = fakeplayer ? fakeclass : player->getClass();

    switch (player_class)
    {
    case CLASS_WARRIOR:     color = "|cFFC79C6E"; break;
    case CLASS_PALADIN:     color = "|cFFF58CBA"; break;
    case CLASS_HUNTER:      color = "|cFFABD473"; break;
    case CLASS_ROGUE:       color = "|cFFFFF569"; break;
    case CLASS_PRIEST:      color = "|cFFFFFFFF"; break;
    case CLASS_DEATH_KNIGHT: color = "|cFFC41F3B"; break;
    case CLASS_SHAMAN:      color = "|cFF0070DE"; break;
    case CLASS_MAGE:        color = "|cFF69CCF0"; break;
    case CLASS_WARLOCK:     color = "|cFF9482C9"; break;
    case CLASS_DRUID:       color = "|cFFFF7D0A"; break;
    default:                color = "";           break;
    }

    std::string name;
    if (fakeplayer)
    {
        name = fakename;
    }
    else if (m_nameDecorator)
    {
        name = m_nameDecorator(player);
    }
    else
    {
        name = player->GetName();
    }

    nameLink = "|Hplayer:" + name + "|h[" + name + "]|h";
    nameLinkWithColor = color + "|Hplayer:" + name + "|h[" + name + "]|h|r";
}

void CommonFunc::GetHRTitle(Player* player, std::string& hrTitle, std::string& hrIcon, bool fakeplayer, uint8 fakehr)
{
    uint32 level = 0;
    if (fakeplayer)
    {
        level = fakehr;
    }
    else
    {
        level = getPlayerHrTitleLevel(player);
    }

    if (!level)
    {
        return;
    }

    // 联盟 1-14，部落 15-28，这里统一用军衔 id 映射
    switch (level)
    {
        case 14: hrIcon = "|TInterface/ICONS/Achievement_PVP_A_14:14:14:0:-2|t"; hrTitle = "|cFF0177EC[大元帅]|r"; break;
        case 13: hrIcon = "|TInterface/ICONS/Achievement_PVP_A_13:14:14:0:-2|t"; hrTitle = "|cFF0177EC[元帅]|r"; break;
        case 12: hrIcon = "|TInterface/ICONS/Achievement_PVP_A_12:14:14:0:-2|t"; hrTitle = "|cFF0177EC[统帅]|r"; break;
        case 11: hrIcon = "|TInterface/ICONS/Achievement_PVP_A_11:14:14:0:-2|t"; hrTitle = "|cFF0177EC[司令]|r"; break;
        case 10: hrIcon = "|TInterface/ICONS/Achievement_PVP_A_10:14:14:0:-2|t"; hrTitle = "|cFF0177EC[少校]|r"; break;
        case 9:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_09:14:14:0:-2|t"; hrTitle = "|cFF0177EC[护卫骑士]|r"; break;
        case 8:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_08:14:14:0:-2|t"; hrTitle = "|cFF0177EC[骑士队长]|r"; break;
        case 7:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_07:14:14:0:-2|t"; hrTitle = "|cFF0177EC[骑士中尉]|r"; break;
        case 6:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_06:14:14:0:-2|t"; hrTitle = "|cFF0177EC[骑士]|r"; break;
        case 5:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_05:14:14:0:-2|t"; hrTitle = "|cFF0177EC[军士长]|r"; break;
        case 4:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_04:14:14:0:-2|t"; hrTitle = "|cFF0177EC[军士]|r"; break;
        case 3:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_03:14:14:0:-2|t"; hrTitle = "|cFF0177EC[中士]|r"; break;
        case 2:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_02:14:14:0:-2|t"; hrTitle = "|cFF0177EC[下士]|r"; break;
        case 1:  hrIcon = "|TInterface/ICONS/Achievement_PVP_A_01:14:14:0:-2|t"; hrTitle = "|cFF0177EC[列兵]|r"; break;
        case 28: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_14:14:14:0:-2|t"; hrTitle = "|cFFFF1717[高阶督军]|r"; break;
        case 27: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_13:14:14:0:-2|t"; hrTitle = "|cFFFF1717[督军]|r"; break;
        case 26: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_12:14:14:0:-2|t"; hrTitle = "|cFFFF1717[将军]|r"; break;
        case 25: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_11:14:14:0:-2|t"; hrTitle = "|cFFFF1717[中将]|r"; break;
        case 24: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_10:14:14:0:-2|t"; hrTitle = "|cFFFF1717[勇士]|r"; break;
        case 23: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_09:14:14:0:-2|t"; hrTitle = "|cFFFF1717[百夫长]|r"; break;
        case 22: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_08:14:14:0:-2|t"; hrTitle = "|cFFFF1717[军团士兵]|r"; break;
        case 21: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_07:14:14:0:-2|t"; hrTitle = "|cFFFF1717[血卫士]|r"; break;
        case 20: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_06:14:14:0:-2|t"; hrTitle = "|cFFFF1717[石头守卫]|r"; break;
        case 19: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_05:14:14:0:-2|t"; hrTitle = "|cFFFF1717[一等军士长]|r"; break;
        case 18: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_04:14:14:0:-2|t"; hrTitle = "|cFFFF1717[高级军士]|r"; break;
        case 17: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_03:14:14:0:-2|t"; hrTitle = "|cFFFF1717[中士]|r"; break;
        case 16: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_02:14:14:0:-2|t"; hrTitle = "|cFFFF1717[步兵]|r"; break;
        case 15: hrIcon = "|TInterface/ICONS/Achievement_PVP_H_01:14:14:0:-2|t"; hrTitle = "|cFFFF1717[斥候]|r"; break;
        default: break;
    }
}

std::string CommonFunc::GetHRTitle(uint32 rank)
{
    switch (rank)
    {
        case 14: return "[大元帅]";
        case 13: return "[元帅]";
        case 12: return "[统帅]";
        case 11: return "[司令]";
        case 10: return "[少校]";
        case 9:  return "[护卫骑士]";
        case 8:  return "[骑士队长]";
        case 7:  return "[骑士中尉]";
        case 6:  return "[骑士]";
        case 5:  return "[士官长]";
        case 4:  return "[军士长]";
        case 3:  return "[中士]";
        case 2:  return "[下士]";
        case 1:  return "[列兵]";
        default: return "";
    }
}

uint32 CommonFunc::getPlayerHrTitleLevel(Player* player)
{
    if (player->HasTitle(14) || player->HasTitle(28)) return 14;
    if (player->HasTitle(13) || player->HasTitle(27)) return 13;
    if (player->HasTitle(12) || player->HasTitle(26)) return 12;
    if (player->HasTitle(11) || player->HasTitle(25)) return 11;
    if (player->HasTitle(10) || player->HasTitle(24)) return 10;
    if (player->HasTitle(9) || player->HasTitle(23)) return 9;
    if (player->HasTitle(8) || player->HasTitle(22)) return 8;
    if (player->HasTitle(7) || player->HasTitle(21)) return 7;
    if (player->HasTitle(6) || player->HasTitle(20)) return 6;
    if (player->HasTitle(5) || player->HasTitle(19)) return 5;
    if (player->HasTitle(4) || player->HasTitle(18)) return 4;
    if (player->HasTitle(3) || player->HasTitle(17)) return 3;
    if (player->HasTitle(2) || player->HasTitle(16)) return 2;
    if (player->HasTitle(1) || player->HasTitle(15)) return 1;
    return 0;
}

// 综合显示名 (flag 编码与原版一致):
// 1 阵营 | 101/110/111 职业(文本/图标/文本+图标) | 201/210/211 种族 | 301/310/311 VIP 称号(文本/图标/文本+图标)
// | 401/410/411 军衔 | 60 名字链接 | 61 带色名字链接
std::string CommonFunc::GetPlayerTotalName(Player* player, std::string const& flag, bool fakeplayer, uint8 fake_class,
    uint8 fake_race, uint8 fake_hr, std::string fake_name, uint32 vip, uint8 gender)
{
    std::string totalName = "";

    std::string _class = "";
    std::string classIcon = "";
    GetClass(player, _class, classIcon, fakeplayer, fake_class);

    std::string race = "";
    std::string raceIcon = "";
    GetRace(player, race, raceIcon, fakeplayer, fake_race, gender);

    std::string hrTitle = "";
    std::string hrIcon = "";
    GetHRTitle(player, hrTitle, hrIcon, fakeplayer, fake_hr);

    std::string vipTitle = "";
    std::string vipIcon = "";
    if (m_vipTitleProvider)
    {
        m_vipTitleProvider(player, vipTitle, vipIcon, fakeplayer, vip);
    }

    std::string nameLink = "";
    std::string nameLinkWithColor = "";
    GetNameLink(player, nameLink, nameLinkWithColor, fakeplayer, fake_class, fake_name);

    std::vector<std::string> nameTypeVec = SplitStr(flag, "|");
    for (std::string const& t : nameTypeVec)
    {
        uint32 nameType = atoi(t.c_str());
        switch (nameType)
        {
        case 1: // 阵营
            {
                bool isAlliance = fakeplayer
                    ? Player::TeamIdForRace(fake_race) == TEAM_ALLIANCE
                    : (player && player->GetTeamId() == TEAM_ALLIANCE);
                totalName += isAlliance ? "|cFF0177EC[联盟]|r" : "|cFFFF1717[部落]|r";
            }
            break;
        case 101: // 职业文本
            totalName += _class;
            break;
        case 110: // 职业图标
            totalName += classIcon;
            break;
        case 111: // 职业图标 + 文本
            totalName += classIcon;
            totalName += _class;
            break;
        case 201: // 种族文本
            totalName += race;
            break;
        case 210: // 种族图标
            totalName += raceIcon;
            break;
        case 211: // 种族图标 + 文本
            totalName += raceIcon;
            totalName += race;
            break;
        case 301: // VIP 称号文本
            totalName += vipTitle;
            break;
        case 310: // VIP 图标
            totalName += vipIcon;
            break;
        case 311: // VIP 图标 + 称号
            totalName += vipIcon;
            totalName += vipTitle;
            break;
        case 401: // 军衔文本
            totalName += hrTitle;
            break;
        case 410: // 军衔图标
            totalName += hrIcon;
            break;
        case 411: // 军衔图标 + 文本
            totalName += hrIcon;
            totalName += hrTitle;
            break;
        case 60: // 玩家名字链接
            totalName += nameLink;
            break;
        case 61: // 带色名字链接
            totalName += nameLinkWithColor;
            break;
        default:
            break;
        }
    }

    return totalName;
}

void CommonFunc::TeleToTarget(Player* player, Player* target)
{
    if (!target)
    {
        return;
    }

    player->TeleportTo(target->GetMapId(), target->GetPositionX(), target->GetPositionY(), target->GetPositionZ(), target->GetOrientation(),
        TELE_TO_GM_MODE);
}

void CommonFunc::TeleToTarget(Player* player, Player* target, float x, float y, float z)
{
    if (!target)
    {
        return;
    }

    player->TeleportTo(target->GetMapId(), x, y, z, 0.0f, TELE_TO_GM_MODE);

    // 若目标在副本/战场，绑定同一实例
    Map* map = target->GetMap();
    if (map && map->IsDungeon())
    {
        if (InstanceSave* save = sInstanceSaveMgr->GetInstanceSave(target->GetInstanceId()))
        {
            sInstanceSaveMgr->PlayerBindToInstance(player->GetGUID(), save, !save->CanReset(), player);
        }
    }
}

// 重置副本绑定
void CommonFunc::ResetInstance(Player* player, Difficulty diff, bool isRaid, uint32 mapId)
{
    std::vector<uint32> mapIdsToUnbind;
    for (uint8 i = 0; i < MAX_DIFFICULTY; ++i)
    {
        BoundInstancesMap const& binds = sInstanceSaveMgr->PlayerGetBoundInstances(player->GetGUID(), Difficulty(i));
        for (auto const& [mapid, bind] : binds)
        {
            MapEntry const* mapEntry = sMapStore.LookupEntry(mapid);
            if (bind.save && mapEntry && mapEntry->IsRaid() == isRaid && mapid != player->GetMapId() &&
                (!mapId || mapId == mapid) && (diff == -1 || diff == bind.save->GetDifficulty()))
            {
                mapIdsToUnbind.push_back(mapid);
            }
        }
    }

    for (uint32 mapid : mapIdsToUnbind)
    {
        sInstanceSaveMgr->PlayerUnbindInstance(player->GetGUID(), mapid, diff, true, player);
    }
}

// 玩家主专业技能计数
uint32 CommonFunc::GetCommercePoints(Player* player)
{
    uint32 count = 0;
    if (player->HasSpell(2366)) count++;
    if (player->HasSpell(2575)) count++;
    if (player->HasSpell(8613)) count++;
    if (player->HasSpell(2018)) count++;
    if (player->HasSpell(3908)) count++;
    if (player->HasSpell(2108)) count++;
    if (player->HasSpell(4036)) count++;
    if (player->HasSpell(2259)) count++;
    if (player->HasSpell(45357)) count++;
    if (player->HasSpell(7411)) count++;
    if (player->HasSpell(25229)) count++;
    return count;
}

// 在线同 IP 玩家数
uint32 CommonFunc::GetOnlineIpCount(Player* player)
{
    uint32 count = 0;
    std::string IP = player->GetSession()->GetRemoteAddress();

    for (auto const* session : std::views::values(sWorldSessionMgr->GetAllSessions()))
    {
        Player* pPlayer = session ? session->GetPlayer() : nullptr;
        if (pPlayer && pPlayer->GetSession() && strcmp(IP.c_str(), pPlayer->GetSession()->GetRemoteAddress().c_str()) == 0)
        {
            count++;
        }
    }

    return count;
}

// 战场内同 IP 玩家数
uint32 CommonFunc::GetBgIpCount(Player* player, Battleground* bg)
{
    uint32 count = 0;
    std::string IP = player->GetSession()->GetRemoteAddress();

    for (auto const* member : bg->GetPlayers() | std::views::values)
    {
        if (member && member->GetSession() && strcmp(IP.c_str(), member->GetSession()->GetRemoteAddress().c_str()) == 0)
        {
            count++;
        }
    }

    return count;
}

bool CommonFunc::onlineIsAllowed(Player* player)
{
    return GetOnlineIpCount(player) <= (uint32)sSwitch->GetValue(ST_ONLINE_PLAYERS);
}

bool CommonFunc::joinBgIsAllowed(Player* player, Battleground* bg)
{
    uint32 count = GetBgIpCount(player, bg);
    uint32 max = (uint32)sSwitch->GetValue(ST_BG_PLAYERS);

    if (count > max)
    {
        std::ostringstream oss;
        oss << "加入战场的玩家数量已达到上限，加入失败！" << count << "/" << max;

        WorldPacket data(SMSG_NOTIFICATION, (oss.str().size() + 1));
        data << oss.str();
        player->SendDirectMessage(&data);
        return false;
    }

    return true;
}

uint32 CommonFunc::GetIpCount()
{
    std::vector<std::string> IPVec;

    for (auto const& [_, session] : sWorldSessionMgr->GetAllSessions())
    {
        if (session && session->GetPlayer() && session->GetPlayer()->IsInWorld())
        {
            std::string ip = session->GetRemoteAddress();
            if (std::find(IPVec.begin(), IPVec.end(), ip) == IPVec.end())
            {
                IPVec.push_back(ip);
            }
        }
    }

    return IPVec.size();
}

// 装备中宝石数量
uint32 CommonFunc::GetGemCountByEntry(Player* player, uint32 itemEntry)
{
    uint32 count = 0;
    for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
    {
        if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
        {
            count += item->GetGemCountWithID(itemEntry);
        }
    }
    return count;
}

// 掉落倍率（注册器回调汇总，未注册默认为 1.0）
void CommonFunc::RegisterLootRateProvider(LootRateProvider fn)
{
    if (fn)
    {
        m_lootRateProviders.push_back(fn);
    }
}

float CommonFunc::GetLootRate(Player* player)
{
    float rate = 1.0f;
    for (auto const& fn : m_lootRateProviders)
    {
        rate *= fn(player);
    }
    return rate;
}

void CommonFunc::SetLootRate(Player* /*player*/)
{
    // 倍率统一通过 GetLootRate() 即时计算，无缓存
}

// 回调注册
void CommonFunc::RegisterRewardHandler(RewardHandler fn)
{
    m_rewardHandler = fn;
}

void CommonFunc::RegisterNameDecorator(NameDecorator fn)
{
    m_nameDecorator = fn;
}

void CommonFunc::RegisterVipTitleProvider(VipTitleProvider fn)
{
    m_vipTitleProvider = fn;
}

// 地图级生物额外属性提供器（由 mod-zh-instance 的 MapMod 注册；mod-zh-combat 消费）
void CommonFunc::RegisterCreatureExtraModProvider(CreatureExtraModProvider fn)
{
    m_creatureExtraModProvider = std::move(fn);
}

bool CommonFunc::GetCreatureExtraModData(Creature* creature, CreatureExtraModData& out) const
{
    if (m_creatureExtraModProvider)
        return m_creatureExtraModProvider(creature, out);
    return false;
}

// 区域触发器处理器（MapMod 兜底；Challenge 等模块可抢占）
void CommonFunc::RegisterAreaTriggerHandler(AreaTriggerHandler fn)
{
    m_areaTriggerHandlers.push_back(std::move(fn));
}

bool CommonFunc::RunAreaTriggerHandlers(Player* player, uint32 triggerId) const
{
    for (auto const& handler : m_areaTriggerHandlers)
        if (handler(player, triggerId))
            return true;
    return false;
}

// 地图进入资格复检器（由 mod-zh-instance 的 MapMod 注册；mod-zh-chars 的 Rank 在升级/登录后调用）
void CommonFunc::RegisterMapEnterChecker(MapEnterChecker fn)
{
    m_mapEnterChecker = std::move(fn);
}

void CommonFunc::RunMapEnterChecks(Player* player) const
{
    if (m_mapEnterChecker)
        m_mapEnterChecker(player);
}

// 地图当前挑战等级读取器（由 mod-zh-instance 的 Challenge 注册；combat/MapMod/Deadline 消费）
void CommonFunc::RegisterMapChallengeLevelProvider(MapChallengeLevelProvider fn)
{
    m_mapChallengeLevelProvider = std::move(fn);
}

uint32 CommonFunc::GetMapChallengeLevel(Map* map) const
{
    if (map && m_mapChallengeLevelProvider)
        return m_mapChallengeLevelProvider(map);
    return 0;
}

// 玩家"待消费挑战等级"写入口（由 mod-zh-instance 的 Challenge 注册；mod-zh-framework 的 GM 命令 `_go` 消费）
void CommonFunc::RegisterPlayerChallengeLevelSetter(PlayerChallengeLevelSetter fn)
{
    m_playerChallengeLevelSetter = std::move(fn);
}

void CommonFunc::SetPlayerChallengeLevel(Player* player, uint32 lv) const
{
    if (player && m_playerChallengeLevelSetter)
        m_playerChallengeLevelSetter(player, lv);
}

// ==================================================================================================
// (6) 玩家积分读写口 —— B6 经济域的中立接缝(说明见 CommonFunc.h 上方 (6))
// 值的持有者是 mod-zh-economy 的 Token(模块自管表 `_积分_账号`), 这里只做转发。
// 未注册 ⇒ 读返回 0 / 写静默跳过(经济域可被 `-DDISABLED_AC_MODULES` 单独禁用)。
// ==================================================================================================
void CommonFunc::RegisterTokenProvider(TokenValueGetter readToken, TokenValueSetter writeToken)
{
    // 与 `RegisterRateReader` 同款约定: **nullptr 不覆盖已注册的一方**
    // (B4 序位 39/41 定的规矩 —— 两个域分两批注册时不许互相清空)。
    if (readToken)
        m_tokenReader = std::move(readToken);

    if (writeToken)
        m_tokenWriter = std::move(writeToken);
}

int64 CommonFunc::GetPlayerToken(Player* player) const
{
    return (player && m_tokenReader) ? m_tokenReader(player) : 0;
}

void CommonFunc::UpdatePlayerToken(Player* player, int64 amount, bool add, std::string const& action) const
{
    if (player && m_tokenWriter)
        m_tokenWriter(player, amount, add, action);
}

// ==================================================================================================
// (7) 物品"当售卖时"查询口 —— B6 经济域与 B2 物品域的中立接缝(说明见 CommonFunc.h 上方 (7))
// 数据的持有者是 mod-zh-items 的 ItemMod(`ItemSaleVec`), 这里只做转发。
// 未注册 ⇒ 三个出参保持调用方初值(调用方须先置 0 / 空串)。
// ==================================================================================================
void CommonFunc::RegisterItemSaleInfoProvider(ItemSaleInfoGetter fn)
{
    // 与 (6) 同款约定: nullptr 不覆盖已注册的一方(将来若有两个提供者分两批注册, 不许互相清空)。
    if (fn)
        m_itemSaleInfoGetter = std::move(fn);
}

void CommonFunc::GetItemSaleInfo(uint32 entry, uint32& rewId, uint32& rewChance, std::string& command) const
{
    if (m_itemSaleInfoGetter)
        m_itemSaleInfoGetter(entry, rewId, rewChance, command);
}

// ==================================================================================================
// (9) 物品"找回奖励 ID"查询口 —— B6 经济域与 B2 物品域的中立接缝(说明见 CommonFunc.h 上方 (9))
// 数据的持有者是 mod-zh-economy 的 Recovery(`m_recoveryMap`), 这里只做转发。
// 未注册 ⇒ 返回 false 且 `rewid` 不变; 命中与否由提供器决定(它按 `entry` 查一次哈希表)。
// ==================================================================================================
void CommonFunc::RegisterRecoveryRewIdProvider(RecoveryRewIdGetter fn)
{
    // 与 (6)/(7) 同款约定: nullptr 不覆盖已注册的一方(将来若有两个提供者分两批注册, 不许互相清空)。
    if (fn)
        m_recoveryRewIdGetter = std::move(fn);
}

bool CommonFunc::GetRecoveryRewId(uint32 entry, uint32& rewid) const
{
    if (m_recoveryRewIdGetter)
        return m_recoveryRewIdGetter(entry, rewid);

    return false;
}

// ============ 全局工具函数 ============

std::vector<std::string> SplitStr(std::string const& str, std::string const& pattern)
{
    std::vector<std::string> result;
    std::string::size_type start = 0;
    std::string::size_type pos = str.find(pattern);
    while (pos != std::string::npos)
    {
        if (pos > start)
        {
            result.push_back(str.substr(start, pos - start));
        }
        start = pos + pattern.size();
        pos = str.find(pattern, start);
    }
    if (start < str.size())
    {
        result.push_back(str.substr(start));
    }
    return result;
}

std::string FormatSpellDuration(uint32 spellDuration)
{
    return Acore::StringFormat("{}秒", spellDuration);
}

std::string GetDBName(std::string const& str)
{
    std::vector<std::string> parts = SplitStr(str, ";");
    return parts.size() > 4 ? parts[4] : str;
}

void SplitStr(const char* delim, char* args, char** arg1, char** arg2)
{
    char* p1 = strtok(args, delim);
    char* p2 = strtok(nullptr, delim);

    if (!p2)
    {
        p2 = p1;
        p1 = nullptr;
    }

    if (arg1)
    {
        *arg1 = p1;
    }

    if (arg2)
    {
        *arg2 = p2;
    }
}

void EncodeStr(std::string& c)
{
    int a[] = { 3, 5, 9, 2, 4, 7, 3 };
    for (int i = 0, j = 0; c[j]; j++, i = (i + 1) % 7)
    {
        c[j] += a[i];
    }
}

void DecodeStr(std::string& c)
{
    int a[] = { 3, 5, 9, 2, 4, 7, 3 };
    for (int i = 0, j = 0; c[j]; j++, i = (i + 1) % 7)
    {
        c[j] -= a[i];
    }
}

char* url_encode(const char* s, int len, int* new_length)
{
    unsigned char hexchars[] = "0123456789ABCDEF";

    int x, y;
    unsigned char* str = (unsigned char*)malloc(3 * len + 1);
    for (x = 0, y = 0; len--; x++, y++)
    {
        str[y] = (unsigned char)s[x];
        if (str[y] == ' ')
        {
            str[y] = '+';
        }
        else if ((str[y] < '0' && str[y] != '-' && str[y] != '.')
            || (str[y] < 'A' && str[y] > '9')
            || (str[y] > 'Z' && str[y] < 'a' && str[y] != '_')
            || (str[y] > 'z'))
        {
            str[y++] = '%';
            str[y++] = hexchars[(unsigned char)s[x] >> 4];
            str[y] = hexchars[(unsigned char)s[x] & 15];
        }
    }
    str[y] = '\0';
    if (new_length)
    {
        *new_length = y;
    }

    return (char*)str;
}

void url_encode(std::string& s)
{
    if (char* buf = url_encode(s.c_str(), (int)s.length(), nullptr))
    {
        s = buf;
        free(buf);
    }
}

std::string SecTimeString(uint64 timeInSecs, bool shortText)
{
    uint64 secs = timeInSecs % MINUTE;
    uint64 minutes = timeInSecs % HOUR / MINUTE;
    uint64 hours = timeInSecs % DAY / HOUR;
    uint64 days = timeInSecs / DAY;

    std::ostringstream ss;
    if (days)
    {
        ss << days << (shortText ? "天" : "天");
    }
    if (hours)
    {
        ss << hours << (shortText ? "时" : "小时");
    }
    if (minutes)
    {
        ss << minutes << (shortText ? "分" : "分钟");
    }
    if (secs || (!days && !hours && !minutes))
    {
        ss << secs << (shortText ? "秒" : "秒钟");
    }

    return ss.str();
}

void PrintStr(std::string const& s)
{
    sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, s);
}

bool IsGCValidString(std::string const& s, std::string const& /*description*/, WorldSession* /*session*/)
{
    if (s.empty())
    {
        return true;
    }

    int num = (int)s.size();
    int i = 0;
    while (i < num)
    {
        int size = 1;

        if (s[i] & 0x80)
        {
            char temp = s[i];
            temp <<= 1;
            do
            {
                temp <<= 1;
                ++size;
            } while (temp & 0x80);
        }

        std::string subs = s.substr(i, size);

        switch (size)
        {
            case 1:
                break;
            case 3:
            {
                uint32 x = ((subs[0] & 0xFF) << 16) | ((subs[1] & 0xFF) << 8) | (subs[2] & 0xFF);

                bool isPunctuation = false;

                switch (x)
                {
                    case 0xE38082: // 。
                    case 0xE38090: // 【
                    case 0xE38091: // 】
                    case 0xEFBC8C: // ，
                    case 0xE2809C: // “
                    case 0xE2809D: // ”
                    case 0xEFBC9B: // ；
                    case 0xE38081: // 、
                    case 0xEFBC9F: // ？
                    case 0xEFBC88: // （
                    case 0xEFBC89: // ）
                    case 0xEFBC87: // ＇
                    case 0xE288B6: // ∶
                    case 0xEFBD9E: // ～
                    case 0xE38085: // 々
                    case 0xEFB99F: // ﹟
                    case 0xEFBD80: // ｀
                    case 0xEFB9A9: // ﹩
                    case 0xE3808E: // 『
                    case 0xE3808F: // 』
                    case 0xE38096: // 〖
                    case 0xE38097: // 〗
                    case 0xEFBCBB: // ［
                    case 0xEFBCBD: // ］
                    case 0xE3808A: // 《
                    case 0xE3808B: // 》
                    case 0xEFB99B: // ﹛
                    case 0xEFB99C: // ﹜
                    case 0xE3808C: // 「
                    case 0xE3808D: // 」
                    case 0xE285A0: // Ⅰ
                    case 0xE285A1: // Ⅱ
                    case 0xE285A2: // Ⅲ
                    case 0xE285A3: // Ⅳ
                    case 0xE285A4: // Ⅴ
                    case 0xE285A5: // Ⅵ
                    case 0xE285A6: // Ⅶ
                    case 0xE285A7: // Ⅷ
                    case 0xE285A8: // Ⅸ
                    case 0xE285A9: // Ⅹ
                    case 0xE2978B: // ○
                    case 0xE29787: // ◇
                    case 0xE296A1: // □
                    case 0xE296B3: // △
                    case 0xE296BD: // ▽
                    case 0xE29886: // ☆
                    case 0xE2978F: // ●
                    case 0xE29786: // ◆
                    case 0xE296B2: // ▲
                    case 0xE296BC: // ▼
                    case 0xE29980: // ♀
                    case 0xE29982: // ♂
                    case 0xE2889A: // √
                    case 0xE2978E: // ◎
                    case 0xE28A99: // ⊙
                    case 0xE28690: // ←
                    case 0xE28692: // →
                        isPunctuation = true;
                        break;
                }

                if (!isPunctuation && (x < 0xE4B880 || x > 0xE9BEA5))
                {
                    return false;
                }
            }
            break;
            default:
                return false;
        }

        i += size;
    }

    return true;
}