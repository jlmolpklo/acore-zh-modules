#include "ItemModGUID.h"

#include <sstream>
#include <string>

#include "GCAddon.h"
#include "Item.h"
#include "Player.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

// 旧核心: xiaohuaiazcore/.../Custom/ItemMod/ItemGUID.cpp
// 接口替换: sWorld->GetAllSessions() -> sWorldSessionMgr->GetAllSessions() (见说明)

std::unordered_map<uint32, ItemGUIDTemplate> ItemGUIDMap;
std::unordered_map<uint32, ItemPointsTemplate> ItemPointsMap;

void ItemGUID::Insert(uint32 guid)
{
    if (ItemGUIDMap.find(guid) != ItemGUIDMap.end())
        return;

    ItemGUIDTemplate temp;
    temp.Points = 0;
    for (size_t i = 0; i < MAX_ITEM_ENCHANTS; ++i)
        temp.Enchants[i] = 0;

    ItemGUIDMap.insert(std::make_pair(guid, temp));
}

void ItemGUID::Delete(uint32 guid)
{
    auto iter = ItemGUIDMap.find(guid);
    if (iter != ItemGUIDMap.end())
        ItemGUIDMap.erase(iter);
}

void ItemGUID::AddStatPoints(uint32 guid, uint32 points)
{
    auto iter = ItemGUIDMap.find(guid);
    if (iter != ItemGUIDMap.end())
        iter->second.Points += points;

    SendUpdateDataToAll(guid);
}

void ItemGUID::UpdateEnchants(uint32 guid, uint8 slot, uint32 enchantid)
{
    if (slot < PROP_ENCHANTMENT_SLOT_0 || slot > PROP_ENCHANTMENT_SLOT_4)
        return;

    slot = uint8(slot - PROP_ENCHANTMENT_SLOT_0);

    auto iter = ItemGUIDMap.find(guid);
    if (iter != ItemGUIDMap.end())
        iter->second.Enchants[slot] = enchantid;

    SendUpdateDataToAll(guid);
}

void ItemGUID::SendAllData(Player* player)
{
    for (auto const& [guid, data] : ItemGUIDMap)
    {
        std::ostringstream oss;
        oss << guid << " ";
        oss << data.Points << " ";
        for (size_t i = 0; i < MAX_ITEM_ENCHANTS; ++i)
            oss << data.Enchants[i] << " ";

        sGCAddon->SendPacketTo(player, "GC_S_ITEMGUID", oss.str());
    }
}

void ItemGUID::SendUpdateDataToAll(uint32 guid)
{
    auto iter = ItemGUIDMap.find(guid);
    if (iter == ItemGUIDMap.end())
        return;

    std::ostringstream oss;
    oss << guid << " ";
    oss << iter->second.Points << " ";
    for (size_t i = 0; i < MAX_ITEM_ENCHANTS; ++i)
        oss << iter->second.Enchants[i] << " ";

    for (auto const& [accountId, session] : sWorldSessionMgr->GetAllSessions())
    {
        (void)accountId;
        if (Player* player = session->GetPlayer())
            sGCAddon->SendPacketTo(player, "GC_S_ITEMGUID", oss.str());
    }
}
