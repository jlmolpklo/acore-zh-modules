#include "ItemModState.h"

#include <unordered_map>

#include "DatabaseEnv.h"
#include "Item.h"
#include "Player.h"

// ==================================================================================================
// 玩家状态
// ==================================================================================================
namespace
{
    std::unordered_map<ObjectGuid, ItemModPlayerState> g_itemModState;

    // 解绑记录: item_instance.guid(低位) -> 是否已解绑
    std::unordered_map<uint32, bool> g_itemUnbinded;
}

ItemModPlayerState* GetItemModState(Player* player, bool create)
{
    if (!player)
        return nullptr;

    ObjectGuid guid = player->GetGUID();
    auto itr = g_itemModState.find(guid);
    if (itr != g_itemModState.end())
        return &itr->second;

    if (!create)
        return nullptr;

    return &g_itemModState[guid];
}

void EraseItemModState(Player* player)
{
    if (player)
        g_itemModState.erase(player->GetGUID());
}

Item* GetItemModSelectedItem(Player* player)
{
    ItemModPlayerState* state = GetItemModState(player);
    if (!state || state->selectedItemGuid.IsEmpty())
        return nullptr;

    Item* item = player->GetItemByGuid(state->selectedItemGuid);
    if (!item || !item->IsInWorld())
    {
        // 与旧核心 `!player->playerItem` 分支一致: 选中项失效即清空
        state->selectedItemGuid.Clear();
        return nullptr;
    }

    return item;
}

void SetItemModSelectedItem(Player* player, Item* item)
{
    ItemModPlayerState* state = GetItemModState(player, true);
    if (!state)
        return;

    state->selectedItemGuid = item ? item->GetGUID() : ObjectGuid::Empty;
}

// ==================================================================================================
// 解绑记录
// ==================================================================================================
void LoadItemUnbindedAll()
{
    g_itemUnbinded.clear();

    if (QueryResult result = CharacterDatabase.Query("SELECT 物品GUID, 是否已解绑 FROM _物品_解绑记录"))
    {
        do
        {
            Field* fields = result->Fetch();
            g_itemUnbinded[fields[0].Get<uint32>()] = fields[1].Get<bool>();
        } while (result->NextRow());
    }
}

bool GetItemUnbinded(uint32 itemGuidLow)
{
    auto itr = g_itemUnbinded.find(itemGuidLow);
    return itr != g_itemUnbinded.end() && itr->second;
}

void SetItemUnbinded(uint32 itemGuidLow, bool unbinded)
{
    g_itemUnbinded[itemGuidLow] = unbinded;

    CharacterDatabase.Execute(
        "INSERT INTO _物品_解绑记录 (物品GUID, 是否已解绑) VALUES ({}, {}) "
        "ON DUPLICATE KEY UPDATE 是否已解绑 = {}",
        itemGuidLow, uint32(unbinded ? 1 : 0), uint32(unbinded ? 1 : 0));
}
