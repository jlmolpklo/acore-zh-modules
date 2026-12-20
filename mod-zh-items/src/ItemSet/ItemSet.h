#ifndef MODZH_ITEMS_ITEMSET_H__
#define MODZH_ITEMS_ITEMSET_H__

#include <string>
#include <vector>

#include "Define.h"

class Player;

struct ItemSetTemplate
{
    uint32      ID{ 0 };
    uint32      counts{ 0 };
    uint32      spell1{ 0 };
    uint32      spell2{ 0 };
    uint32      spell3{ 0 };
    std::string description;
};

struct ItemSetItemsTemplate
{
    uint32 ID{ 0 };
    uint32 entry{ 0 };
};

extern std::vector<ItemSetTemplate>      ItemSetVec;
extern std::vector<ItemSetItemsTemplate> ItemSetItemsVec;

class ItemSet
{
public:
    static ItemSet* instance()
    {
        static ItemSet instance;
        return &instance;
    }

    // 数据加载 (旧核心 _itemmod_set / _itemmod_set_items 表, 中文名 _装备_套装 / _装备_套装部件)
    void Load();
    // 物品所属套装 ID (0 = 非套装)
    static uint32 GetID(uint32 entry);
    // 物品所属套装的说明文本
    std::string GetDes(uint32 entry);
    // 登录时按背包内套装的件数补齐套装法术
    void AddAllSpell(Player* player);
    // 换装(卸下 remEntry / 穿上 addEntry)时增量增删套装法术
    void UpdateSpell(Player* player, uint32 addEntry, uint32 remEntry);

private:
    ItemSet() = default;
    ~ItemSet() = default;
    ItemSet(ItemSet const&) = delete;
    ItemSet& operator=(ItemSet const&) = delete;

    // 扫描玩家背包/额外背包中物品所属的套装 ID 集合 (替代旧 Player::InvSetVec 字段)
    static std::vector<uint32> GetInvSetIDs(Player* player);
};

#define sItemSet ItemSet::instance()

#endif
