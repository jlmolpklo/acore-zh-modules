#include "ItemMod.h"

#include <algorithm>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Chat.h"
#include "Common.h"
#include "CommonFunc.h"
#include "DBCStores.h"
#include "DBCStructure.h"
#include "ItemModState.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MyString.h"
#include "NoPatchItem.h"
#include "ObjectMgr.h"
#include "Opcodes.h"
#include "Player.h"
#include "Random.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "WorldPacket.h"

// ==================================================================================================
// 物品改造 (ItemMod) —— gossip 菜单 + 事务
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/ItemMod/ItemMod.cpp 的菜单与事务部分
//         (AddRemoveGemMenu ~ RefreshItem)
//
// --------------------------------------------------------------------------------------------------
// gossip API 替换 (旧宏 -> 新核心函数, 见 src/server/game/AI/ScriptedAI/ScriptedGossip.h)
//
//   player->ADD_GOSSIP_ITEM(icon, text, sender, action)
//     -> AddGossipItemFor(player, icon, text, sender, action)
//   player->ADD_GOSSIP_ITEM_EXTENDED(icon, text, sender, action, box, money, coded)
//     -> AddGossipItemFor(player, icon, text, sender, action, box, money, coded)
//   player->SEND_GOSSIP_MENU(DEFAULT_GOSSIP_MESSAGE, guid)
//     -> SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, guid)
//   player->CLOSE_GOSSIP_MENU()          -> CloseGossipMenuFor(player)
//   player->PlayerTalkClass->ClearMenus() -> ClearGossipMenuFor(player)
//   player->PlayerTalkClass->GetGossipMenu().SetMenuId(MENU_ID)  保持不变
//
// --------------------------------------------------------------------------------------------------
// 状态替换 (见 ItemModState.h)
//   player->playerItem   -> GetItemModSelectedItem(player) / SetItemModSelectedItem(player, item)
//   item->enchantType    -> ItemModPlayerState::enchantType
//   item->UnBinded       -> GetItemUnbinded(item->GetGUID().GetCounter())
//   item->enchantMask    -> ComputeEnchantMask(item)  (不再写回物品)
//   sVIP->GetRate / sHR->GetRate -> GetInjectRate (注入式, 未注册返回 0)
//
// --------------------------------------------------------------------------------------------------
// 已知差异 (无法在零核心改动下等价实现, 逐条注明)
//
//   [1] `EnchantItem` / `RemoveGem` / `RefreshItem` 里旧核心有
//         if (item->enchantType == ITEM_ENCHANT_SIGIL) player->_ApplyItemModsCustom(item, 0, ...);
//       这是符印物品的"自定义属性重算", 属 NoPatchItem/_ApplyItemModsCustom 范畴, 未迁移
//       (见 ItemMod.h 顶部"二")。已删除这两次调用, 其余流程不变。
//   [2] 旧核心 `Item::SetEnchantment(..., custom = false)` 会因物品带幻化标记
//       (TRANS_FLAG_ENCHANT_ID) 而拒绝改写附魔。新核心 Item::SetEnchantment 无钩子,
//       且 OnPlayerCanApplyEnchantment 粒度太粗(拦它会破坏正常脱装流程), 故该守卫未实现。
//       卖/用/穿三条守卫已通过 OnPlayerCanSellItem / OnPlayerCanCastItemUseSpell /
//       OnPlayerCanEquipItem 落地, 见 ItemModHooks.cpp。
//   [3] `AddItemExchangeMenu` 里 `item->IsNoPatch()` 分支(走 NoPatchItem::GetExchange /
//       CanCompound / LevelUp / Compound)**已落地**(2026-09-30): 等价判据 =
//       `sNoPatchItem->GetState(item) != nullptr`, 见该函数上方注释。
//       唯一未落地的仍是"符印物品的自定义属性重算"(见 [1])。
// ==================================================================================================

namespace
{
    // 旧核心 sDBCCreate->RepStr(str, from, to) 的等价实现(DBCCreate 模块尚未迁移)
    void ReplaceAll(std::string& str, std::string const& from, std::string const& to)
    {
        if (from.empty())
            return;

        size_t pos = 0;
        while ((pos = str.find(from, pos)) != std::string::npos)
        {
            str.replace(pos, from.length(), to);
            pos += to.length();
        }
    }

    void SendItemModMenu(Player* player)
    {
        player->PlayerTalkClass->GetGossipMenu().SetMenuId(MENU_ID);
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
    }
}

// ==================================================================================================
// 移除宝石入口
// ==================================================================================================
bool ItemMod::AddRemoveGemMenu(Player* player, Item* item)
{
    for (uint8 slot = SOCK_ENCHANTMENT_SLOT; slot < SOCK_ENCHANTMENT_SLOT + MAX_GEM_SOCKETS; ++slot)
    {
        if (!GetGemName(item, slot).empty())
        {
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, sString->GetText(CORE_STR_TYPES(STR_GEM_REMOVE)),
                             GOSSIP_SENDER_MAIN, ACTION_GEM_MENU_SHOW);
            return true;
        }
    }

    return false;
}

// ==================================================================================================
// 解绑入口
// ==================================================================================================
bool ItemMod::AddItemRemovBindMenu(Player* player, Item* item)
{
    if (!sObjectMgr->GetItemTemplate(item->GetEntry()))
        return false;

    // ★ 局部名遮蔽(批 3): `ItemUnbindCostInfo` 已收进 `ItemMod.cpp` 匿名命名空间 ⇒ 走公开访问器。
    auto const& ItemUnbindCostInfo = ItemMod::GetItemUnbindCostTable();

    for (ItemUnbindCostTemplate const& unbind : ItemUnbindCostInfo)
    {
        if (item->GetEntry() == unbind.entry
            && !GetItemUnbinded(item->GetGUID().GetCounter())
            && item->IsSoulBound())
        {
            std::ostringstream oss;
            oss << sReq->Notice(player, unbind.reqId, "解绑", sCF->GetItemLink(item->GetEntry()), item->GetCount());
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, sString->GetText(CORE_STR_TYPES(STR_ITEM_UNBIND)),
                             GOSSIP_SENDER_MAIN, ACTION_ITEM_REMOVEBIND,
                             oss.str(), sReq->Golds(unbind.reqId), false);
            return true;
        }
    }

    return false;
}

// ==================================================================================================
// 升级/强化入口
//
// 旧核心 (ItemMod.cpp:723-757) 分两支:
//   ① `item->IsNoPatch() && update == 0`  -> NoPatchItem 的"升级"(LevelUp) 与"合成"(Compound) 入口
//   ② 其余                                -> 普通升级/强化(查 `_物品_升级` 表)
//
// ★ 新核心里 `item->IsNoPatch()` 的等价物 = `sNoPatchItem->GetState(item) != nullptr`
//   (旧核心是"LevelData>0 || MapData>0"的内联判断, 新核心把状态收进模块自管表)。
// ★ 速率类型: 旧核心分 `VIP_RATE_*` / `HR_RATE_*` 两个参数, 新核心已折叠为一个
//   `ITEMMOD_RATE_ITEM_EXCHANGE_0`(与下方普通分支的写法保持一致)。
// ==================================================================================================
bool ItemMod::AddItemExchangeMenu(Player* player, Item* item, uint32 update)
{
    bool flag = false;

    if (sNoPatchItem->GetState(item) && update == 0)
    {
        uint32 L_ReqId = 0;
        float L_Chance = 100;

        // 升级入口: 需求/成功率取自 `_物品_无补丁等级`(按等级索引 + 当前等级匹配)
        if (sNoPatchItem->GetExchange(item, L_ReqId, L_Chance))
        {
            std::ostringstream oss;
            oss << sCF->GetItemLink(item->GetEntry());
            oss << sReq->Notice(player, L_ReqId, "\n升级\n", "", 1, uint32(L_Chance),
                                ITEMMOD_RATE_ITEM_EXCHANGE_0, ITEMMOD_RATE_ITEM_EXCHANGE_0);
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, sString->GetText(CORE_STR_TYPES(STR_ITEM_EXCHANGE)),
                             update, ACTION_ITEM_EXCHANGE, oss.str(), L_ReqId, false);
            flag = true;
        }

        // 合成入口: 需要"两件完全相同的物品", 故文案里写 X 2
        if (sNoPatchItem->CanCompound(item))
        {
            std::ostringstream oss;
            oss << sCF->GetItemLink(item->GetEntry()) << " X 2" << "\n\n合成\n\n";
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, sString->GetText(CORE_STR_TYPES(STR_STAT_PANEL)),
                             update, ACTION_ITEM_NO_PATCH_COMPOUND, oss.str(), 0, false);
            flag = true;
        }

        return flag;
    }

    // ★ 局部名遮蔽(批 3): 走公开访问器(见 ItemMod.h 的"跨文件读者访问口")。
    auto const& ItemExchangeInfo = ItemMod::GetItemExchangeTable();

    for (ItemExchangeTemplate const& exchange : ItemExchangeInfo)
    {
        if (update != exchange.flag)
            continue;

        if (item->GetEntry() != exchange.item)
            continue;

        if (item->GetTemplate()->Stackable != 1)
            continue;

        std::ostringstream oss;
        oss << sCF->GetItemLink(item->GetEntry());

        uint32 vipRateType = (update == 0) ? ITEMMOD_RATE_ITEM_EXCHANGE_0 : ITEMMOD_RATE_ITEM_EXCHANGE_1;

        oss << sReq->Notice(player, exchange.reqId, "\n升级为\n", sCF->GetItemLink(exchange.exchangeditem),
                            1, exchange.chance, vipRateType, vipRateType);

        AddGossipItemFor(player, GOSSIP_ICON_CHAT,
                         update == 0 ? sString->GetText(CORE_STR_TYPES(STR_ITEM_EXCHANGE))
                                     : sString->GetText(CORE_STR_TYPES(STR_ITEM_UPGRADE)),
                         update, ACTION_ITEM_EXCHANGE,
                         oss.str(), sReq->Golds(exchange.reqId), false);
        flag = true;
    }

    return flag;
}

// ==================================================================================================
// 主菜单
// ==================================================================================================
void ItemMod::AddCastMenu(Player* player, Item* item)
{
    if (ItemModPlayerState* state = GetItemModState(player, true))
        state->page = 0;

    ClearGossipMenuFor(player);

    bool reGem        = AddRemoveGemMenu(player, item);
    bool reBind       = AddItemRemovBindMenu(player, item);
    bool itemEnchant  = AddItemEnchantMenu(player, item);
    bool itemExchange = AddItemExchangeMenu(player, item);
    bool itemExchange2 = AddItemExchangeMenu(player, item, 1);
    bool identify     = AddIdentifyMenu(player, item);

    if (reGem || reBind || itemEnchant || itemExchange || itemExchange2 || identify)
        SendItemModMenu(player);
    else
        CloseGossipMenuFor(player);
}

// ==================================================================================================
// 附魔强化入口
// ==================================================================================================
bool ItemMod::AddItemEnchantMenu(Player* player, Item* item)
{
    bool flag = false;

    if ((item->GetTemplate()->Class == ITEM_CLASS_ARMOR || item->GetTemplate()->Class == ITEM_CLASS_WEAPON)
        && IsUpgradeSetted(player, item))
    {
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, sString->GetText(CORE_STR_TYPES(STR_ITEM_ENCHANT)),
                         GOSSIP_SENDER_MAIN, ACTION_ITEM_ENCHANT_CURR_MENU_SHOW);
        flag = true;
    }

    if (item->GetTemplate()->Class == ITEM_CLASS_WEAPON
        && IsUpgradeSetted(player, item, ITEM_ENCHANT_WEAPON_PERM))
    {
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, sString->GetText(CORE_STR_TYPES(STR_WEAPON_PERM)),
                         GOSSIP_SENDER_MAIN, ACTION_WEAPON_PERMENCHANT_CURR_MENU_SHOW);
        flag = true;
    }

    return flag;
}

// ==================================================================================================
// 当前附魔列表
// ==================================================================================================
void ItemMod::AddItemCurrEnchantList(Player* player, Item* item, ITEM_ENCHANT_TYPES type)
{
    switch (type)
    {
        case ITEM_ENCHANT_UPGRADE:
            for (uint8 slot = uint8(GetEnchantStartSlot(GetItemMask(item->GetEntry())));
                 slot < MAX_ENCHANTMENT_SLOT; ++slot)
            {
                uint32 currEnchantId = item->GetEnchantmentId(EnchantmentSlot(slot));
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetItemEnchantDescription(player, currEnchantId),
                                 senderValue(slot, currEnchantId), ACTION_ITEM_ENCHANT_NEXT_MENU_SHOW);
            }
            break;
        case ITEM_ENCHANT_SIGIL:
            for (uint8 slot = uint8(GetEnchantStartSlot(ITEM_MASK_SIGIL)); slot < MAX_ENCHANTMENT_SLOT; ++slot)
            {
                uint32 currEnchantId = item->GetEnchantmentId(EnchantmentSlot(slot));
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetItemEnchantDescription(player, currEnchantId),
                                 senderValue(slot, currEnchantId), ACTION_SIGIL_ENCHANT_NEXT_MENU_SHOW);
            }
            break;
        default:
            break;
    }

    if (SIGIL_OWN_ENCHANT && type != ITEM_ENCHANT_SIGIL)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "<< 返回 >>", GOSSIP_SENDER_MAIN, ACTION_MAINMENU_BACK);

    SendItemModMenu(player);
}

// ==================================================================================================
// 下一级附魔列表
// ==================================================================================================
void ItemMod::AddItemNextEnchantList(Player* player, Item* item, uint32 sender, ITEM_ENCHANT_TYPES type)
{
    if (ItemModPlayerState* state = GetItemModState(player, true))
        state->enchantType = uint32(type);

    uint32 currEnchantId = getEnchant(sender);

    // 符印中有两行是固定值, 点击显示当前菜单
    if (SIGIL_OWN_ENCHANT
        && (currEnchantId == SIGIL_OWN_ENCHANT_TITLE_0 || currEnchantId == SIGIL_OWN_ENCHANT_TITLE_1))
    {
        AddItemCurrEnchantList(player, item, ITEM_ENCHANT_SIGIL);
        return;
    }

    bool undefineEnchant = true;
    uint8 slot = getSlot(sender);
    SetFilterVec(player, item, type, currEnchantId);
    uint32 len = uint32(FilterVec.size());

    if (SIGIL_OWN_ENCHANT && type != ITEM_ENCHANT_SIGIL)
    {
        for (uint32 i = 0; i < len; ++i)
        {
            if (currEnchantId != FilterVec[i].enchantId)
                continue;

            if (currEnchantId != 0)
            {
                std::ostringstream oss1;
                std::ostringstream oss2;
                oss1 << "移除" << GetItemEnchantDescription(player, currEnchantId);
                oss2 << "\n移除\n" << GetEnchantDescription(item, currEnchantId);
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss1.str(), senderValue(slot, currEnchantId),
                                 ACTION_ITEM_REMOVE_ENCHANT, oss2.str(), 0, false);
                undefineEnchant = false;
                break;
            }
        }

        if (undefineEnchant && currEnchantId != 0)
        {
            std::ostringstream oss1;
            std::ostringstream oss2;
            oss1 << "|cFFFF0000移除 —> " << GetItemEnchantDescription(player, currEnchantId) << "|r";
            oss2 << sCF->GetItemLink(item->GetEntry()) << "\n\n移除 —> " << GetEnchantDescription(item, currEnchantId);
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss1.str(), senderValue(slot, currEnchantId),
                             ACTION_ITEM_REMOVE_ENCHANT, oss2.str(),
                             DEFAULT_REMOVE_ENCHANT_GOLDS * GOLD, false);
        }
    }

    // 防止宕机
    if (len > 30)
        len = 30;

    for (uint32 i = 0; i < len; ++i)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT,
                         ENCHANT_ACTION_STRING + " —> " + GetItemEnchantDescription(player, FilterVec[i].enchantId),
                         senderValue(slot, FilterVec[i].enchantId), ACTION_ITEM_ENCHANT,
                         sReq->Notice(player, FilterVec[i].enchantReqId, sCF->GetItemLink(item->GetEntry()),
                                      "\n\n" + ENCHANT_ACTION_STRING + " —> "
                                          + GetItemEnchantDescription(player, FilterVec[i].enchantId),
                                      1, FilterVec[i].chance,
                                      ITEMMOD_RATE_ITEM_STRENGTHEN, ITEMMOD_RATE_ITEM_STRENGTHEN),
                         sReq->Golds(FilterVec[i].enchantReqId), false);

    if (SIGIL_OWN_ENCHANT && type != ITEM_ENCHANT_SIGIL)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "<< 返回 >>", GOSSIP_SENDER_MAIN,
                         ACTION_ITEM_ENCHANT_CURR_MENU_SHOW);

    SendItemModMenu(player);
}

// ==================================================================================================
// 候选附魔过滤
// ==================================================================================================
void ItemMod::SetFilterVec(Player* player, Item* item, ITEM_ENCHANT_TYPES type, uint32 currEnchantId)
{
    // ★ 局部名遮蔽(批 3): 走公开访问器(`FilterVec` 是本模块运行期缓存, 仍就地清空重填)。
    auto const& UpgradeVec = ItemMod::GetUpgradeTable();

    FilterVec.clear();

    for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
    {
        if (currEnchantId != upgrade.prevEnchantId)
            continue;

        if (!CanApply(upgrade.itemMask, item, type))
            continue;

        if (!CheckClass(player, upgrade.classMask))
            continue;

        if (!sSpellItemEnchantmentStore.LookupEntry(upgrade.enchantId))
            continue;

        if (!hasEnchantByMask(item, upgrade.enchantId) && upgrade.prevEnchantId == 0)
            continue;

        FilterTemplate temp;
        temp.enchantId          = upgrade.enchantId;
        temp.prevEnchantId      = upgrade.prevEnchantId;
        temp.enchantReqId       = upgrade.enchantReqId;
        temp.removeEnchantRewId = upgrade.removeEnchantRewId;
        temp.description        = upgrade.description;
        temp.chance             = upgrade.chance;
        temp.itemMask           = upgrade.itemMask;
        temp.enchantMask        = upgrade.enchantMask;
        temp.classMask          = upgrade.classMask;
        FilterVec.push_back(temp);
    }
}

// ==================================================================================================
// 附魔
// ==================================================================================================
void ItemMod::EnchantItem(Player* player, Item* item, uint8 slot, uint32 enchantId)
{
    // ★ 局部名遮蔽(批 3): 走公开访问器。
    auto const& UpgradeVec = ItemMod::GetUpgradeTable();

    uint32 type = GetItemModState(player) ? GetItemModState(player)->enchantType : uint32(ITEM_ENCHANT_UPGRADE);

    for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
    {
        if (enchantId != upgrade.enchantId)
            continue;

        if (!sReq->Check(player, upgrade.enchantReqId))
            continue;

        uint32 rate = 0;
        uint32 vipRate = 0;
        uint32 hrRate = 0;

        if (type == uint32(ITEM_ENCHANT_SIGIL))
        {
            GetInjectRate(player, ITEMMOD_RATE_SIGIL, vipRate, hrRate);
            rate = upgrade.chance + vipRate + hrRate;

            if (rate < 100)
                rate += GetRateAndDes(player, RATE_SIGIL);
        }
        else
        {
            GetInjectRate(player, ITEMMOD_RATE_ITEM_STRENGTHEN, vipRate, hrRate);
            rate = upgrade.chance + vipRate + hrRate + GetRateAndDes(player, RATE_ITEM_STRENGTHEN);

            if (rate < 100)
                rate += GetRateAndDes(player, RATE_SIGIL);
        }

        if (urand(1, 100) > rate)
        {
            sReq->Des(player, upgrade.enchantReqId);
            std::string noticetext = ENCHANT_ACTION_STRING + "失败";
            player->GetSession()->SendAreaTriggerMessage(noticetext);
            CloseGossipMenuFor(player);
            return;
        }

        // [已知差异 1] 旧核心此处为:
        //   if (item->enchantType == ITEM_ENCHANT_SIGIL) player->_ApplyItemModsCustom(item, 0, false);
        //   符印物品的自定义属性重算属 NoPatchItem/_ApplyItemModsCustom 范畴, 未迁移。

        player->ApplyEnchantment(item, EnchantmentSlot(slot), false);
        item->SetEnchantment(EnchantmentSlot(slot), enchantId, 0, 0);
        player->ApplyEnchantment(item, EnchantmentSlot(slot), true);
        player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());

        if (SpellItemEnchantmentEntry const* info = sSpellItemEnchantmentStore.LookupEntry(enchantId))
        {
            std::string noticetext = ENCHANT_ACTION_STRING + info->description[4] + "成功";
            player->GetSession()->SendAreaTriggerMessage(noticetext);
        }

        sReq->Des(player, upgrade.enchantReqId);

        // [已知差异 1] 旧核心此处为 _ApplyItemModsCustom(item, 0, true)

        AddItemCurrEnchantList(player, item);
        return;
    }

    CloseGossipMenuFor(player);
}

// ==================================================================================================
// 解绑
// ==================================================================================================
void ItemMod::RemoveBind(Player* player, Item* item)
{
    // ★ 局部名遮蔽(批 3): 走公开访问器。
    auto const& ItemUnbindCostInfo = ItemMod::GetItemUnbindCostTable();

    for (ItemUnbindCostTemplate const& unbind : ItemUnbindCostInfo)
    {
        if (item->GetEntry() != unbind.entry)
            continue;

        if (sReq->Check(player, unbind.reqId, item->GetCount()))
        {
            item->ClearEnchantment(PERM_ENCHANTMENT_SLOT);

            // 旧核心: item->UnBinded = true; item->SetBinding(false);
            // 新核心: 解绑标记存 `_物品_解绑记录`, 并由 OnPlayerEquip 钩子阻止重新绑定
            SetItemUnbinded(item->GetGUID().GetCounter(), true);
            item->SetBinding(false);
            item->SetState(ITEM_CHANGED, player);
            player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());
            player->GetSession()->SendAreaTriggerMessage("成功解除物品绑定");
            sReq->Des(player, unbind.reqId, item->GetCount());
        }

        CloseGossipMenuFor(player);
        return;
    }

    CloseGossipMenuFor(player);
}

// ==================================================================================================
// 升级 / 强化
// ==================================================================================================
void ItemMod::ExchangeItem(Player* player, Item* item, uint32 update)
{
    // ★ 局部名遮蔽(批 3): 走公开访问器。
    auto const& ItemExchangeInfo = ItemMod::GetItemExchangeTable();

    for (ItemExchangeTemplate const& exchange : ItemExchangeInfo)
    {
        if (update != exchange.flag)
            continue;

        if (item->GetEntry() != exchange.item)
            continue;

        if (!sReq->Check(player, exchange.reqId))
            continue;

        uint32 vipRate = 0;
        uint32 hrRate = 0;
        GetInjectRate(player,
                      update == 0 ? ITEMMOD_RATE_ITEM_EXCHANGE_0 : ITEMMOD_RATE_ITEM_EXCHANGE_1,
                      vipRate, hrRate);

        uint32 rate = exchange.chance + vipRate + hrRate;

        if (rate < 100)
            rate += (update == 0) ? GetRateAndDes(player, RATE_ITEM_EXCHANGE_0)
                                  : GetRateAndDes(player, RATE_ITEM_EXCHANGE_1);

        if (urand(1, 100) > rate)
        {
            uint32 expItemId = item->GetEntry();

            std::ostringstream oss;
            oss << sCF->GetItemLink(item, player->GetSession());
            oss << "升级失败";

            if (exchange.destroyOnFail)
            {
                player->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
                oss << ",被摧毁！";
            }

            player->GetSession()->SendAreaTriggerMessage(oss.str());

            if (exchange.destroyOnFail)
                sReq->Des(player, exchange.reqId, 1, expItemId);
            else
                sReq->Des(player, exchange.reqId);

            sRew->Rew(player, exchange.rewIdOnFail);

            CloseGossipMenuFor(player);
            return;
        }

        Item* exchangeItem = AddItem(player, exchange.exchangeditem, 1);
        if (!exchangeItem)
        {
            CloseGossipMenuFor(player);
            return;
        }

        if (exchange.keepEnchant)   // 保留附魔效果
        {
            for (uint8 slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
            {
                uint32 enchantId = item->GetEnchantmentId(EnchantmentSlot(slot));

                if (sSpellItemEnchantmentStore.LookupEntry(enchantId))
                {
                    player->ApplyEnchantment(exchangeItem, EnchantmentSlot(slot), false);
                    exchangeItem->SetEnchantment(EnchantmentSlot(slot), enchantId, 0, 0);
                    player->ApplyEnchantment(exchangeItem, EnchantmentSlot(slot), true);
                }
            }
        }

        player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());
        uint32 expItemId = item->GetEntry();
        player->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
        sReq->Des(player, exchange.reqId, 1, expItemId);
        player->GetSession()->SendAreaTriggerMessage("升级成功");
        CloseGossipMenuFor(player);
        return;
    }

    CloseGossipMenuFor(player);
}

// ==================================================================================================
// 发物品 (序位 19 RandomEnchant 依赖, 语义不可更改)
// ==================================================================================================
Item* ItemMod::AddItem(Player* player, uint32 itemId, uint32 count)
{
    uint32 noSpaceForCount = 0;
    ItemPosCountVec dest;
    InventoryResult msg = player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, itemId, count, &noSpaceForCount);
    if (msg != EQUIP_ERR_OK)
        count -= noSpaceForCount;

    if (count == 0 || dest.empty())
    {
        if (dest.empty())
            ChatHandler(player->GetSession()).SendNotification(
                std::string_view("背包已满, 或升级后的物品已存在且唯一!"));
        return nullptr;
    }

    Item* item = player->StoreNewItem(dest, itemId, true, Item::GenerateItemRandomPropertyId(itemId));
    if (!item)
    {
        ChatHandler(player->GetSession()).SendNotification(
            std::string_view("失败, 请检查是否升级后的物品存在且唯一!"));
        return nullptr;
    }

    player->SendNewItem(item, count, true, false);
    return item;
}

// ==================================================================================================
// 移除宝石列表
// ==================================================================================================
void ItemMod::AddGemList(Player* player, Item* item)
{
    bool gemExist = false;

    for (RemoveGemTemplate const& removeGem : RemoveGemInfo)
    {
        for (uint8 slot = SOCK_ENCHANTMENT_SLOT; slot < SOCK_ENCHANTMENT_SLOT + MAX_GEM_SOCKETS; ++slot)
        {
            std::string gemName = GetGemName(item, slot);
            uint32 gemId = getGemId(item, slot);

            if (gemId != 0 && gemId == removeGem.entry)
            {
                gemExist = true;
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, gemName, senderValue(slot, gemId), ACTION_ITEM_REMOVEGEM,
                                 sReq->Notice(player, removeGem.reqId, sCF->GetItemLink(gemId), "移除",
                                              1, removeGem.chance,
                                              ITEMMOD_RATE_GEM_REMOVE, ITEMMOD_RATE_GEM_REMOVE),
                                 sReq->Golds(removeGem.reqId), false);
            }
        }
    }

    if (!gemExist)
    {
        CloseGossipMenuFor(player);
        return;
    }

    SendItemModMenu(player);
}

// ==================================================================================================
// 鉴定 / 炼化入口
// ==================================================================================================
bool ItemMod::AddIdentifyMenu(Player* player, Item* item)
{
    bool flag = false;

    for (uint8 slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
    {
        if (GetIdentifyGroupId(item->GetEntry(), EnchantmentSlot(slot)) == 0)
            continue;

        uint32 reqId = 0;
        std::string gossipText;
        bool slotHasEnchant = false;

        GetIdentifyInfo(item->GetEntry(), EnchantmentSlot(slot), reqId, gossipText, slotHasEnchant);

        SpellItemEnchantmentEntry const* info =
            sSpellItemEnchantmentStore.LookupEntry(item->GetEnchantmentId(EnchantmentSlot(slot)));

        if (slotHasEnchant && !info)
            continue;

        flag = true;

        std::ostringstream oss;

        if (info)
        {
            // 旧核心 sDBCCreate->RepStr(str, "|cFF00FF00", "") / (str, "|r", "")
            std::string str = info->description[4];
            ReplaceAll(str, "|cFF00FF00", "");
            ReplaceAll(str, "|r", "");
            oss << sString->GetText(CORE_STR_TYPES(STR_IDENTIFY)) << str;
        }
        else
            oss << sString->GetText(CORE_STR_TYPES(STR_IDENTIFY)) << "获得新的属性";

        if (!gossipText.empty())
            oss << "\n" << gossipText;

        AddGossipItemFor(player, GOSSIP_ICON_CHAT, oss.str(), slot, ACTION_ITEM_IDENTIFY,
                         sReq->Notice(player, reqId, "重新炼化", sCF->GetItemLink(item->GetEntry())),
                         sReq->Golds(reqId), false);
    }

    return flag;
}

// ==================================================================================================
// 移除宝石
// ==================================================================================================
void ItemMod::RemoveGem(Player* player, Item* item, uint32 sender)
{
    uint32 gemId = getGemId(sender);
    uint8 slot = getSlot(sender);

    for (RemoveGemTemplate const& removeGem : RemoveGemInfo)
    {
        if (gemId != removeGem.entry)
            continue;

        if (!sReq->Check(player, removeGem.reqId))
            continue;

        uint32 vipRate = 0;
        uint32 hrRate = 0;
        GetInjectRate(player, ITEMMOD_RATE_GEM_REMOVE, vipRate, hrRate);

        uint32 rate = removeGem.chance + vipRate + hrRate;

        if (rate < 100)
            rate += GetRateAndDes(player, RATE_GEM_REMOVE);

        if (urand(1, 100) > rate)
        {
            sReq->Des(player, removeGem.reqId);
            player->GetSession()->SendAreaTriggerMessage("移除失败");
            AddGemList(player, item);
            return;
        }

        player->ApplyEnchantment(item, EnchantmentSlot(slot), false);
        item->ClearEnchantment(EnchantmentSlot(slot));
        player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());
        player->AddItem(gemId, 1);
        player->GetSession()->SendAreaTriggerMessage("移除成功");
        sReq->Des(player, removeGem.reqId);
        player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());
        AddGemList(player, item);
        return;
    }

    CloseGossipMenuFor(player);
}

// ==================================================================================================
// 移除附魔
// ==================================================================================================
void ItemMod::RemoveItemEnchant(Player* player, Item* item, uint8 slot, uint32 enchantId)
{
    // ★ 局部名遮蔽(批 3): 走公开访问器。
    auto const& UpgradeVec = ItemMod::GetUpgradeTable();

    SpellItemEnchantmentEntry const* info = sSpellItemEnchantmentStore.LookupEntry(enchantId);

    if (!info)
    {
        CloseGossipMenuFor(player);
        return;
    }

    for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
        if (enchantId == upgrade.enchantId)
            sRew->Rew(player, upgrade.removeEnchantRewId);

    player->ApplyEnchantment(item, EnchantmentSlot(slot), false);
    item->ClearEnchantment(EnchantmentSlot(slot));
    player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());
    std::string text = "移除" + ENCHANT_NAME_STRING + info->description[4];
    player->GetSession()->SendAreaTriggerMessage(text);
    AddItemCurrEnchantList(player, item);
}

// ==================================================================================================
// 移除未定义附魔
//
// 注意: 旧核心此处只检查了金币是否足够, 却**没有真的扣钱**(无 ModifyMoney 调用), 属旧核心的
//       既有行为, 这里原样保留(不"顺手修好", 以免与线上表现不一致)。
// ==================================================================================================
void ItemMod::RemoveUndefinEnchant(Player* player, Item* item, uint8 slot, uint32 /*enchantId*/)
{
    if (!player->HasEnoughMoney(100 * GOLD))
    {
        ChatHandler(player->GetSession()).SendNotification(std::string_view("你没有足够的金钱"));
        return;
    }

    player->ApplyEnchantment(item, EnchantmentSlot(slot), false);
    item->ClearEnchantment(EnchantmentSlot(slot));
    player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());
    player->GetSession()->SendAreaTriggerMessage("移除附魔");
    CloseGossipMenuFor(player);
}

// ==================================================================================================
// 鉴定 / 炼化(刷新附魔)
// ==================================================================================================
void ItemMod::RefreshItem(Player* player, Item* item, EnchantmentSlot slot)
{
    uint32 enchantId = GetIdentifyEnchantId(item->GetEntry(), slot);
    uint32 reqId = 0;
    std::string gossipText;
    bool slotHasEnchant = false;

    GetIdentifyInfo(item->GetEntry(), slot, reqId, gossipText, slotHasEnchant);

    if (sReq->Check(player, reqId))
    {
        player->ApplyEnchantment(item, slot, false);
        item->SetEnchantment(slot, enchantId, 0, 0);
        player->ApplyEnchantment(item, slot, true);

        item->SetBinding(true);
        item->SetNotRefundable(player);

        WorldPacket data(SMSG_ITEM_REFUND_INFO_RESPONSE, 8 + 4 + 4 + 4 + 4 * 4 + 4 * 4 + 4 + 4);
        data << item->GetGUID().GetRawValue();    // item guid
        data << uint32(0);                  // money cost
        data << uint32(0);                  // honor point cost
        data << uint32(0);                  // arena point cost
        for (uint8 i = 0; i < MAX_ITEM_EXTENDED_COST_REQUIREMENTS; ++i)  // item cost data
        {
            data << uint32(0);
            data << uint32(0);
        }
        data << uint32(0);
        data << uint32(0);
        player->GetSession()->SendPacket(&data);

        sReq->Des(player, reqId);
        player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());

        if (SpellItemEnchantmentEntry const* info = sSpellItemEnchantmentStore.LookupEntry(enchantId))
        {
            player->GetSession()->SendAreaTriggerMessage(
                Acore::StringFormat("{}|cFF00FF00获得|r{}", sCF->GetItemLink(item->GetEntry()), info->description[4]));
        }
    }

    // << 返回 >> 祭炼菜单
    AddCastMenu(player, item);
}
