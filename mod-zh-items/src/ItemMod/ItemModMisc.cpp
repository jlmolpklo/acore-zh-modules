#include "ItemMod.h"

#include <algorithm>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Chat.h"
#include "Common.h"
#include "CommonFunc.h"
#include "DBCStores.h"
#include "DBCStructure.h"
#include "ItemModState.h"
#include "ItemTemplate.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "Requirement.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"

// ==================================================================================================
// 物品改造 (ItemMod) —— 武器永久附魔 / 项链成长 / 鉴定模板
//
// 旧核心:
//   xiaohuaiazcore/.../Custom/ItemMod/WeaponPermEnchant.cpp  (203 行)
//   xiaohuaiazcore/.../Custom/ItemMod/NeckUp.cpp             (57 行)
//   xiaohuaiazcore/.../Custom/ItemMod/CreationEnchant.cpp    (GenerateEnchantId /
//                                                             GetIdentifyGroupId /
//                                                             GetIdentifyEnchantId / GetIdentifyInfo)
//
// --------------------------------------------------------------------------------------------------
// 状态替换
//   player->WeaponVec               -> ItemModPlayerState::weaponPermBackup
//   player->isInLookupPermEnchant   -> ItemModPlayerState::inLookupPermEnchant
//   player->lookupPermEnchantTimer  -> ItemModPlayerState::lookupPermEnchantTimer
//   player->flag_i / rowId / pageId -> ItemModPlayerState::page
//
// 翻页改写说明(与 ExtraEquipment 序位 18 的既有约定一致):
//   旧核心 AddWeaponPermList 用 flag_i / rowId / pageId 三个字段互相补偿来翻页
//   (next 分支 rowId++ 到 MAX_ROWS_COUNT 时置 0 并 break; prev 分支 flag_i -= 2*MAX_ROWS_COUNT;
//    末尾还有一段 `rowId < MAX_ROWS_COUNT && rowId != 0 && pageId != 1` 的补正)。
//   该写法在候选数恰为 MAX_ROWS_COUNT 整数倍时会出现翻页死角。这里改为 0 基页码 page,
//   直接按 [page*MAX_ROWS_COUNT, +MAX_ROWS_COUNT) 切片, 并据"是否还有下一页/上一页"决定按钮,
//   是等价但无死角的实现(见 ItemModMenu.cpp 的 gossip 分发)。
//
// --------------------------------------------------------------------------------------------------
// 已知差异
//   [4] 旧核心 `LookupWeaponPermEnchant` 末尾设置了 player->isInLookupPermEnchant 与
//       lookupPermEnchantTimer, 用于"查看光效 N 秒后自动还原"。旧核心是在 Player::Update 里
//       自减该 timer 的(核心改动)。新核心无对应钩子, 因此这里:
//         - 仍然记录备份(weaponPermBackup)与状态, 保证"重新打开菜单/登出时还原"生效;
//         - 但**不再有 N 秒自动还原**(该行为依赖核心 Update 循环), 记录为已知差异。
//       实际影响很小: 旧核心在 AddWeaponPermList 开头就会走 RecoverWeaponPermEnchant 路径
//       还原(通过重新打开菜单), 而登出还原在 OnPlayerLogout 里保留。
// ==================================================================================================

namespace
{
    void SendWeaponPermMenu(Player* player)
    {
        player->PlayerTalkClass->GetGossipMenu().SetMenuId(MENU_ID);
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
    }
}

// ==================================================================================================
// 武器永久附魔: 还原备份
// ==================================================================================================
void ItemMod::RecoverWeaponPermEnchant(Player* player)
{
    ItemModPlayerState* state = GetItemModState(player);
    if (!state)
        return;

    for (ItemModWeaponPermBackup const& backup : state->weaponPermBackup)
    {
        // 旧核心存的是 Item*, 这里存 GUID, 使用前解析 —— 物品可能已被销毁/移动
        Item* item = player->GetItemByGuid(backup.itemGuid);
        if (!item)
            continue;

        player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, false);
        item->SetEnchantment(PERM_ENCHANTMENT_SLOT, backup.enchantId, 0, 0);
        player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, true);
    }

    state->weaponPermBackup.clear();
    state->inLookupPermEnchant = false;
    state->lookupPermEnchantTimer = 0;
}

// ==================================================================================================
// 武器永久附魔: 列表
// ==================================================================================================
void ItemMod::AddWeaponPermList(Player* player, Item* item)
{
    ItemModPlayerState* state = GetItemModState(player, true);
    if (!state)
        return;

    uint32 currEnchantId = item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT);

    SetFilterVec(player, item, ITEM_ENCHANT_WEAPON_PERM, 0);

    uint32 len = uint32(FilterVec.size());
    bool undefineEnchant = true;

    for (uint32 i = 0; i < len; ++i)
        if (currEnchantId && currEnchantId == FilterVec[i].enchantId)
        {
            undefineEnchant = false;
            break;
        }

    std::ostringstream ossCurrEnchant;
    if (currEnchantId)
        ossCurrEnchant << "[当前：" << GetItemEnchantDescription(player, currEnchantId) << "]";

    if (undefineEnchant && currEnchantId)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, ossCurrEnchant.str(),
                         senderValue(PERM_ENCHANTMENT_SLOT, currEnchantId), ACTION_REMOVE_ENCHANT_UNDEFINE,
                         "移除光效", DEFAULT_REMOVE_ENCHANT_GOLDS * GOLD, false);

    if (!undefineEnchant && currEnchantId)
        for (uint32 i = 0; i < len; ++i)
            if (currEnchantId == FilterVec[i].enchantId)
            {
                AddGossipItemFor(player, GOSSIP_ICON_CHAT, ossCurrEnchant.str(),
                                 senderValue(PERM_ENCHANTMENT_SLOT, currEnchantId), ACTION_ITEM_REMOVE_ENCHANT,
                                 "移除光效" + sCF->GetItemLink(item->GetEntry()), 0, false);
                break;
            }

    // ---- 分页切片(替代旧核心 flag_i/rowId/pageId 的三字段补偿) ----
    uint32 const perPage = MAX_ROWS_COUNT;
    uint32 start = state->page * perPage;
    if (start >= len && state->page > 0)
    {
        // 候选数变少导致页码越界时回退到最后一页, 避免出现空菜单
        state->page = (len > 0) ? (len - 1) / perPage : 0;
        start = state->page * perPage;
    }
    uint32 end = std::min<uint32>(len, start + perPage);

    for (uint32 i = start; i < end; ++i)
        if (currEnchantId != FilterVec[i].enchantId)
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetItemEnchantDescription(player, FilterVec[i].enchantId),
                             FilterVec[i].enchantId, ACTION_WEAPON_LOOKUPANDBUY_SHOW);

    if (end < len)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "下页", GOSSIP_SENDER_MAIN,
                         ACTION_WEAPON_PERMENCHANT_NEXT_MENU_SHOW);

    if (state->page > 0)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "上页", GOSSIP_SENDER_MAIN, ACTION_PREV_PAGE);

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "返回", GOSSIP_SENDER_MAIN, ACTION_MAINMENU_BACK);
    SendWeaponPermMenu(player);
}

// ==================================================================================================
// 武器永久附魔: 查看/购买入口
// ==================================================================================================
void ItemMod::LookupOrBuyWeaponPermEnchant(Player* player, Item* item, uint32 sender)
{
    uint32 reqId = 0;

    for (FilterTemplate const& filter : FilterVec)
        if (sender == filter.enchantId)
        {
            reqId = filter.enchantReqId;
            break;
        }

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "购买", sender, ACTION_WEAPONPERM_BUY,
                     sReq->Notice(player, reqId, sCF->GetItemLink(item->GetEntry()), "附加光效"),
                     sReq->Golds(reqId), false);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "查看", sender, ACTION_WEAPONPERM_LOOKUP);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "返回", GOSSIP_SENDER_MAIN,
                     ACTION_WEAPON_PERMENCHANT_CURR_MENU_SHOW);
    SendWeaponPermMenu(player);
}

// ==================================================================================================
// 武器永久附魔: 预览(临时套用 + 备份原附魔)
// ==================================================================================================
void ItemMod::LookupWeaponPermEnchant(Player* player, Item* item, uint32 enchantId)
{
    if (!item->IsEquipped())
    {
        ChatHandler(player->GetSession()).PSendSysMessage("请先装备这件武器!");
        return;
    }

    ItemModPlayerState* state = GetItemModState(player, true);
    if (!state)
        return;

    uint32 reqId = 0;
    for (FilterTemplate const& filter : FilterVec)
        if (enchantId == filter.enchantId)
        {
            reqId = filter.enchantReqId;
            break;
        }

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "购买", enchantId, ACTION_WEAPONPERM_BUY,
                     sReq->Notice(player, reqId, sCF->GetItemLink(item->GetEntry()), "附加光效"),
                     sReq->Golds(reqId), false);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "查看", enchantId, ACTION_WEAPONPERM_LOOKUP);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "返回", GOSSIP_SENDER_MAIN,
                     ACTION_WEAPON_PERMENCHANT_CURR_MENU_SHOW);
    SendWeaponPermMenu(player);

    // 旧核心用 Item* 去重, 这里比 GUID
    ObjectGuid itemGuid = item->GetGUID();
    bool inVec = false;
    for (ItemModWeaponPermBackup const& backup : state->weaponPermBackup)
        if (itemGuid == backup.itemGuid)
        {
            inVec = true;
            break;
        }

    if (!inVec)
    {
        ItemModWeaponPermBackup backup;
        backup.enchantId = item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT);
        backup.itemGuid  = itemGuid;
        state->weaponPermBackup.push_back(backup);

        ChatHandler(player->GetSession()).PSendSysMessage(
            "pushback <------- item:{} -- currEnchantId:{}", item->GetEntry(), backup.enchantId);
    }

    player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, false);
    item->SetEnchantment(PERM_ENCHANTMENT_SLOT, enchantId, LOOKUP_WEAPON_PERM_SECONDS * IN_MILLISECONDS, 0);
    player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, true);
    ChatHandler(player->GetSession()).PSendSysMessage("光效将在{}后或重新打开菜单时消失！",
                                                      LOOKUP_WEAPON_PERM_SECONDS);

    state->inLookupPermEnchant = true;
    state->lookupPermEnchantTimer = 0;
}

// ==================================================================================================
// 武器永久附魔: 购买
// ==================================================================================================
void ItemMod::BuyWeaponPermEnchant(Player* player, Item* item, uint32 enchantId)
{
    uint32 reqId = 0;

    for (FilterTemplate const& filter : FilterVec)
        if (enchantId == filter.enchantId)
        {
            reqId = filter.enchantReqId;
            break;
        }

    if (!sReq->Check(player, reqId))
        return;

    player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, false);
    item->SetEnchantment(PERM_ENCHANTMENT_SLOT, enchantId, 0, 0);
    player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, true);
    player->CastSpell(player, VISUAL_SPELL_ID, true, nullptr, nullptr, player->GetGUID());
    sReq->Des(player, reqId);
    CloseGossipMenuFor(player);

    // 购买过光效的物品从备份中移除, 这样查看结束后不会再被还原
    if (ItemModPlayerState* state = GetItemModState(player))
    {
        ObjectGuid itemGuid = item->GetGUID();
        for (auto itr = state->weaponPermBackup.begin(); itr != state->weaponPermBackup.end();)
        {
            if (itr->itemGuid == itemGuid)
                itr = state->weaponPermBackup.erase(itr);
            else
                ++itr;
        }
    }
}

// ==================================================================================================
// 项链成长
//
// 旧核心由外部(怪物/事件)按 isPVP 调用: 非 PVP 有 30% 几率成长, PVP 必成长。
// 项链附魔ID 落在两段区间内(AT: 100001~110000 / SP: 110001~120000), 每次 +1。
// ==================================================================================================
#define NECKUP_AT_ID_START 100001
#define NECKUP_AT_ID_END   110000
#define NECKUP_SP_ID_START 110001
#define NECKUP_SP_ID_END   120000

#define NECKUP_AT_ITEM_ENTRY 3
#define NECKUP_SP_ITEM_ENTRY 38662

void ItemMod::NeckUp(Player* player, bool isPVP)
{
    if (!isPVP && urand(0, 100) > 30)
        return;

    Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_NECK);
    if (!item)
        return;

    uint32 itemEntry = item->GetEntry();
    if (itemEntry != NECKUP_AT_ITEM_ENTRY && itemEntry != NECKUP_SP_ITEM_ENTRY)
        return;

    uint32 enchantId = item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT);

    uint32 idStart = 0;
    uint32 idEnd = 0;

    if (itemEntry == NECKUP_AT_ITEM_ENTRY)
    {
        idStart = NECKUP_AT_ID_START;
        idEnd   = NECKUP_AT_ID_END;
    }
    else
    {
        idStart = NECKUP_SP_ID_START;
        idEnd   = NECKUP_SP_ID_END;
    }

    if (enchantId < idStart)
        enchantId = idStart;
    else
        ++enchantId;

    if (enchantId > idEnd)
        return;

    player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, false);
    item->SetEnchantment(PERM_ENCHANTMENT_SLOT, enchantId, 0, 0);
    player->ApplyEnchantment(item, PERM_ENCHANTMENT_SLOT, true);
}

// ==================================================================================================
// 自带附魔抽取 (旧 CreationEnchant.cpp)
//
// 序位 19 RandomEnchant 已依赖本函数(刷新自带附魔), 序位 20 起由 MiscScript::OnItemCreate
// 在物品创建时调用, 复刻旧核心对 Item::Create 的补丁:
//     for (slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
//         if (uint32 id = sItemMod->GenerateEnchantId(itemProto->ItemId, slot))
//             if (sSpellItemEnchantmentStore.LookupEntry(id))
//                 SetEnchantment(slot, id, 0, 0);
// ==================================================================================================
uint32 ItemMod::GenerateEnchantId(uint32 entry, uint8 slot)
{
    if (!sObjectMgr->GetItemTemplate(entry))
        return 0;

    // ★ 局部名遮蔽(批 2): 原 `extern` 已收进 `ItemMod.cpp` 匿名命名空间 ⇒ 走公开访问器, 各取一次引用。
    auto const& CreateEnchantVec = GetCreateEnchantTable();
    auto const& EnchantGroupVec  = GetEnchantGroupTable();

    int32 groupId = -1;
    float chance  = 0.0f;

    for (CreateEnchantTemplate const& create : CreateEnchantVec)
    {
        if (entry == create.entry && slot == create.slot)
        {
            groupId = int32(create.groupId);
            chance  = create.chance;
            break;
        }
    }

    // 未配置 或 未命中自带附魔几率 ⇒ 该槽位不附魔
    if (groupId < 0 || !roll_chance_f(chance))
        return 0;

    // 同一附魔ID 只保留一次(旧核心用 unordered_map::insert, 先出现者胜)
    std::unordered_map<uint32, float> enchantIdMap;
    for (EnchantGroupTemplate const& group : EnchantGroupVec)
        if (uint32(groupId) == group.groupId)
            enchantIdMap.insert(std::make_pair(group.enchantId, group.chance));

    if (enchantIdMap.empty())
        return 0;

    std::vector<std::pair<uint32, float>> candidates(enchantIdMap.begin(), enchantIdMap.end());

    // 旧核心按 chance 升序排序后再做前缀和抽取; 保留该顺序, 保证与线上表现一致
    std::sort(candidates.begin(), candidates.end(),
              [](std::pair<uint32, float> const& x, std::pair<uint32, float> const& y)
              {
                  return x.second < y.second;
              });

    float sum = 0.0f;
    for (std::pair<uint32, float> const& c : candidates)
        sum += c.second;

    float roll = frand(0.0f, sum);

    sum = 0.0f;
    for (std::pair<uint32, float> const& c : candidates)
    {
        sum += c.second;
        if (roll <= sum)
            return c.first;
    }

    return 0;
}

// ==================================================================================================
// 鉴定 / 炼化模板查询 (旧 CreationEnchant.cpp)
// ==================================================================================================
uint32 ItemMod::GetIdentifyGroupId(uint32 entry, EnchantmentSlot slot)
{
    if (!sObjectMgr->GetItemTemplate(entry))
        return 0;

    // ★ 局部名遮蔽(批 2 / 批 3): 走公开访问器, 各取一次引用(见 ItemMod.h 的"跨文件读者访问口")。
    auto const& EnchantGroupVec = GetEnchantGroupTable();
    auto const& IdentifyVec     = GetIdentifyTable();      // 批 3

    uint32 groupId = 0;

    for (IdentifyTemplate const& identify : IdentifyVec)
    {
        if (identify.entry == entry && identify.slot == uint32(slot))
        {
            groupId = identify.groupId;
            break;
        }
    }

    // 旧核心此处只确认"该 groupId 在附魔组里至少有一条", 不取具体值
    for (EnchantGroupTemplate const& group : EnchantGroupVec)
        if (groupId == group.groupId)
            return groupId;

    return 0;
}

uint32 ItemMod::GetIdentifyEnchantId(uint32 entry, EnchantmentSlot slot)
{
    uint32 groupId = GetIdentifyGroupId(entry, slot);
    if (groupId == 0)
        return 0;

    // ★ 局部名遮蔽(批 2): 走公开访问器, 取一次引用(见 ItemMod.h 的"跨文件读者访问口")。
    auto const& EnchantGroupVec = GetEnchantGroupTable();

    // 同一附魔ID 只保留一次(旧核心用 unordered_map::insert, 先出现者胜)
    std::unordered_map<uint32, float> enchantIdMap;
    for (EnchantGroupTemplate const& group : EnchantGroupVec)
        if (groupId == group.groupId)
            enchantIdMap.insert(std::make_pair(group.enchantId, group.chance));

    if (enchantIdMap.empty())
        return 0;

    std::vector<std::pair<uint32, float>> candidates(enchantIdMap.begin(), enchantIdMap.end());

    // 旧核心按 chance 升序排序后再做前缀和抽取; 保留该顺序, 保证与线上表现一致
    std::sort(candidates.begin(), candidates.end(),
              [](std::pair<uint32, float> const& x, std::pair<uint32, float> const& y)
              {
                  return x.second < y.second;
              });

    float sum = 0.0f;
    for (std::pair<uint32, float> const& candidate : candidates)
        sum += candidate.second;

    float random = frand(0.0f, sum);

    sum = 0.0f;
    for (std::pair<uint32, float> const& candidate : candidates)
    {
        sum += candidate.second;
        if (random <= sum)
            return candidate.first;
    }

    return 0;
}

void ItemMod::GetIdentifyInfo(uint32 entry, EnchantmentSlot slot, uint32& reqId,
                              std::string& gossipText, bool& slotHasEnchant)
{
    if (!sObjectMgr->GetItemTemplate(entry))
        return;

    // ★ 局部名遮蔽(批 3): `IdentifyVec` 已收进 `ItemMod.cpp` 匿名命名空间 ⇒ 走公开访问器。
    auto const& IdentifyVec = GetIdentifyTable();

    // 旧核心此处不用 break, 同名多行时以最后一行为准; 保持一致
    for (IdentifyTemplate const& identify : IdentifyVec)
        if (identify.entry == entry && identify.slot == uint32(slot))
        {
            reqId          = identify.reqId;
            gossipText     = identify.gossipText;
            slotHasEnchant = identify.slotHasEnchant;
        }
}
