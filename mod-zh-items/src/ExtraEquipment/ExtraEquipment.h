#ifndef MODZH_ITEMS_EXTRAEQUIPMENT_H__
#define MODZH_ITEMS_EXTRAEQUIPMENT_H__

#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "Item.h"
#include "ObjectGuid.h"
#include "Player.h"

class Creature;
class ItemTemplate;

// ---- 常量: 数值与旧核心 ExtraEquipment.h 完全一致, 不可改动 ----
// 候选物品列表单页上限
#define MAX_EXTRA_EQUIPMENT_ROWS_COUNT 25

// gossip 动作号
#define EXTRA_EQUIPMENT_NEXT_MENULIST 90004
#define EXTRA_EQUIPMENT_NEXT_PAGE     90000
#define EXTRA_EQUIPMENT_PREV_PAGE     90001
#define EXTRA_EQUIPMENT_BACK          90002
#define EXTRA_EQUIPMENT_UPDATE        90003

// ==================================================================================================
// 双甲 (ExtraEquipment)
//
// 旧核心机制: 玩家可在每个装备位额外"吸收"一件背包中的装备, 该装备本身被销毁, 但它的
// 基础属性与全部附魔会按配置倍率永久叠加到玩家身上, 记录在 `_双甲` 表 (角色库)。
//
// 迁移要点 (零核心改动):
//   1) 旧核心 Player 上的 6 个自定义字段全部改由本模块的 ExtraEquipmentPlayerState 承载:
//        ExtraEquimentVec      -> ExtraEquipmentPlayerState::items
//        selectedEquipmentSlot -> ExtraEquipmentPlayerState::selectedSlot
//        GossipVec             -> ExtraEquipmentPlayerState::rows
//        flag_i / rowId        -> ExtraEquipmentPlayerState::page (改为 0 基页码, 见 .cpp 说明)
//        pageId                -> ExtraEquipmentPlayerState::page
//      另加 applied 标志, 防止同一 Player 对象二次登录时重复叠加属性。
//   2) 旧核心 GossipVec 里存的 Item* 裸指针改为只存文本 + 物品 GUID 低位, 点击时再解析,
//      避免跨 tick 悬垂指针。
//   3) 旧核心 sItemMod->AddItem(...) 属序位 20 (ItemMod), 尚未迁移, 见 .cpp 内的本地等价实现。
//   4) 属性/附魔的施加接口在新核心已重构, 见 .cpp 内 Apply() 的逐项对照说明。
// ==================================================================================================

// 双甲条目 (替代旧核心 Player::ExtraEquimentVec 的元素类型)
struct ExtraEquipments
{
    uint32         itemEntry{ 0 };
    EquipmentSlots slot{ EQUIPMENT_SLOT_START };
    uint32         enchant[MAX_ENCHANTMENT_SLOT]{};
};

// gossip 候选行 (替代旧核心 Player::GossipVec 的元素类型)
struct ExtraEquipmentGossipRow
{
    uint8       icon{ 0 };
    std::string text;
    uint32      sender{ 0 };  // 物品 GUID 低位
    uint32      action{ 0 };
};

// 每个玩家一份的模块内状态
struct ExtraEquipmentPlayerState
{
    std::vector<ExtraEquipments>         items;       // 已吸收的双甲条目
    bool                                 applied{ false };
    uint8                                selectedSlot{ EQUIPMENT_SLOT_START };
    uint32                               page{ 0 };   // 0 基页码
    std::vector<ExtraEquipmentGossipRow> rows;        // 当前槽位的候选物品
};

// 取玩家状态; create=false 时不存在返回 nullptr
//
// 注意: 返回的是 unordered_map 内元素的地址, 仅在**不向表中插入新键**期间有效。
//       所有调用点都满足该约束(取到指针后不再触发新玩家入表), 后续若新增调用点需注意:
//       跨调用持有该指针时, 不要在其间调用 create=true 版本或让别的玩家入表。
ExtraEquipmentPlayerState* GetExtraEquipmentState(Player* player, bool create = false);
void EraseExtraEquipmentState(Player* player);

class ExtraEquipment
{
public:
    static ExtraEquipment* instance()
    {
        static ExtraEquipment instance;
        return &instance;
    }

    // ---- 数据加载 (世界表) ----
    void Load();

    // ---- 文本/图标 ----
    std::string GetItemName(uint32 entry, uint32 width, uint32 height, int x, int y);
    std::string GetSlotDefaultText(EquipmentSlots slot, uint32 width, uint32 height, int x, int y);
    std::string GetSlotText(Player* player, EquipmentSlots slot);
    std::string GetStatDes(uint32 entry);
    std::string GetDes(Player* player, EquipmentSlots slot);
    std::string GetDes(Item* item);
    uint32      GetItemEntry(Player* player, EquipmentSlots slot);

    // ---- 玩家生命周期 ----
    void LoadPlayerData(Player* player);
    void UnloadPlayerData(Player* player);

    // ---- 效果施加 ----
    void Apply(Player* player, bool apply);
    void Update(Player* player, Item* item, EquipmentSlots slot);
    void GiveItemBack(Player* player, EquipmentSlots slot);

    // ---- gossip 交互 ----
    void AddMenuList(Player* player, Creature* creature);
    void AddNextMenuList(Player* player, Creature* creature, EquipmentSlots slot, uint32 page, bool rebuild);
    void Action(Player* player, Creature* creature, uint32 sender);

    bool IsForSlot(Item* item, EquipmentSlots slot);

    // ---- 配置 (替代旧核心的全局变量) ----
    float GetStatMuil() const { return _statMuil; }
    float GetEnchantStatMuil() const { return _enchantStatMuil; }
    bool  GetOriginItemBack() const { return _originItemBack; }

private:
    ExtraEquipment() = default;
    ~ExtraEquipment() = default;
    ExtraEquipment(ExtraEquipment const&) = delete;
    ExtraEquipment& operator=(ExtraEquipment const&) = delete;

    // ---- 配置 (由 `Load()` 写入; `_物品_双甲` / `_物品_双甲列表`) ----
    // ★★ 2026-09-28: 这四个**刻意不加锁、也不做双缓冲** —— 因为本模块的**全部读者都在世界线程**,
    //   与 `.reload config`(同样世界线程) 天然串行 ⇒ 无并发窗口。依据与前提条件(将来新增地图线程
    //   读者时必须改双缓冲)逐条写在 `ExtraEquipment.cpp::Load()` 的函数头注释里, **改动前先读它**。
    float  _statMuil{ 1.0f };          // 旧: extra_stat_muil
    float  _enchantStatMuil{ 1.0f };   // 旧: extra_enchant_stat_muil
    bool   _originItemBack{ false };   // 旧: extra_origin_item_back
    std::vector<uint32> _entryVec;     // 旧: ExtraEuipMentEntryVec (可吸收物品白名单)
};

#define sExtraEquipment ExtraEquipment::instance()

#endif
