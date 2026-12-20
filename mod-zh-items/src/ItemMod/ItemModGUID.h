#ifndef MODZH_ITEMS_ITEMMODGUID_H__
#define MODZH_ITEMS_ITEMMODGUID_H__

#include <unordered_map>

#include "Define.h"

class Player;

// ==================================================================================================
// ItemGUID —— 物品实例的"自定义属性点 + 额外附魔"下行数据
//
// 旧核心: xiaohuaiazcore/.../Custom/ItemMod/ItemGUID.h / ItemGUID.cpp (36 + 106 行)
//
// 迁移说明:
//   - 本类**原样保留**。旧核心中它只被自己引用(全工程无 Insert / AddStatPoints /
//     UpdateEnchants 的外部调用点, AddSC_ItemGUID 注册的 PlayerScript 的 OnLogin / OnLogout
//     都是空函数), 属于"写了但未接线"的保留性代码。按迁移约定, 死代码原样保留, 不擅自接线。
//   - 唯一对外可观测的行为是 SendAllData / SendUpdateDataToAll 通过 GC 插件下发
//     `GC_S_ITEMGUID` 协议段。若后续要真正启用, 只需在写入方(如属性点系统)调用
//     AddStatPoints / UpdateEnchants 即可。
//   - 旧核心空实现的 ItemGUIDPlayerScript(OnLogin / OnLogout 都为空)不再迁移,
//     因为它在功能上等价于"什么都不做"。
// ==================================================================================================

#define MAX_ITEM_ENCHANTS 5

struct ItemGUIDTemplate
{
    uint32 Points;
    uint32 Enchants[MAX_ITEM_ENCHANTS];
};

extern std::unordered_map<uint32, ItemGUIDTemplate> ItemGUIDMap;

struct ItemPointsTemplate
{
    uint32 Points;
    uint32 TargetEntry;
};

extern std::unordered_map<uint32, ItemPointsTemplate> ItemPointsMap;

class ItemGUID
{
public:
    static ItemGUID* instance()
    {
        static ItemGUID instance;
        return &instance;
    }

    void Insert(uint32 guid);
    void Delete(uint32 guid);
    void AddStatPoints(uint32 guid, uint32 statpoints);
    void UpdateEnchants(uint32 guid, uint8 slot, uint32 enchantid);
    void SendAllData(Player* player);
    void SendUpdateDataToAll(uint32 guid);

private:
    ItemGUID() = default;
    ~ItemGUID() = default;
    ItemGUID(ItemGUID const&) = delete;
    ItemGUID& operator=(ItemGUID const&) = delete;
};

#define sItemGUID ItemGUID::instance()

#endif // MODZH_ITEMS_ITEMMODGUID_H__
