#include "ItemSet.h"

#include <algorithm>
#include <sstream>

#include "Item.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SpellInfo.h"
#include "SpellMgr.h"

std::vector<ItemSetTemplate>      ItemSetVec;
std::vector<ItemSetItemsTemplate> ItemSetItemsVec;

// ==========================================================================================================
// 数据加载
// 旧核心 Load() 首行即 return(功能套装整体停用), 迁移忠实保留该停用态。
// 如需启用: 删除下方 return, 并在 world 库导入 _装备_套装 / _装备_套装部件 两表。
// ==========================================================================================================
void ItemSet::Load()
{
    return;

    ItemSetVec.clear();
    if (QueryResult result1 = WorldDatabase.Query(
            "SELECT 套装ID, 需求件数, 技能1, 技能2, 技能3, 说明 FROM _装备_套装"))
    {
        do
        {
            Field* fields = result1->Fetch();
            ItemSetTemplate temp;
            temp.ID          = fields[0].Get<uint32>();
            temp.counts      = fields[1].Get<uint32>();
            temp.spell1      = fields[2].Get<uint32>();
            temp.spell2      = fields[3].Get<uint32>();
            temp.spell3      = fields[4].Get<uint32>();
            temp.description = fields[5].Get<std::string>();
            ItemSetVec.push_back(temp);
        } while (result1->NextRow());
    }

    ItemSetItemsVec.clear();
    if (QueryResult result2 = WorldDatabase.Query("SELECT 套装ID, 物品ID FROM _装备_套装部件"))
    {
        do
        {
            Field* fields = result2->Fetch();
            ItemSetItemsTemplate temp;
            temp.ID    = fields[0].Get<uint32>();
            temp.entry = fields[1].Get<uint32>();
            ItemSetItemsVec.push_back(temp);
        } while (result2->NextRow());
    }
}

uint32 ItemSet::GetID(uint32 entry)
{
    for (ItemSetItemsTemplate const& item : ItemSetItemsVec)
        if (item.entry == entry)
            return item.ID;

    return 0;
}

std::string ItemSet::GetDes(uint32 entry)
{
    uint32 ID = GetID(entry);
    if (ID == 0)
        return "";

    std::ostringstream oss;
    for (ItemSetTemplate const& set : ItemSetVec)
        if (ID == set.ID)
            oss << set.description << "\n";

    return oss.str();
}

std::vector<uint32> ItemSet::GetInvSetIDs(Player* player)
{
    std::vector<uint32> invSetIDs;
    for (uint8 i = 0; i < INVENTORY_SLOT_BAG_END; ++i)
        if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            if (uint32 ID = GetID(item->GetEntry()))
                invSetIDs.push_back(ID);

    return invSetIDs;
}

// 登录后按背包内套装的实时件数补齐套装法术(达到 counts 即学, 去重)
void ItemSet::AddAllSpell(Player* player)
{
    std::vector<uint32> invSetIDs = GetInvSetIDs(player);

    std::vector<uint32> spellVec;
    for (uint32 ID : invSetIDs)
    {
        uint32 counts = (uint32)std::count(invSetIDs.begin(), invSetIDs.end(), ID);
        for (ItemSetTemplate const& set : ItemSetVec)
        {
            if (set.ID != ID || counts < set.counts)
                continue;

            for (uint32 spell : {set.spell1, set.spell2, set.spell3})
                if (spell && sSpellMgr->GetSpellInfo(spell) &&
                    std::find(spellVec.begin(), spellVec.end(), spell) == spellVec.end())
                    spellVec.push_back(spell);
        }
    }

    for (uint32 spell : spellVec)
        if (!player->HasSpell(spell))
            player->learnSpell(spell);
}

// 换装时增量: 移除不再满足件数的套装法术, 学习新满足的套装法术
void ItemSet::UpdateSpell(Player* player, uint32 addEntry, uint32 remEntry)
{
    uint32 remID = GetID(remEntry);
    uint32 addID = GetID(addEntry);
    if (remID == addID)
        return;

    std::vector<uint32> invSetIDs = GetInvSetIDs(player);

    // 需要移除的技能(件数跌破门槛)
    std::vector<uint32> remVec;
    if (remID != 0)
    {
        uint32 counts = (uint32)std::count(invSetIDs.begin(), invSetIDs.end(), remID);
        for (ItemSetTemplate const& set : ItemSetVec)
        {
            if (set.ID != remID || counts >= set.counts)
                continue;

            for (uint32 spell : {set.spell1, set.spell2, set.spell3})
                if (spell && sSpellMgr->GetSpellInfo(spell) &&
                    std::find(remVec.begin(), remVec.end(), spell) == remVec.end())
                    remVec.push_back(spell);
        }
    }

    // 新套装技能
    std::vector<uint32> addVec;
    for (uint32 ID : invSetIDs)
    {
        uint32 counts = (uint32)std::count(invSetIDs.begin(), invSetIDs.end(), ID);
        for (ItemSetTemplate const& set : ItemSetVec)
        {
            if (set.ID != ID || counts < set.counts)
                continue;

            for (uint32 spell : {set.spell1, set.spell2, set.spell3})
                if (spell && sSpellMgr->GetSpellInfo(spell) &&
                    std::find(addVec.begin(), addVec.end(), spell) == addVec.end())
                    addVec.push_back(spell);
        }
    }

    // 去重: 移除集与新增集共有的法术保留
    for (auto itr = remVec.begin(); itr != remVec.end();)
        itr = std::find(addVec.begin(), addVec.end(), *itr) != addVec.end() ? remVec.erase(itr) : ++itr;

    for (uint32 spell : remVec)
        if (player->HasSpell(spell))
            player->removeSpell(spell, SPEC_MASK_ALL, false);

    for (uint32 spell : addVec)
        if (!player->HasSpell(spell))
            player->learnSpell(spell);
}

// ================================================================================================
// 挂载: 登录后补全套装技能; 数据加载挂 OnLoadCustomDatabaseTable
// ================================================================================================
class ZhItemsItemSet_WorldScript : public WorldScript
{
public:
    ZhItemsItemSet_WorldScript() : WorldScript("ZhItemsItemSet_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sItemSet->Load();
    }
};

class ZhItemsItemSet_PlayerScript : public PlayerScript
{
public:
    ZhItemsItemSet_PlayerScript() : PlayerScript("ZhItemsItemSet_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_EQUIP,
        PLAYERHOOK_ON_UNEQUIP_ITEM
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sItemSet->AddAllSpell(player);
    }

    // 旧核心在 Player::EquipItem/RemoveItem 内调用, 新核心以钩子承接(保持零核心改动)
    void OnPlayerEquip(Player* player, Item* it, uint8 /*bag*/, uint8 /*slot*/, bool /*update*/) override
    {
        if (it)
            sItemSet->UpdateSpell(player, it->GetEntry(), 0);
    }

    void OnPlayerUnequip(Player* player, Item* it) override
    {
        if (it)
            sItemSet->UpdateSpell(player, 0, it->GetEntry());
    }
};

void AddSC_zh_items_itemset()
{
    new ZhItemsItemSet_WorldScript();
    new ZhItemsItemSet_PlayerScript();
}
