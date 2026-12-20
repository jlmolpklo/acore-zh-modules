#ifndef MODZH_ITEMS_ITEMMODSTATE_H__
#define MODZH_ITEMS_ITEMMODSTATE_H__

#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Item;
class Player;

// ==================================================================================================
// 物品改造 (ItemMod) 的模块内状态 —— 替代旧核心挂在 Player / Item 上的自定义字段
//
// 旧核心依赖的字段与替代方案:
//
//   旧 Player 字段                          新位置
//   --------------------------------------  ----------------------------------------------------
//   Item* playerItem                        ItemModPlayerState::selectedItemGuid (改存 GUID)
//   int   flag_i / uint32 rowId / pageId    ItemModPlayerState::page            (改为 0 基页码)
//   std::unordered_map PDayLimitItemMap     ItemModPlayerState::dayLimitItems
//   std::vector<weapontemplate> WeaponVec   ItemModPlayerState::weaponPermBackup
//   bool  isInLookupPermEnchant             ItemModPlayerState::inLookupPermEnchant
//   uint32 lookupPermEnchantTimer           ItemModPlayerState::lookupPermEnchantTimer
//
//   旧 Item 字段                            新位置
//   --------------------------------------  ----------------------------------------------------
//   bool  UnBinded                          `_物品_解绑记录` 表(角色库) + GetItemUnbinded/SetItemUnbinded
//   uint32 enchantMask                      不缓存, 由 ItemMod::ComputeEnchantMask 现算(纯函数)
//   uint8  enchantType                      不缓存, 作为参数在调用链中显式传递
//   (Spells/Stats/Damages/Name/LevelData/   属 NoPatchItem, 未迁移, 见 ItemMod.h 顶部"二"
//    MapData/NpDelay/TempIndex)
//
// 设计约束(与 ExtraEquipment 模块保持一致):
//   - 所有跨 tick 持有的物品引用一律存 ObjectGuid, 使用时解析, 避免物品被销毁/移动后悬垂。
//   - 玩家状态以 ObjectGuid 为键, 在 OnPlayerLogin 建、OnPlayerLogout 销。
// ==================================================================================================

// 旧核心 player->WeaponVec 的元素(查看武器光效时的临时备份)
// 旧类型 weapontemplate 内是 Item*, 这里改存 GUID。
struct ItemModWeaponPermBackup
{
    ObjectGuid itemGuid;
    uint32     enchantId{ 0 };
};

struct ItemModPlayerState
{
    // 旧 player->playerItem: 当前 gossip 菜单操作的物品
    ObjectGuid selectedItemGuid;

    // 旧 flag_i / rowId / pageId: 旧核心用三个字段互相补偿来翻页(如 prev 分支做
    // flag_i -= 2 * MAX_ROWS_COUNT), 逻辑脆弱。这里按 ExtraEquipment 的既有约定
    // 改为 0 基页码, 由 AddWeaponPermList 直接按 [page*MAX_ROWS_COUNT, +MAX_ROWS_COUNT) 切片。
    uint32 page{ 0 };

    // 旧 player->PDayLimitItemMap: 物品ID -> 今日已获得数量
    std::unordered_map<uint32 /*entry*/, uint32 /*count*/> dayLimitItems;

    // 「已达每日上限」提示的节流: 物品ID -> 上次提示的 getMSTime()。
    // 同一次获得会被核心连续校验多个候选槽位(掉落: 指定格 → 背包任意格 → 任意格),
    // 不节流会把同一句提示刷 2~3 遍。
    std::unordered_map<uint32 /*entry*/, uint32 /*lastMsgMs*/> dayLimitMsgMs;

    // 旧 player->WeaponVec: 查看光效前的附魔备份, 关闭菜单/登出时回滚
    std::vector<ItemModWeaponPermBackup> weaponPermBackup;

    // 旧 player->isInLookupPermEnchant / lookupPermEnchantTimer
    bool   inLookupPermEnchant{ false };
    uint32 lookupPermEnchantTimer{ 0 };

    // 旧 item->enchantType: "当前菜单正在处理哪种附魔"(普通强化 / 武器光效 / 符印)。
    // 旧核心写在物品上, 这里改存玩家状态 —— 语义相同(同一时刻只有一件物品在菜单里),
    // 且不会因物品被销毁而留下脏数据。取值见 ItemMod.h 的 ITEM_ENCHANT_TYPES。
    uint32 enchantType{ 0 };
};

// 取玩家状态; create=false 时不存在返回 nullptr
//
// 注意: 返回的是 unordered_map 内元素的地址, 仅在**不向表中插入新键**期间有效。
//       调用方取到指针后不要再触发别的玩家入表。
ItemModPlayerState* GetItemModState(Player* player, bool create = false);
void EraseItemModState(Player* player);

// 便捷封装: 取当前菜单物品(已解析 GUID); 未选中或物品已不存在时返回 nullptr
// 并把状态里的选中项清空(与旧核心 `!player->playerItem` 的语义一致)。
Item* GetItemModSelectedItem(Player* player);
void  SetItemModSelectedItem(Player* player, Item* item);

// ---- 解绑记录(替代旧核心 Item::UnBinded) ----
//
// item_instance.guid 在角色库内全局唯一, 因此这里用**全局**缓存而不是按玩家分表:
//   - LoadItemUnbindedAll() 在 ItemMod::Load() 里调用一次, 把 `_物品_解绑记录` 全量读进内存;
//   - 表里只会有"曾被解绑过"的物品, 规模极小(旧核心同样是把标记存在物品行上);
//   - SetItemUnbinded 同步写内存 + 落库(INSERT ... ON DUPLICATE KEY UPDATE)。
//
// 语义: 已解绑的物品在旧核心里靠覆写 Item::SetBinding 来"阻止重新绑定"。新核心不能覆写
//       Item::SetBinding, 改由 PlayerScript::OnPlayerEquip 在装备后把灵魂绑定标志清掉来等效
//       实现(见 ItemModHooks.cpp)。
void LoadItemUnbindedAll();
bool GetItemUnbinded(uint32 itemGuidLow);
void SetItemUnbinded(uint32 itemGuidLow, bool unbinded);

#endif // MODZH_ITEMS_ITEMMODSTATE_H__
