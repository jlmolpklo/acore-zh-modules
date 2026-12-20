#include "Transmogrification.h"

#include <sstream>

#include "Config.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "SharedDefines.h"
#include "World.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 部位名(硬编码中文, 不依赖 Language.h 的字符串枚举)
// 返回 nullptr 表示该槽位不参与幻化 —— 旧核心以 GetSlotName 是否为空作为"可幻化槽位"判定。
// ==================================================================================================
char const* Transmogrification::GetSlotName(uint8 slot) const
{
    switch (slot)
    {
        case EQUIPMENT_SLOT_HEAD:      return "头部";
        case EQUIPMENT_SLOT_SHOULDERS: return "肩部";
        case EQUIPMENT_SLOT_BODY:      return "衬衣";
        case EQUIPMENT_SLOT_CHEST:     return "胸部";
        case EQUIPMENT_SLOT_WAIST:     return "腰部";
        case EQUIPMENT_SLOT_LEGS:      return "腿部";
        case EQUIPMENT_SLOT_FEET:      return "靴子";
        case EQUIPMENT_SLOT_WRISTS:    return "手腕";
        case EQUIPMENT_SLOT_HANDS:     return "手套";
        case EQUIPMENT_SLOT_BACK:      return "背部";
        case EQUIPMENT_SLOT_MAINHAND:  return "主手武器";
        case EQUIPMENT_SLOT_OFFHAND:   return "副手武器";
        case EQUIPMENT_SLOT_RANGED:    return "远程武器";
        case EQUIPMENT_SLOT_TABARD:    return "战袍";
        default: return nullptr;
    }
}

std::string Transmogrification::GetItemIcon(uint32 entry, uint32 width, uint32 height, int x, int y)
{
    std::ostringstream ss;
    ss << "|TInterface";
    ItemTemplate const* temp = sObjectMgr->GetItemTemplate(entry);
    ItemDisplayInfoEntry const* dispInfo = nullptr;
    if (temp)
    {
        dispInfo = sItemDisplayInfoStore.LookupEntry(temp->DisplayInfoID);
        if (dispInfo)
            ss << "/ICONS/" << dispInfo->inventoryIcon;
    }
    if (!temp && !dispInfo)
        ss << "/InventoryItems/WoWUnknownItem01";
    ss << ":" << width << ":" << height << ":" << x << ":" << y << "|t";
    return ss.str();
}

std::string Transmogrification::GetSlotIcon(uint8 slot, uint32 width, uint32 height, int x, int y)
{
    std::ostringstream ss;
    ss << "|TInterface/PaperDoll/";
    switch (slot)
    {
        case EQUIPMENT_SLOT_HEAD:      ss << "UI-PaperDoll-Slot-Head"; break;
        case EQUIPMENT_SLOT_SHOULDERS: ss << "UI-PaperDoll-Slot-Shoulder"; break;
        case EQUIPMENT_SLOT_BODY:      ss << "UI-PaperDoll-Slot-Shirt"; break;
        case EQUIPMENT_SLOT_CHEST:     ss << "UI-PaperDoll-Slot-Chest"; break;
        case EQUIPMENT_SLOT_WAIST:     ss << "UI-PaperDoll-Slot-Waist"; break;
        case EQUIPMENT_SLOT_LEGS:      ss << "UI-PaperDoll-Slot-Legs"; break;
        case EQUIPMENT_SLOT_FEET:      ss << "UI-PaperDoll-Slot-Feet"; break;
        case EQUIPMENT_SLOT_WRISTS:    ss << "UI-PaperDoll-Slot-Wrists"; break;
        case EQUIPMENT_SLOT_HANDS:     ss << "UI-PaperDoll-Slot-Hands"; break;
        case EQUIPMENT_SLOT_BACK:      ss << "UI-PaperDoll-Slot-Chest"; break;
        case EQUIPMENT_SLOT_MAINHAND:  ss << "UI-PaperDoll-Slot-MainHand"; break;
        case EQUIPMENT_SLOT_OFFHAND:   ss << "UI-PaperDoll-Slot-SecondaryHand"; break;
        case EQUIPMENT_SLOT_RANGED:    ss << "UI-PaperDoll-Slot-Ranged"; break;
        case EQUIPMENT_SLOT_TABARD:    ss << "UI-PaperDoll-Slot-Tabard"; break;
        default: ss << "UI-Backpack-EmptySlot"; break;
    }
    ss << ":" << width << ":" << height << ":" << x << ":" << y << "|t";
    return ss.str();
}

// ==================================================================================================
// 幻化套装预设 (PRESETS)
// ==================================================================================================
#ifdef PRESETS
bool Transmogrification::PresetTransmog(Player* player, Item* itemToTransmogrify, uint32 fakeEntry, uint8 slot)
{
    if (!GetEnableSets() || !player || !itemToTransmogrify || slot >= EQUIPMENT_SLOT_END)
        return false;

    if (!CanTransmogrifyItemWithItem(player, itemToTransmogrify->GetTemplate(), sObjectMgr->GetItemTemplate(fakeEntry)))
        return false;

    if (GetFakeEntry(itemToTransmogrify->GetGUID()))
        DeleteFakeEntry(player, slot, itemToTransmogrify);

    SetFakeEntry(player, fakeEntry, slot, itemToTransmogrify);

    itemToTransmogrify->UpdatePlayedTime(player);
    itemToTransmogrify->SetOwnerGUID(player->GetGUID());
    itemToTransmogrify->SetNotRefundable(player);
    itemToTransmogrify->ClearSoulboundTradeable(player);
    return true;
}

bool Transmogrification::GetEnableSets() const
{
    return EnableSets;
}

uint8 Transmogrification::GetMaxSets() const
{
    return MaxTransSets;
}

float Transmogrification::GetSetCostModifier() const
{
    return SetCostModifier;
}

int32 Transmogrification::GetSetCopperCost() const
{
    return SetCopperCost;
}

bool Transmogrification::GetEnableSetInfo() const
{
    return EnableSetInfo;
}

uint32 Transmogrification::GetSetNpcText() const
{
    return SetNpcText;
}

void Transmogrification::LoadPlayerSets(ObjectGuid pGUID)
{
    for (auto& [presetID, slots] : presetByID[pGUID])
    {
        (void)presetID;
        slots.clear();
    }
    presetByID[pGUID].clear();
    presetByName[pGUID].clear();

    QueryResult result = CharacterDatabase.Query(
        "SELECT 预设编号, 预设名称, 预设数据 FROM _幻化套装 WHERE 角色GUID = {}", pGUID.GetCounter());
    if (!result)
        return;

    do
    {
        Field* fields = result->Fetch();
        uint8 presetID = fields[0].Get<uint8>();
        std::string setName = fields[1].Get<std::string>();
        std::string setData = fields[2].Get<std::string>();

        std::istringstream dataStream(setData);
        while (dataStream.good())
        {
            uint32 slot = 0;
            uint32 entry = 0;
            dataStream >> slot >> entry;
            if (dataStream.fail())
                break;
            if (slot >= EQUIPMENT_SLOT_END)
                continue;
            if (sObjectMgr->GetItemTemplate(entry))
                presetByID[pGUID][presetID][static_cast<uint8>(slot)] = entry;
        }

        if (!presetByID[pGUID][presetID].empty())
            presetByName[pGUID][presetID] = setName;
        else
        {
            presetByID[pGUID].erase(presetID);
            CharacterDatabase.Execute("DELETE FROM _幻化套装 WHERE 角色GUID = {} AND 预设编号 = {}",
                pGUID.GetCounter(), uint32(presetID));
        }
    } while (result->NextRow());
}

void Transmogrification::UnloadPlayerSets(ObjectGuid pGUID)
{
    for (auto& [presetID, slots] : presetByID[pGUID])
    {
        (void)presetID;
        slots.clear();
    }
    presetByID[pGUID].clear();
    presetByName[pGUID].clear();
}
#endif

// ==================================================================================================
// 物品链接
// ==================================================================================================
namespace
{
    // ItemQualityColors[] 只有 MAX_ITEM_QUALITY 项。ItemTemplate::Quality 是 DB 直读的 uint32,
    // 脏数据(>7)会让旧核心的 ItemQualityColors[temp->Quality] 越界读。这里夹取到合法区间,
    // 不改变任何合法数据的显示结果。
    uint32 SafeQuality(uint32 quality)
    {
        return quality < MAX_ITEM_QUALITY ? quality : uint32(ITEM_QUALITY_POOR);
    }
}

std::string Transmogrification::GetItemLink(Item* item, WorldSession* session)
{
    ItemTemplate const* temp = item->GetTemplate();
    if (!temp)
        return "";

    int32 locIdx = session ? int32(session->GetSessionDbLocaleIndex()) : int32(DEFAULT_LOCALE);
    std::string name = temp->Name1;

    // 旧核心原文为: suffix[(name != temp->Name1) ? loc_idx : DEFAULT_LOCALE]
    // 其名称本地化查找(ObjectMgr::GetLocaleString)被注释掉了, 因此 name 恒等于 temp->Name1,
    // 下标实际恒取 DEFAULT_LOCALE。这里保持同一取法, 不要"顺手"改成客户端语区 ——
    // 否则线上物品链接会从"中文名 + 英文后缀"变成"中文名 + 中文后缀"。
    int32 suffixLocale = (name != temp->Name1) ? locIdx : int32(DEFAULT_LOCALE);

    if (int32 itemRandPropId = item->GetItemRandomPropertyId())
    {
        char const* suffixText = nullptr;
        if (itemRandPropId < 0)
        {
            if (ItemRandomSuffixEntry const* itemRandEntry = sItemRandomSuffixStore.LookupEntry(-itemRandPropId))
                suffixText = itemRandEntry->Name[suffixLocale];
        }
        else
        {
            if (ItemRandomPropertiesEntry const* itemRandEntry = sItemRandomPropertiesStore.LookupEntry(itemRandPropId))
                suffixText = itemRandEntry->Name[suffixLocale];
        }
        if (suffixText && *suffixText)
        {
            name += " ";
            name += suffixText;
        }
    }

    // 末尾字段为物品等级(客户端缩放显示用); 旧核心取 owner 等级, 这里补空指针保护
    uint32 ownerLevel = 0;
    if (Player* owner = item->GetOwner())
        ownerLevel = owner->GetLevel();

    std::ostringstream oss;
    oss << "|c" << std::hex << ItemQualityColors[SafeQuality(temp->Quality)] << std::dec <<
        "|Hitem:" << temp->ItemId << ":" <<
        item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) << ":" <<
        item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT) << ":" <<
        item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_2) << ":" <<
        item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_3) << ":" <<
        item->GetEnchantmentId(BONUS_ENCHANTMENT_SLOT) << ":" <<
        item->GetItemRandomPropertyId() << ":" << item->GetItemSuffixFactor() << ":" <<
        ownerLevel << "|h[" << name << "]|h|r";
    return oss.str();
}

std::string Transmogrification::GetItemLink(uint32 entry, WorldSession* session)
{
    ItemTemplate const* temp = sObjectMgr->GetItemTemplate(entry);
    if (!temp)
        return "";

    // 与旧核心一致: 本地化名称查找被注释保留, 暂用默认语区名
    (void)session;

    std::ostringstream oss;
    oss << "|c" << std::hex << ItemQualityColors[SafeQuality(temp->Quality)] << std::dec <<
        "|Hitem:" << entry << ":0:0:0:0:0:0:0:0:0|h[" << temp->Name1 << "]|h|r";
    return oss.str();
}

// ==================================================================================================
// 幻化数据读写
// ==================================================================================================
uint32 Transmogrification::GetFakeEntry(ObjectGuid itemGUID) const
{
    // 与旧核心一致的 O(1) 查找: dataMap[iGUID] -> pGUID, 再 entryMap[pGUID][iGUID]
    auto dataItr = dataMap.find(itemGUID);
    if (dataItr == dataMap.end())
        return 0;

    auto entryItr = entryMap.find(dataItr->second);
    if (entryItr == entryMap.end())
        return 0;

    auto itr = entryItr->second.find(itemGUID);
    if (itr == entryItr->second.end())
        return 0;

    return itr->second;
}

void Transmogrification::DeleteFakeFromDB(ObjectGuid itemGUID, CharacterDatabaseTransaction trans)
{
    auto dataItr = dataMap.find(itemGUID);
    if (dataItr != dataMap.end())
    {
        auto entryItr = entryMap.find(dataItr->second);
        if (entryItr != entryMap.end())
            entryItr->second.erase(itemGUID);
        dataMap.erase(dataItr);
    }

    if (trans)
        trans->Append("DELETE FROM _幻化 WHERE 物品GUID = {}", itemGUID.GetCounter());
    else
        CharacterDatabase.Execute("DELETE FROM _幻化 WHERE 物品GUID = {}", itemGUID.GetCounter());
}

void Transmogrification::DeleteFakeEntry(Player* player, uint8 slot, Item* itemToTransmogr,
                                         CharacterDatabaseTransaction trans)
{
    DeleteFakeFromDB(itemToTransmogr->GetGUID(), trans);
    // 触发 OnPlayerAfterSetVisibleItemSlot -> 钩子回读 GetFakeEntry()==0 -> 恢复原外观
    player->SetVisibleItemSlot(slot, itemToTransmogr);
}

void Transmogrification::SetFakeEntry(Player* player, uint32 newEntry, uint8 slot, Item* itemToTransmogr)
{
    ObjectGuid itemGUID = itemToTransmogr->GetGUID();
    ObjectGuid playerGUID = player->GetGUID();

    // 必须先写内存表再刷新可见槽位: SetVisibleItemSlot 会同步触发钩子回读
    entryMap[playerGUID][itemGUID] = newEntry;
    dataMap[itemGUID] = playerGUID;

    CharacterDatabase.Execute("REPLACE INTO _幻化 (物品GUID, 幻化物品ID, 角色GUID) VALUES ({}, {}, {})",
        itemGUID.GetCounter(), newEntry, playerGUID.GetCounter());

    player->SetVisibleItemSlot(slot, itemToTransmogr);
}

// ==================================================================================================
// 核心幻化逻辑
// ==================================================================================================
TransmogTrinityStrings Transmogrification::Transmogrify(Player* player, ObjectGuid itemGUID, uint8 slot, bool noCost)
{
    if (slot >= EQUIPMENT_SLOT_END)
        return LANG_ERR_TRANSMOG_INVALID_SLOT;

    // 幻化源物品(不传表示取消幻化)
    Item* itemTransmogrifier = nullptr;
    if (itemGUID)
    {
        itemTransmogrifier = player->GetItemByGuid(itemGUID);
        if (!itemTransmogrifier)
            return LANG_ERR_TRANSMOG_MISSING_SRC_ITEM;
    }

    // 被幻化装备(格子上必须存在)
    Item* itemTransmogrified = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
    if (!itemTransmogrified)
        return LANG_ERR_TRANSMOG_MISSING_DEST_ITEM;

    int32 cost = 0;

    if (!itemTransmogrifier) // 还原: 清除幻化(不收费)
    {
        DeleteFakeEntry(player, slot, itemTransmogrified);
        return LANG_ERR_TRANSMOG_OK;
    }

    if (!CanTransmogrifyItemWithItem(player, itemTransmogrified->GetTemplate(), itemTransmogrifier->GetTemplate()))
        return LANG_ERR_TRANSMOG_INVALID_ITEMS;

    if (!noCost)
    {
        cost = int32(GetSpecialPrice(itemTransmogrified->GetTemplate()));
        cost = int32(float(cost) * GetScaledCostModifier()) + GetCopperCost();

        if (!player->HasEnoughMoney(cost))
            return LANG_ERR_TRANSMOG_NOT_ENOUGH_MONEY;

        if (GetRequireToken())
        {
            if (player->GetItemCount(GetTokenEntry()) >= GetTokenAmount())
                player->DestroyItemCount(GetTokenEntry(), GetTokenAmount(), true);
            else
                return LANG_ERR_TRANSMOG_NOT_ENOUGH_TOKENS;
        }
    }

    SetFakeEntry(player, itemTransmogrifier->GetEntry(), slot, itemTransmogrified);

    itemTransmogrified->UpdatePlayedTime(player);
    itemTransmogrified->SetOwnerGUID(player->GetGUID());
    itemTransmogrified->SetNotRefundable(player);
    itemTransmogrified->ClearSoulboundTradeable(player);

    if (itemTransmogrifier->GetTemplate()->Bonding == BIND_WHEN_EQUIPPED ||
        itemTransmogrifier->GetTemplate()->Bonding == BIND_WHEN_USE)
        itemTransmogrifier->SetBinding(true);

    itemTransmogrifier->SetOwnerGUID(player->GetGUID());
    itemTransmogrifier->SetNotRefundable(player);
    itemTransmogrifier->ClearSoulboundTradeable(player);

    // 与旧核心一致: 费用最后统一扣除; 还原外观时 cost==0 不扣
    if (cost)
        player->ModifyMoney(-cost, false);

    return LANG_ERR_TRANSMOG_OK;
}

bool Transmogrification::CanTransmogrifyItemWithItem(Player* player, ItemTemplate const* proto2,
                                                    ItemTemplate const* proto1)
{
    // proto1 = 幻化源(外观来源), proto2 = 被幻化装备
    if (!proto1 || !proto2)
        return false;

    if (proto1->ItemId == proto2->ItemId)
        return false;

    if (!SuitableForTransmogrification(player, proto2) || !SuitableForTransmogrification(player, proto1))
        return false;

    if (proto1->InventoryType == INVTYPE_BAG ||
        proto1->InventoryType == INVTYPE_RELIC ||
        proto1->InventoryType == INVTYPE_FINGER ||
        proto1->InventoryType == INVTYPE_TRINKET ||
        proto1->InventoryType == INVTYPE_AMMO ||
        proto1->InventoryType == INVTYPE_QUIVER)
        return false;

    // 旧核心的"部位兼容表": 命中即放行(允许胸甲<->长袍、单手<->双手等跨部位类型互换)。
    // 必须保留该表, 否则这些跨类型幻化会被后面的 InventoryType 严格相等判定挡掉。
    if ((proto1->InventoryType == INVTYPE_WEAPON && proto2->InventoryType == INVTYPE_WEAPONMAINHAND) ||
        (proto1->InventoryType == INVTYPE_WEAPONMAINHAND && proto2->InventoryType == INVTYPE_WEAPONOFFHAND) ||
        (proto1->InventoryType == INVTYPE_WEAPONMAINHAND && proto2->InventoryType == INVTYPE_2HWEAPON) ||
        (proto1->InventoryType == INVTYPE_WEAPONMAINHAND && proto2->InventoryType == INVTYPE_WEAPON) ||

        (proto1->InventoryType == INVTYPE_WEAPONOFFHAND && proto2->InventoryType == INVTYPE_WEAPONOFFHAND) ||
        (proto1->InventoryType == INVTYPE_WEAPONOFFHAND && proto2->InventoryType == INVTYPE_WEAPONMAINHAND) ||
        (proto1->InventoryType == INVTYPE_WEAPONOFFHAND && proto2->InventoryType == INVTYPE_2HWEAPON) ||
        (proto1->InventoryType == INVTYPE_WEAPONOFFHAND && proto2->InventoryType == INVTYPE_WEAPON) ||

        (proto1->InventoryType == INVTYPE_2HWEAPON && proto2->InventoryType == INVTYPE_WEAPONOFFHAND) ||
        (proto1->InventoryType == INVTYPE_2HWEAPON && proto2->InventoryType == INVTYPE_WEAPONMAINHAND) ||
        (proto1->InventoryType == INVTYPE_2HWEAPON && proto2->InventoryType == INVTYPE_2HWEAPON) ||
        (proto1->InventoryType == INVTYPE_2HWEAPON && proto2->InventoryType == INVTYPE_WEAPON) ||

        (proto1->InventoryType == INVTYPE_WEAPON && proto2->InventoryType == INVTYPE_WEAPON) ||
        (proto1->InventoryType == INVTYPE_WEAPON && proto2->InventoryType == INVTYPE_WEAPONOFFHAND) ||
        (proto1->InventoryType == INVTYPE_WEAPON && proto2->InventoryType == INVTYPE_2HWEAPON) ||

        (proto1->InventoryType == INVTYPE_HEAD && proto2->InventoryType == INVTYPE_HEAD) ||
        (proto1->InventoryType == INVTYPE_SHOULDERS && proto2->InventoryType == INVTYPE_SHOULDERS) ||

        (proto1->InventoryType == INVTYPE_CHEST && proto2->InventoryType == INVTYPE_CHEST) ||
        (proto1->InventoryType == INVTYPE_CHEST && proto2->InventoryType == INVTYPE_ROBE) ||
        (proto1->InventoryType == INVTYPE_ROBE && proto2->InventoryType == INVTYPE_CHEST) ||
        (proto1->InventoryType == INVTYPE_ROBE && proto2->InventoryType == INVTYPE_ROBE) ||

        (proto1->InventoryType == INVTYPE_BODY && proto2->InventoryType == INVTYPE_BODY) ||
        (proto1->InventoryType == INVTYPE_WAIST && proto2->InventoryType == INVTYPE_WAIST) ||
        (proto1->InventoryType == INVTYPE_LEGS && proto2->InventoryType == INVTYPE_LEGS) ||
        (proto1->InventoryType == INVTYPE_FEET && proto2->InventoryType == INVTYPE_FEET) ||
        (proto1->InventoryType == INVTYPE_WRISTS && proto2->InventoryType == INVTYPE_WRISTS) ||
        (proto1->InventoryType == INVTYPE_HANDS && proto2->InventoryType == INVTYPE_HANDS) ||

        (proto1->InventoryType == INVTYPE_RANGED && proto2->InventoryType == INVTYPE_RANGEDRIGHT) ||
        (proto1->InventoryType == INVTYPE_RANGED && proto2->InventoryType == INVTYPE_RANGED) ||
        (proto1->InventoryType == INVTYPE_RANGEDRIGHT && proto2->InventoryType == INVTYPE_RANGEDRIGHT) ||
        (proto1->InventoryType == INVTYPE_RANGEDRIGHT && proto2->InventoryType == INVTYPE_RANGED))
        return true;

    if (proto1->Class != proto2->Class)
        return false;

    if (proto1->InventoryType != proto2->InventoryType)
        return false;

    // 远程武器允许混用子类(弓/枪/弩)
    //
    // 注意: 该分支在旧核心中同样是死代码 —— 命中与否都会走到下面的 return true,
    //       所以它不影响任何幻化结果。保留它是为了与旧核心结构逐行可比。
    // 另: 旧核心声明为 IsRangedWeapon(uint32 Class, uint32 SubClass), 但调用处传的是
    //     (SubClass, Class), 且函数体用的是 `||` 而非 `&&`。本模块统一为参数名与语义一致的
    //     干净实现并传 (Class, SubClass); 因该分支恒不改变返回值, 故不构成行为差异。
    //     若将来要启用这里的判定, 请以"修正后的语义"为准, 不要回抄旧核心的错位写法。
    if (IsRangedWeapon(proto2->Class, proto2->SubClass) && IsRangedWeapon(proto1->Class, proto1->SubClass))
        return true;

    return true;
}

bool Transmogrification::SuitableForTransmogrification(Player* player, ItemTemplate const* proto)
{
    // 与旧核心保持一致: 旧核心本函数首行即 `return true`, 其后的职业/品质过滤为死代码。
    // 这里刻意保留同一语义, 避免迁移后静默改变线上行为(例如白/灰装突然无法幻化)。
    // 如需启用品质过滤, 删除下面两行 return 前的短路, 并放开下方注释块。
    (void)player;
    (void)proto;
    return true;

    /*
    if (!player || !proto)
        return false;

    if (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON)
        return false;

    if (proto->Class == ITEM_CLASS_WEAPON && proto->SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE)
        return false;

    if (IsAllowed(proto->ItemId))
        return true;

    if (IsNotAllowed(proto->ItemId))
        return false;

    if (!IsAllowedQuality(proto->Quality))
        return false;

    return true;
    */
}

uint32 Transmogrification::GetSpecialPrice(ItemTemplate const* proto) const
{
    return proto->SellPrice < 10000 ? 10000 : proto->SellPrice;
}

bool Transmogrification::IsRangedWeapon(uint32 Class, uint32 SubClass) const
{
    return Class == ITEM_CLASS_WEAPON &&
        (SubClass == ITEM_SUBCLASS_WEAPON_BOW ||
         SubClass == ITEM_SUBCLASS_WEAPON_GUN ||
         SubClass == ITEM_SUBCLASS_WEAPON_CROSSBOW);
}

bool Transmogrification::IsAllowed(uint32 entry) const
{
    return Allowed.find(entry) != Allowed.end();
}

bool Transmogrification::IsNotAllowed(uint32 entry) const
{
    return NotAllowed.find(entry) != NotAllowed.end();
}

bool Transmogrification::IsAllowedQuality(uint32 quality) const
{
    switch (quality)
    {
        case ITEM_QUALITY_POOR:      return AllowPoor;
        case ITEM_QUALITY_NORMAL:    return AllowCommon;
        case ITEM_QUALITY_UNCOMMON:  return AllowUncommon;
        case ITEM_QUALITY_RARE:      return AllowRare;
        case ITEM_QUALITY_EPIC:      return AllowEpic;
        case ITEM_QUALITY_LEGENDARY: return AllowLegendary;
        case ITEM_QUALITY_ARTIFACT:  return AllowArtifact;
        case ITEM_QUALITY_HEIRLOOM:  return AllowHeirloom;
        default: return false;
    }
}

bool Transmogrification::GetEnableTransmogInfo() const
{
    return EnableTransmogInfo;
}

uint32 Transmogrification::GetTransmogNpcText() const
{
    return TransmogNpcText;
}

float Transmogrification::GetScaledCostModifier() const
{
    return ScaledCostModifier;
}

int32 Transmogrification::GetCopperCost() const
{
    return CopperCost;
}

bool Transmogrification::GetRequireToken() const
{
    return RequireToken;
}

uint32 Transmogrification::GetTokenEntry() const
{
    return TokenEntry;
}

uint32 Transmogrification::GetTokenAmount() const
{
    return TokenAmount;
}

bool Transmogrification::GetAllowMixedArmorTypes() const
{
    return AllowMixedArmorTypes;
}

bool Transmogrification::GetAllowMixedWeaponTypes() const
{
    return AllowMixedWeaponTypes;
}

// ==================================================================================================
// 配置(键名与旧核心 worldserver.conf 的 [Transmogrification] 段保持一致)
// ==================================================================================================
void Transmogrification::LoadConfig(bool reload)
{
#ifdef PRESETS
    // 修正旧核心一处笔误: 旧代码把 EnableSetInfo 的配置值读进了 EnableSets。
    EnableSetInfo   = sConfigMgr->GetOption<bool>("Transmogrification.EnableSetInfo", true);
    SetNpcText      = sConfigMgr->GetOption<uint32>("Transmogrification.SetNpcText", 50001);
    EnableSets      = sConfigMgr->GetOption<bool>("Transmogrification.EnableSets", true);
    MaxTransSets    = uint8(sConfigMgr->GetOption<uint32>("Transmogrification.MaxSets", 10));
    SetCostModifier = sConfigMgr->GetOption<float>("Transmogrification.SetCostModifier", 3.0f);
    SetCopperCost   = sConfigMgr->GetOption<int32>("Transmogrification.SetCopperCost", 0);

    if (MaxTransSets > MAX_OPTIONS)
        MaxTransSets = MAX_OPTIONS;

    if (reload)
    {
        // 新核心: 会话表已从 World 迁到 WorldSessionMgr (旧核心为 sWorld->GetAllSessions())
        WorldSessionMgr::SessionMap const& sessions = sWorldSessionMgr->GetAllSessions();
        for (auto const& [sessionId, session] : sessions)
        {
            (void)sessionId;
            if (Player* player = session->GetPlayer())
            {
                UnloadPlayerSets(player->GetGUID());
                if (GetEnableSets())
                    LoadPlayerSets(player->GetGUID());
            }
        }
    }
#endif

    EnableTransmogInfo = sConfigMgr->GetOption<bool>("Transmogrification.EnableTransmogInfo", true);
    TransmogNpcText    = sConfigMgr->GetOption<uint32>("Transmogrification.TransmogNpcText", 50000);

    std::istringstream issAllowed(sConfigMgr->GetOption<std::string>("Transmogrification.Allowed", ""));
    std::istringstream issNotAllowed(sConfigMgr->GetOption<std::string>("Transmogrification.NotAllowed", ""));
    uint32 entryValue;
    while (issAllowed >> entryValue)
        Allowed.insert(entryValue);
    while (issNotAllowed >> entryValue)
        NotAllowed.insert(entryValue);

    ScaledCostModifier = sConfigMgr->GetOption<float>("Transmogrification.ScaledCostModifier", 1.0f);
    CopperCost         = sConfigMgr->GetOption<int32>("Transmogrification.CopperCost", 0);

    RequireToken = sConfigMgr->GetOption<bool>("Transmogrification.RequireToken", false);
    TokenEntry   = sConfigMgr->GetOption<uint32>("Transmogrification.TokenEntry", 49426);
    TokenAmount  = sConfigMgr->GetOption<uint32>("Transmogrification.TokenAmount", 1);

    if (RequireToken && !sObjectMgr->GetItemTemplate(TokenEntry))
    {
        LOG_ERROR("module.zhitems", "Transmogrification.TokenEntry ({}) does not exist, "
                  "falling back to 49426.", TokenEntry);
        TokenEntry = 49426;
    }

    AllowPoor      = sConfigMgr->GetOption<bool>("Transmogrification.AllowPoor", false);
    AllowCommon    = sConfigMgr->GetOption<bool>("Transmogrification.AllowCommon", false);
    AllowUncommon  = sConfigMgr->GetOption<bool>("Transmogrification.AllowUncommon", true);
    AllowRare      = sConfigMgr->GetOption<bool>("Transmogrification.AllowRare", true);
    AllowEpic      = sConfigMgr->GetOption<bool>("Transmogrification.AllowEpic", true);
    AllowLegendary = sConfigMgr->GetOption<bool>("Transmogrification.AllowLegendary", false);
    AllowArtifact  = sConfigMgr->GetOption<bool>("Transmogrification.AllowArtifact", false);
    AllowHeirloom  = sConfigMgr->GetOption<bool>("Transmogrification.AllowHeirloom", true);

    AllowMixedArmorTypes  = sConfigMgr->GetOption<bool>("Transmogrification.AllowMixedArmorTypes", true);
    AllowMixedWeaponTypes = sConfigMgr->GetOption<bool>("Transmogrification.AllowMixedWeaponTypes", true);
}

// ==================================================================================================
// 玩家生命周期
// ==================================================================================================
// 登录时从自管表载入幻化记录, 并刷新可见槽位(触发钩子把外观改为 FakeEntry)。
// 对应旧核心 PS_Transmogrification::OnLogin + Player::SetVisibleItemSlot 内的直调。
void Transmogrification::LoadPlayerData(Player* player)
{
    if (!player)
        return;

    ObjectGuid playerGUID = player->GetGUID();
    entryMap.erase(playerGUID);

    QueryResult result = CharacterDatabase.Query(
        "SELECT 物品GUID, 幻化物品ID FROM _幻化 WHERE 角色GUID = {}", playerGUID.GetCounter());

    bool refreshed = false;
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            ObjectGuid itemGUID(HighGuid::Item, 0, fields[0].Get<uint32>());
            uint32 fakeEntry = fields[1].Get<uint32>();

            if (sObjectMgr->GetItemTemplate(fakeEntry))
            {
                dataMap[itemGUID] = playerGUID;
                entryMap[playerGUID][itemGUID] = fakeEntry;
                refreshed = true;
            }
            else
            {
                LOG_ERROR("module.zhitems", "Transmogrification: item entry {} (itemGUID {}) does not exist, ignoring.",
                    fakeEntry, itemGUID.ToString());
            }
        } while (result->NextRow());
    }

    if (refreshed)
    {
        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                player->SetVisibleItemSlot(slot, item);
    }

#ifdef PRESETS
    if (GetEnableSets())
        LoadPlayerSets(playerGUID);
#endif
}

void Transmogrification::OnPlayerLogout(Player* player)
{
    if (!player)
        return;

    ObjectGuid playerGUID = player->GetGUID();

    auto entryItr = entryMap.find(playerGUID);
    if (entryItr != entryMap.end())
    {
        for (auto const& [itemGUID, fakeEntry] : entryItr->second)
        {
            (void)fakeEntry;
            dataMap.erase(itemGUID);
        }
        entryMap.erase(entryItr);
    }

#ifdef PRESETS
    if (GetEnableSets())
        UnloadPlayerSets(playerGUID);
#endif
}
