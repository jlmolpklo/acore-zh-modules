#include "ItemMod.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Chat.h"
#include "CommonFunc.h"
#include "DBCStores.h"
#include "DBCStructure.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "GS.h"
#include "ItemModState.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MyString.h"
#include "NoPatchItem.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "Switch.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 物品改造 (ItemMod) —— 数据层 + 查询层 + 纯逻辑
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/ItemMod/ItemMod.cpp
//         CreationEnchant.cpp 的 GenerateEnchantId / GetIdentifyGroupId / GetIdentifyEnchantId /
//         GetIdentifyInfo
//
// --------------------------------------------------------------------------------------------------
// 与旧核心的接口替换 (逐条对应, 语义不变)
//
//   WorldDatabase.PQuery(sql)                -> WorldDatabase.Query(sql)
//   fields[i].GetUInt32()/GetUInt8()/         -> fields[i].Get<uint32>()/Get<uint8>()/
//     GetFloat()/GetBool()/GetString()             Get<float>()/Get<bool>()/Get<std::string>()
//   sWorld->getBoolConfig(CONFIG_ZHCN_DB)     -> 固定中文表名(见 mod-zh-base/CONVENTIONS.md)
//     ? "中文表" : "英文表"
//   player->GetSession()->SendNotification()  -> ChatHandler(player->GetSession()).SendNotification()
//     (新核心 WorldSession 无 SendNotification)
//   ChatHandler(...).PSendSysMessage("%s..%u") -> PSendSysMessage("{}..{}")
//   player->GetSession()->SendAreaTriggerMessage("..%s..") -> (..) 或 "{}" 占位
//   sItemMod->Xxx(...)                        -> 直接调用 Xxx(...) (同类成员函数)
//   NULL                                      -> nullptr
//
// --------------------------------------------------------------------------------------------------
// 三处与旧核心不同的设计(均为零核心改动所必需, 语义等价)
//
//   1) `enchantMask` / `enchantType` 不再缓存在 Item 上:
//        - setEnchantMask(item)   -> ComputeEnchantMask(item), 纯函数返回掩码, 不写回物品;
//        - hasEnchantByMask       -> 内部改调 ComputeEnchantMask;
//        - AddItemNextEnchantList 原先用 item->enchantType 记住"本次菜单是哪种附魔",
//          改为通过 ItemModPlayerState::enchantType 传递。
//   2) 旧 `player->playerItem` / `flag_i` / `rowId` / `pageId` / `PDayLimitItemMap` 全部
//      改由 ItemModPlayerState 承载, 见 ItemModState.h。
//   3) 旧 `item->UnBinded` 改由 `_物品_解绑记录` 表承载, 见 ItemModState.h。
//
// --------------------------------------------------------------------------------------------------
// 未迁移(见 ItemMod.h 顶部"二")
//   - `_itemmod_hidden`(背包中获得属性) 的属性施加部分: 依赖核心 `_ApplyItemModsCustom`,
//     无钩子。ApplyHiddenItem 保留接口与判定, 但只做 GS 联动, 不施加属性。
//   - `_itemmod_add`(_物品_分类物品): 旧核心里整段被注释掉(ItemAddVec 恒为空), 这里同样
//     保留空实现与 AddCategoryItem, 不发任何物品 —— 与旧核心行为一致。
// ==================================================================================================

// ---- 全局数据 (与旧核心同名同类型) ----
std::unordered_map<uint32 /*entry*/, UIItemEntryTemplate> UIItemEntryMap;

std::vector<ItemModTemplate> ItemModVec;
std::vector<RemoveGemTemplate> RemoveGemInfo;   // ⚠️ 批 3 维持不转: 读者全在 gossip 路径(只世界线程)
std::vector<FilterTemplate> FilterVec;
std::vector<GemCountLimitTemplate> GemCountLimitInfo;
std::vector<RateStoneTemplate> RateStoneVec;
// ⚠️ 2026-09-28(批 3) 移出: `ItemUnbindCostInfo` / `ItemExchangeInfo` / `UpgradeVec` / `IdentifyVec`
//    四张表已改为 **RCU-lite 双缓冲**, 定义见下方 "配置表 —— RCU-lite 双缓冲" 块; 读者跨文件 ⇒
//    公开访问器 `GetItemUnbindCostTable` / `GetItemExchangeTable` / `GetUpgradeTable` / `GetIdentifyTable`。
// ⚠️ 2026-09-28 移出: `CreateEnchantVec` / `EnchantGroupVec` 已改为 **RCU-lite 双缓冲**, 定义见下方
//    "配置表 —— RCU-lite 双缓冲" 块; 读者**跨文件** ⇒ 另加公开访问器
//    `ItemMod::GetCreateEnchantTable()` / `ItemMod::GetEnchantGroupTable()`(声明在 ItemMod.h)。
std::list<uint32> GCAddonEnchantGroupVec;   // ⚠️ 维持不转: 全仓零读者(只写不读)
// ⚠️ 2026-09-28 移出: `ItemBuyVec` / `ItemVendorBuyVec` / `ItemEquipMap` / `ItemSaleVec` /
//    `ItemUseVec` / `CurrencyLikeItemVec` 六张表已改为 **RCU-lite 双缓冲**, 定义见下方同名块
//    (读者全在本文件内 ⇒ 无跨文件访问器)。完整理由见"配置表 —— RCU-lite 双缓冲"整段说明。
std::unordered_map<uint32, uint32> DayLimitItemMap;
std::unordered_map<uint32, ItemDesTemplate> ItemDesMap;
std::vector<ItemAddTemplate> ItemAddVec;

std::unordered_map<uint32 /*entry*/, uint32 /*count*/> GetmCountLimitMap;

// ==================================================================================================
// 配置表 —— RCU-lite 双缓冲（可安全 `.reload config` 重跑 `Load()`）
//
// 为什么这些表要双缓冲（= 有**地图线程**读者，逐个调用点核实过）：
//   `ItemEquipMap`        ← GetEquipInfo ← OnPlayerCanEquipItem（PLAYERHOOK_CAN_EQUIP_ITEM）
//                           ← Player::CanEquipItem ← SpellEffects.cpp:2296 + CMSG_AUTOEQUIP_ITEM / SWAP_ITEM
//   `ItemUseVec`          ← GetUseInfo  ← AllItemScript::CanItemUse ← CMSG_USE_ITEM
//   `ItemBuyVec`          ← GetBuyReqId ← OnPlayerBeforeBuyItemFromVendor / OnPlayerAfterStoreOrEquipNewItem
//   `ItemVendorBuyVec`    ← GetBuyReqId / GetBuyMaxCount（同上，经 Player::BuyItemFromVendorSlot
//                           ← CMSG_BUY_ITEM / CMSG_BUY_ITEM_IN_SLOT）
//   `ItemSaleVec`         ← GetSaleInfo ← sCF->GetItemSaleInfo ← economy SellReward
//                           （IsSellRewardEntry 在 PlayerScript::OnPlayerUpdate = 地图线程）+ CMSG_SELL_ITEM
//   `CurrencyLikeItemVec` ← IsCurrencyLike ← StoreCurrencyLikeLoot ← OnAfterLootTemplateProcess
//                           （Loot 生成: Unit.cpp:14019 怪物死亡 = 地图线程）
//   ---- 批 2（读者跨文件, 见 ItemMod.h 的公开访问器）----
//   `CreateEnchantVec`    ← GenerateEnchantId ← MiscScript::OnItemCreate（ON_ITEM_CREATE = 地图线程）
//                           + spell_refresh_create_enchant::CheckCast（SpellScript::CheckCast = 地图线程）
//   `EnchantGroupVec`     ← GenerateEnchantId（同上）+ GetIdentifyGroupId / GetIdentifyEnchantId
//   ---- 批 3（菜单 5 张里**转双缓冲的 4 张**）----
//   `UpgradeVec`          ← IsUpgradeSetted / SetFilterVec / EnchantItem / RemoveItemEnchant
//   `ItemExchangeInfo`    ← AddItemExchangeMenu / ExchangeItem
//   `ItemUnbindCostInfo`  ← AddItemRemovBindMenu / RemoveBind
//   `IdentifyVec`         ← GetIdentifyGroupId / GetIdentifyEnchantId ← AddIdentifyMenu
//   ★ 上列四个函数的**共同上游** = `AddCastMenu` ← `spell_item_mod::HandleAfterCast`（施法路径）⇒ 地图线程。
//   ❌ **跳过 `RemoveGemInfo`**（批 3 修正）: 它的读者只有 `AddGemList` / `RemoveGem`, 而二者**只能**由
//      `OnPlayerGossipSelect`（`CMSG_GOSSIP_SELECT_OPTION` = `PROCESS_THREADUNSAFE` = **只世界线程**）到达
//      ⇒ 与 `.reload config` 驱动 `Load()` 的线程相同 ⇒ 就地重填即安全。
//      ⚠️ 原判定按"`AddCastMenu` 连带"把它算进"要双缓冲"是**过度包含** —— `AddCastMenu` 调的是
//         `AddRemoveGemMenu`, 后者只查 `GetGemName`、**不读**本表。与 `RateStoneVec` 同理。
//   ---- 批 4（跨组件 `GS`；**归属按"写点"** ⇒ 归本模块）----
//   `HiddenItemInfo`      ← `ApplyHiddenItem` ← `OnPlayerEquip`（`PLAYERHOOK_ON_EQUIP`；
//                           `CMSG_AUTOEQUIP_ITEM` / `CMSG_SWAP_ITEM` 都是 `PROCESS_INPLACE` ⇒ 两线程）
//                           + `GS::UpdateGS`（`GS.cpp`；← `OnPlayerLogin` 世界线程）
//   ★ 该表原**声明/定义在 `GS.h` / `GS.cpp`**(struct + 变量), 但**装载方是本文件的 `Load()`**
//     ⇒ 双缓冲的 atomic/墓地必须与**写者同 TU** ⇒ 定义搬到本文件, `GS.cpp` 改走公开访问器。
//
// ★★ 上面用到的 4 个 opcode 全是 `PROCESS_INPLACE`。判据: `MapSessionFilter::Process`
//    （地图线程用，WorldSession.cpp:65-83）与 `WorldSessionFilter::Process`（世界线程用，:87-106）
//    **对 `PROCESS_INPLACE` 都 `return true`**（实例化点 Map.cpp:446-447 / WorldSessionMgr.cpp:132/167）
//    ⇒ 同一个包"谁先取到谁处理" ⇒ **线程不确定** ⇒ 一律按"两线程都可能"处理。
//
// 方案: "先填满私有表 → 最后一步 store(release) 发布 → 旧表交墓地(永不释放)"。读者只做一次
//       acquire load ⇒ **零阻塞**（不引互斥量: 这 6 张表的读者在地图线程热路径上，持锁会把
//       多张地图串到同一条缓存行）。
// ⚠️ 旧表**永不释放**是硬要求: 读者可能持有表内条目的引用跨越若干语句；且 `IsCurrencyLike` 的
//    `find(begin, end)` 必须来自**同一张表** ⇒ 每个读者函数只取一次引用。
// ==================================================================================================
namespace
{
    using ItemBuyTable       = std::vector<ItemBuyTemplate>;
    using ItemVendorBuyTable = std::vector<ItemVendorBuyTemplate>;
    using ItemEquipTable     = std::unordered_map<uint32 /*entry*/, uint32 /*reqId*/>;
    using ItemSaleTable      = std::vector<ItemSaleTemplate>;
    using ItemUseTable       = std::vector<ItemUseTemplate>;
    using CurrencyLikeTable  = std::vector<uint32 /*itemid*/>;
    using CreateEnchantTable = std::vector<CreateEnchantTemplate>;
    using EnchantGroupTable  = std::vector<EnchantGroupTemplate>;
    using UpgradeTable       = std::vector<ItemUpgradeTemplate>;
    using ItemExchangeTable  = std::vector<ItemExchangeTemplate>;
    using ItemUnbindCostTable= std::vector<ItemUnbindCostTemplate>;
    using IdentifyTable      = std::vector<IdentifyTemplate>;
    using HiddenItemTable    = std::vector<HiddenItemTemplate>;   // 批 4: struct 在 GS.h, 归属归本模块

    std::atomic<ItemBuyTable*>       g_itemBuyTable{ nullptr };
    std::atomic<ItemVendorBuyTable*> g_itemVendorBuyTable{ nullptr };
    std::atomic<ItemEquipTable*>     g_itemEquipTable{ nullptr };
    std::atomic<ItemSaleTable*>      g_itemSaleTable{ nullptr };
    std::atomic<ItemUseTable*>       g_itemUseTable{ nullptr };
    std::atomic<CurrencyLikeTable*>  g_currencyLikeTable{ nullptr };
    std::atomic<CreateEnchantTable*> g_createEnchantTable{ nullptr };
    std::atomic<EnchantGroupTable*>  g_enchantGroupTable{ nullptr };
    std::atomic<UpgradeTable*>       g_upgradeTable{ nullptr };
    std::atomic<ItemExchangeTable*>  g_itemExchangeTable{ nullptr };
    std::atomic<ItemUnbindCostTable*> g_itemUnbindCostTable{ nullptr };
    std::atomic<IdentifyTable*>      g_identifyTable{ nullptr };
    std::atomic<HiddenItemTable*>    g_hiddenItemTable{ nullptr };

    std::vector<std::unique_ptr<ItemBuyTable>>       g_itemBuyGraveyard;        // ★ 旧表永不释放
    std::vector<std::unique_ptr<ItemVendorBuyTable>> g_itemVendorBuyGraveyard;
    std::vector<std::unique_ptr<ItemEquipTable>>     g_itemEquipGraveyard;
    std::vector<std::unique_ptr<ItemSaleTable>>      g_itemSaleGraveyard;
    std::vector<std::unique_ptr<ItemUseTable>>       g_itemUseGraveyard;
    std::vector<std::unique_ptr<CurrencyLikeTable>>  g_currencyLikeGraveyard;
    std::vector<std::unique_ptr<CreateEnchantTable>> g_createEnchantGraveyard;
    std::vector<std::unique_ptr<EnchantGroupTable>>  g_enchantGroupGraveyard;
    std::vector<std::unique_ptr<UpgradeTable>>       g_upgradeGraveyard;
    std::vector<std::unique_ptr<ItemExchangeTable>>  g_itemExchangeGraveyard;
    std::vector<std::unique_ptr<ItemUnbindCostTable>> g_itemUnbindCostGraveyard;
    std::vector<std::unique_ptr<IdentifyTable>>      g_identifyGraveyard;
    std::vector<std::unique_ptr<HiddenItemTable>>    g_hiddenItemGraveyard;

    std::mutex g_itemModLoadMutex;   // 只串行化 `Load()` 自身（读者完全不取锁）

    ItemBuyTable const       g_itemBuyEmpty;          // 兜底（尚未装载时）
    ItemVendorBuyTable const g_itemVendorBuyEmpty;
    ItemEquipTable const     g_itemEquipEmpty;
    ItemSaleTable const      g_itemSaleEmpty;
    ItemUseTable const       g_itemUseEmpty;
    CurrencyLikeTable const  g_currencyLikeEmpty;
    CreateEnchantTable const g_createEnchantEmpty;
    EnchantGroupTable const  g_enchantGroupEmpty;
    UpgradeTable const       g_upgradeEmpty;
    ItemExchangeTable const  g_itemExchangeEmpty;
    ItemUnbindCostTable const g_itemUnbindCostEmpty;
    IdentifyTable const      g_identifyEmpty;
    HiddenItemTable const    g_hiddenItemEmpty;

    ItemBuyTable const& ItemBuyTableRef()
    {
        ItemBuyTable const* t = g_itemBuyTable.load(std::memory_order_acquire);
        return t ? *t : g_itemBuyEmpty;
    }

    ItemVendorBuyTable const& ItemVendorBuyTableRef()
    {
        ItemVendorBuyTable const* t = g_itemVendorBuyTable.load(std::memory_order_acquire);
        return t ? *t : g_itemVendorBuyEmpty;
    }

    ItemEquipTable const& ItemEquipTableRef()
    {
        ItemEquipTable const* t = g_itemEquipTable.load(std::memory_order_acquire);
        return t ? *t : g_itemEquipEmpty;
    }

    ItemSaleTable const& ItemSaleTableRef()
    {
        ItemSaleTable const* t = g_itemSaleTable.load(std::memory_order_acquire);
        return t ? *t : g_itemSaleEmpty;
    }

    ItemUseTable const& ItemUseTableRef()
    {
        ItemUseTable const* t = g_itemUseTable.load(std::memory_order_acquire);
        return t ? *t : g_itemUseEmpty;
    }

    CurrencyLikeTable const& CurrencyLikeTableRef()
    {
        CurrencyLikeTable const* t = g_currencyLikeTable.load(std::memory_order_acquire);
        return t ? *t : g_currencyLikeEmpty;
    }

    CreateEnchantTable const& CreateEnchantTableRef()
    {
        CreateEnchantTable const* t = g_createEnchantTable.load(std::memory_order_acquire);
        return t ? *t : g_createEnchantEmpty;
    }

    EnchantGroupTable const& EnchantGroupTableRef()
    {
        EnchantGroupTable const* t = g_enchantGroupTable.load(std::memory_order_acquire);
        return t ? *t : g_enchantGroupEmpty;
    }

    UpgradeTable const& UpgradeTableRef()
    {
        UpgradeTable const* t = g_upgradeTable.load(std::memory_order_acquire);
        return t ? *t : g_upgradeEmpty;
    }

    ItemExchangeTable const& ItemExchangeTableRef()
    {
        ItemExchangeTable const* t = g_itemExchangeTable.load(std::memory_order_acquire);
        return t ? *t : g_itemExchangeEmpty;
    }

    ItemUnbindCostTable const& ItemUnbindCostTableRef()
    {
        ItemUnbindCostTable const* t = g_itemUnbindCostTable.load(std::memory_order_acquire);
        return t ? *t : g_itemUnbindCostEmpty;
    }

    IdentifyTable const& IdentifyTableRef()
    {
        IdentifyTable const* t = g_identifyTable.load(std::memory_order_acquire);
        return t ? *t : g_identifyEmpty;
    }

    HiddenItemTable const& HiddenItemTableRef()
    {
        HiddenItemTable const* t = g_hiddenItemTable.load(std::memory_order_acquire);
        return t ? *t : g_hiddenItemEmpty;
    }
}

// ==================================================================================================
// 倍率注入
// ==================================================================================================
void ItemMod::RegisterRateProvider(ItemModRateProvider fn)
{
    // 多播: 军衔(序位 39)与 VIP(序位 41)各注册一次, 分别只累加自己那一半。
    if (fn)
        m_rateProviders.push_back(std::move(fn));
}

// ⚠️ 2026-09-20 删除: 这里原有 `ItemMod::RegisterRecoveryEntries(std::vector<uint32> const&)`,
//    B2 预留的"把 Recovery 的条目推过来"注入口。它**从未有过调用方**, 且已被 base 的中立接缝
//    (`sCF->GetRecoveryRewId`, 见 `CommonFunc.h` 上方 (9))取代 —— 后者由物品域在
//    `SendItemEntryData()` 里**运行时现查**, 不依赖装载顺序。留着会形成第二套机制(且是有序依赖的
//    那套), 反而误导后续维护者。逐条论证见 `mod-zh-economy/src/Recovery/Recovery.h` 的
//    [跨批发现] (1)。同时删除了成员 `m_recoveryEntries` 与 `InitUIItemEntryData()` 里的消费循环。

void ItemMod::GetInjectRate(Player* player, ItemModRateType type, uint32& vipRate, uint32& hrRate) const
{
    vipRate = 0;
    hrRate = 0;

    for (ItemModRateProvider const& fn : m_rateProviders)
        fn(player, uint32(type), vipRate, hrRate);
}

// ==================================================================================================
// 数据加载
// ==================================================================================================
void ItemMod::LoadBuyEquipSaleUse()
{
    // 先填满 5 张**私有表**，全部填完后再统一发布（见文件上方"配置表 —— RCU-lite 双缓冲"）。
    // 这样读者在整个装载过程中始终看到**上一版完整表**，而不是"清空了一半"的表。
    auto vendorBuy = std::make_unique<ItemVendorBuyTable>();
    if (QueryResult result = WorldDatabase.Query(
            "SELECT 物品ID, 需求模板ID, 商人ID, 客户端位, 购买上限 FROM _物品_商人购买"))
    {
        do
        {
            Field* fields = result->Fetch();
            ItemVendorBuyTemplate temp;
            temp.item        = fields[0].Get<uint32>();
            temp.reqId       = fields[1].Get<uint32>();
            temp.vendor      = fields[2].Get<uint32>();
            temp.clientSlot  = fields[3].Get<uint8>();
            temp.buyMaxCount = fields[4].Get<uint32>();
            vendorBuy->push_back(temp);
        } while (result->NextRow());
    }

    auto buy = std::make_unique<ItemBuyTable>();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID, 需求模板ID FROM _物品_当购买时"))
    {
        do
        {
            Field* fields = result->Fetch();
            ItemBuyTemplate temp;
            temp.entry = fields[0].Get<uint32>();
            temp.reqId = fields[1].Get<uint32>();
            buy->push_back(temp);
        } while (result->NextRow());
    }

    auto equip = std::make_unique<ItemEquipTable>();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID, 需求模板ID FROM _物品_当装备时"))
    {
        do
        {
            Field* fields = result->Fetch();
            equip->insert(std::make_pair(fields[0].Get<uint32>(), fields[1].Get<uint32>()));
        } while (result->NextRow());
    }

    auto sale = std::make_unique<ItemSaleTable>();
    if (QueryResult result = WorldDatabase.Query(
            "SELECT 物品ID, 奖励模板ID, 获得奖励几率, GM命令组 FROM _物品_当售卖时"))
    {
        do
        {
            Field* fields = result->Fetch();
            ItemSaleTemplate temp;
            temp.entry     = fields[0].Get<uint32>();
            temp.rewId     = fields[1].Get<uint32>();
            temp.rewChance = fields[2].Get<uint32>();
            temp.command   = fields[3].Get<std::string>();
            sale->push_back(temp);
        } while (result->NextRow());
    }

    auto use = std::make_unique<ItemUseTable>();
    if (QueryResult result = WorldDatabase.Query(
            "SELECT 物品ID, 需求模板ID, 奖励模板ID, 获得奖励几率, GM命令组, "
            "触发技能ID1, 触发技能ID2, 触发技能ID3 FROM _物品_当使用时"))
    {
        do
        {
            Field* fields = result->Fetch();
            ItemUseTemplate temp;
            temp.entry     = fields[0].Get<uint32>();
            temp.reqId     = fields[1].Get<uint32>();
            temp.rewId     = fields[2].Get<uint32>();
            temp.rewChance = fields[3].Get<uint32>();
            temp.command   = fields[4].Get<std::string>();
            temp.spellId1  = fields[5].Get<uint32>();
            temp.spellId2  = fields[6].Get<uint32>();
            temp.spellId3  = fields[7].Get<uint32>();
            use->push_back(temp);
        } while (result->NextRow());
    }

    ItemDesMap.clear();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID, 额外描述, 英雄模式文本 FROM _物品_额外描述"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 entry = fields[0].Get<uint32>();
            ItemDesTemplate temp;
            temp.description = fields[1].Get<std::string>();
            temp.heroText    = fields[2].Get<std::string>();
            ItemDesMap.insert(std::make_pair(entry, temp));
        } while (result->NextRow());
    }

    // 旧核心此处整段被注释掉(_itemmod_add 未启用), 这里同样不加载, ItemAddVec 恒为空。
    ItemAddVec.clear();

    // ★ 全部填完, 最后一步统一发布(release store) + 旧表交墓地(永不释放)。
    //   顺序: 先 store 再 emplace_back —— store 之后旧表仍被墓地持有, 而读者可能正持其引用。
    g_itemVendorBuyTable.store(vendorBuy.get(), std::memory_order_release);
    g_itemVendorBuyGraveyard.emplace_back(std::move(vendorBuy));

    g_itemBuyTable.store(buy.get(), std::memory_order_release);
    g_itemBuyGraveyard.emplace_back(std::move(buy));

    g_itemEquipTable.store(equip.get(), std::memory_order_release);
    g_itemEquipGraveyard.emplace_back(std::move(equip));

    g_itemSaleTable.store(sale.get(), std::memory_order_release);
    g_itemSaleGraveyard.emplace_back(std::move(sale));

    g_itemUseTable.store(use.get(), std::memory_order_release);
    g_itemUseGraveyard.emplace_back(std::move(use));
}

void ItemMod::Load()
{
    // ★ 串行化 `Load()` 自身（读者完全不取锁 —— 见文件上方"配置表 —— RCU-lite 双缓冲"）。
    //   ⚠️ `LoadBuyEquipSaleUse()` 必须在**本锁内**调用（它要发布 5 张表、会写墓地）；
    //      `std::mutex` 不可重入 ⇒ 锁只在这一处取，那个函数自己不取锁。
    std::lock_guard<std::mutex> guard(g_itemModLoadMutex);

    LoadBuyEquipSaleUse();

    RateStoneVec.clear();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID, 类型, 提高成功几率 FROM _物品_几率宝石"))
    {
        do
        {
            Field* fields = result->Fetch();
            RateStoneTemplate temp;
            temp.entry = fields[0].Get<uint32>();
            temp.type  = RateStoneTypes(fields[1].Get<uint32>());
            temp.rate  = fields[2].Get<uint32>();
            RateStoneVec.push_back(temp);
        } while (result->NextRow());
    }

    // ★ 批 3: `ItemUnbindCostInfo` 改为"先填私有表 → 统一发布"(见文件上方"配置表 —— RCU-lite 双缓冲")。
    auto unbindCost = std::make_unique<ItemUnbindCostTable>();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID, 需求模板ID FROM _物品_解除绑定"))
    {
        do
        {
            Field* fields = result->Fetch();
            ItemUnbindCostTemplate temp;
            temp.entry = fields[0].Get<uint32>();
            temp.reqId = fields[1].Get<uint32>();
            unbindCost->push_back(temp);
        } while (result->NextRow());
    }

    // ⚠️ `RemoveGemInfo` 维持就地重填(读者全在 gossip 路径 = 世界线程, 与 Load() 同线程; 见 ItemMod.h)。
    RemoveGemInfo.clear();
    if (QueryResult result = WorldDatabase.Query("SELECT 宝石物品ID, 需求模板ID, 成功几率 FROM _物品_移除宝石"))
    {
        do
        {
            Field* fields = result->Fetch();
            RemoveGemTemplate temp;
            temp.entry  = fields[0].Get<uint32>();
            temp.reqId  = fields[1].Get<uint32>();
            temp.chance = fields[2].Get<uint32>();
            RemoveGemInfo.push_back(temp);
        } while (result->NextRow());
    }

    // ★ 批 3: `ItemExchangeInfo` / `UpgradeVec` 同样改私有表。
    auto itemExchange = std::make_unique<ItemExchangeTable>();
    if (QueryResult result = WorldDatabase.Query(
            "SELECT 物品ID, 升级后物品ID, 需求模板ID, 成功几率, 升级方式, 失败时奖励模板ID, "
            "失败时是否摧毁原物品, 升级后是否保留附魔效果 FROM _物品_升级"))
    {
        do
        {
            Field* fields = result->Fetch();
            ItemExchangeTemplate temp;
            temp.item          = fields[0].Get<uint32>();
            temp.exchangeditem = fields[1].Get<uint32>();
            temp.reqId         = fields[2].Get<uint32>();
            temp.chance        = fields[3].Get<uint32>();
            temp.flag          = fields[4].Get<bool>();
            temp.rewIdOnFail   = fields[5].Get<uint32>();
            temp.destroyOnFail = fields[6].Get<bool>();
            temp.keepEnchant   = fields[7].Get<bool>();
            itemExchange->push_back(temp);
        } while (result->NextRow());
    }

    auto upgrade = std::make_unique<UpgradeTable>();
    if (QueryResult result = WorldDatabase.Query(
            "SELECT 附魔ID, 上级附魔ID, 需求模板ID, 移除时附魔奖励模板ID, 菜单文本, 成功几率, "
            "物品类型掩码, 分组掩码, 职业掩码 FROM _物品_强化"))
    {
        do
        {
            Field* fields = result->Fetch();
            ItemUpgradeTemplate temp;
            temp.enchantId          = fields[0].Get<uint32>();
            temp.prevEnchantId      = fields[1].Get<uint32>();
            temp.enchantReqId       = fields[2].Get<uint32>();
            temp.removeEnchantRewId = fields[3].Get<uint32>();
            temp.description        = fields[4].Get<std::string>();
            temp.chance             = fields[5].Get<uint32>();
            temp.itemMask           = fields[6].Get<uint32>();
            temp.enchantMask        = fields[7].Get<uint32>();
            temp.classMask          = fields[8].Get<uint32>();
            upgrade->push_back(temp);
        } while (result->NextRow());
    }

    GemCountLimitInfo.clear();
    GetmCountLimitMap.clear();
    if (QueryResult result = WorldDatabase.Query("SELECT 宝石物品ID, 数量上限 FROM _物品_宝石上限"))
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 entry = fields[0].Get<uint32>();
            if (sObjectMgr->GetItemTemplate(entry))
                if (uint32 count = fields[1].Get<uint32>())
                {
                    GetmCountLimitMap.insert(std::make_pair(entry, count));

                    GemCountLimitTemplate temp;
                    temp.entry      = entry;
                    temp.limitCount = count;
                    GemCountLimitInfo.push_back(temp);
                }
        } while (result->NextRow());
    }

    // ★ 批 3: `IdentifyVec` 同样改私有表(见文件上方"配置表 —— RCU-lite 双缓冲")。
    auto identify = std::make_unique<IdentifyTable>();
    // 注意: 旧核心英文分支少选了最后一列(是否需要当前位置有附魔), 会导致 fields[5] 越界。
    //       中文分支(线上真实表结构)是 6 列, 这里按中文分支取。
    if (QueryResult result = WorldDatabase.Query(
            "SELECT 物品ID, 附魔组模板ID, 需求模板ID, 附魔位置, 菜单文本, 是否需要当前位置有附魔 "
            "FROM _物品_刷新附魔"))
    {
        do
        {
            Field* fields = result->Fetch();
            IdentifyTemplate temp;
            temp.entry          = fields[0].Get<uint32>();
            temp.groupId        = fields[1].Get<uint32>();
            temp.reqId          = fields[2].Get<uint32>();
            temp.slot           = fields[3].Get<uint32>();
            temp.gossipText     = fields[4].Get<std::string>();
            temp.slotHasEnchant = fields[5].Get<bool>();
            identify->push_back(temp);
        } while (result->NextRow());
    }

    // ★ 批 2: `CreateEnchantVec` / `EnchantGroupVec` 改为"先填私有表 → 最后统一发布"
    //   (见文件上方"配置表 —— RCU-lite 双缓冲")。`GCAddonEnchantGroupVec` 维持就地清空重填
    //   —— 它全仓零读者(只写不读), 不涉数据竞争。
    auto createEnchant = std::make_unique<CreateEnchantTable>();
    if (QueryResult result = WorldDatabase.Query(
            "SELECT 物品ID, 附魔组模板ID, 附魔位置, 自带附魔几率 FROM _物品_自带附魔"))
    {
        do
        {
            Field* fields = result->Fetch();
            CreateEnchantTemplate temp;
            temp.entry   = fields[0].Get<uint32>();
            temp.groupId = fields[1].Get<uint32>();
            temp.slot    = fields[2].Get<uint8>();
            temp.chance  = fields[3].Get<float>();
            createEnchant->push_back(temp);
        } while (result->NextRow());
    }

    auto enchantGroup = std::make_unique<EnchantGroupTable>();
    GCAddonEnchantGroupVec.clear();
    if (QueryResult result = WorldDatabase.Query("SELECT 附魔组模板ID, 附魔ID, 抽取几率 FROM _模板_附魔组"))
    {
        do
        {
            Field* fields = result->Fetch();
            EnchantGroupTemplate temp;
            temp.groupId = fields[0].Get<uint32>();
            uint32 enchantId = fields[1].Get<uint32>();
            temp.enchantId = enchantId;
            temp.chance    = fields[2].Get<float>();
            enchantGroup->push_back(temp);

            if (std::find(GCAddonEnchantGroupVec.begin(), GCAddonEnchantGroupVec.end(), enchantId)
                == GCAddonEnchantGroupVec.end())
                GCAddonEnchantGroupVec.push_back(enchantId);
        } while (result->NextRow());
    }

    // ★ 发布 `CreateEnchantVec` / `EnchantGroupVec`(批 2)。读者跨文件 ⇒ 见 `ItemMod::GetCreateEnchantTable`。
    g_createEnchantTable.store(createEnchant.get(), std::memory_order_release);
    g_createEnchantGraveyard.emplace_back(std::move(createEnchant));
    g_enchantGroupTable.store(enchantGroup.get(), std::memory_order_release);
    g_enchantGroupGraveyard.emplace_back(std::move(enchantGroup));

    // ★ 发布批 3 的 4 张(在 `Load()` 锁内 ⇒ 写墓地已串行化)。读者跨文件 ⇒ 见对应的
    //   `GetItemUnbindCostTable` / `GetItemExchangeTable` / `GetUpgradeTable` / `GetIdentifyTable`。
    g_itemUnbindCostTable.store(unbindCost.get(), std::memory_order_release);
    g_itemUnbindCostGraveyard.emplace_back(std::move(unbindCost));
    g_itemExchangeTable.store(itemExchange.get(), std::memory_order_release);
    g_itemExchangeGraveyard.emplace_back(std::move(itemExchange));
    g_upgradeTable.store(upgrade.get(), std::memory_order_release);
    g_upgradeGraveyard.emplace_back(std::move(upgrade));
    g_identifyTable.store(identify.get(), std::memory_order_release);
    g_identifyGraveyard.emplace_back(std::move(identify));

    // 旧核心此处调用 sObjectMgr->RestItemQueryData() 重算物品查询缓存。
    // 新核心 GetItemTemplate 每次直查 _itemTemplateStore, 无对应缓存需要刷新, 故不迁移。

    // ★ 批 4: `HiddenItemInfo` 改"先填私有表 → 统一发布"(见文件上方"配置表 —— RCU-lite 双缓冲")。
    auto hiddenItem = std::make_unique<HiddenItemTable>();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID FROM _物品_背包中获得属性"))
    {
        do
        {
            Field* fields = result->Fetch();
            HiddenItemTemplate temp;
            temp.entry = fields[0].Get<uint32>();
            hiddenItem->push_back(temp);
        } while (result->NextRow());
    }
    g_hiddenItemTable.store(hiddenItem.get(), std::memory_order_release);
    g_hiddenItemGraveyard.emplace_back(std::move(hiddenItem));

    auto currencyLike = std::make_unique<CurrencyLikeTable>();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID FROM _物品_徽章掉落方式"))
    {
        do
        {
            currencyLike->push_back(result->Fetch()[0].Get<uint32>());
        } while (result->NextRow());
    }

    DayLimitItemMap.clear();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID, 每日上限 FROM _物品_每日上限"))
    {
        do
        {
            Field* fields = result->Fetch();
            DayLimitItemMap.insert(std::make_pair(fields[0].Get<uint32>(), fields[1].Get<uint32>()));
        } while (result->NextRow());
    }

    // ★ 发布 `CurrencyLikeItemVec`（批 1 的其余 5 张已在 `LoadBuyEquipSaleUse()` 内发布；
    //   批 2 的 2 张 + 批 3 的 4 张已在上方发布）。
    g_currencyLikeTable.store(currencyLike.get(), std::memory_order_release);
    g_currencyLikeGraveyard.emplace_back(std::move(currencyLike));

    // 解绑记录(替代旧核心 Item::UnBinded) —— 角色库
    LoadItemUnbindedAll();

    // 无补丁物品(序位 20 的子项 NoPatchItem) —— 旧核心 DataLoader.cpp:260 的 `sNoPatchItem->Load()`
    //   ① Load()          : 世界库 15 张 `_物品_无补丁*` 配置表
    //   ② LoadStateAll()  : 角色库 `_物品_无补丁实例`(替代旧核心 item_instance 的 8 个自定义列)
    //   ★ 两者都必须在 `.reload config` 时重跑: Load() 内含 10 处 clear(), 是幂等的。
    sNoPatchItem->Load();
    sNoPatchItem->LoadStateAll();
}

// ---- 跨文件读者访问口 (RCU-lite 双缓冲, 见文件上方"配置表 —— RCU-lite 双缓冲") ----
//   ⚠️ 匿名命名空间跨不了文件 ⇒ 转发到 `.cpp` 内定义的 `XxxTableRef()`(带 acquire load + 空表兜底)。
std::vector<CreateEnchantTemplate> const& ItemMod::GetCreateEnchantTable()
{
    return CreateEnchantTableRef();
}

std::vector<EnchantGroupTemplate> const& ItemMod::GetEnchantGroupTable()
{
    return EnchantGroupTableRef();
}

// 批 3 的 4 张（`RemoveGemInfo` 维持不转 ⇒ 无访问器）
std::vector<ItemUpgradeTemplate> const& ItemMod::GetUpgradeTable()
{
    return UpgradeTableRef();
}

std::vector<ItemExchangeTemplate> const& ItemMod::GetItemExchangeTable()
{
    return ItemExchangeTableRef();
}

std::vector<ItemUnbindCostTemplate> const& ItemMod::GetItemUnbindCostTable()
{
    return ItemUnbindCostTableRef();
}

std::vector<IdentifyTemplate> const& ItemMod::GetIdentifyTable()
{
    return IdentifyTableRef();
}

// 批 4（跨组件 `GS`；struct 定义在 GS.h、变量归本模块）
std::vector<HiddenItemTemplate> const& ItemMod::GetHiddenItemTable()
{
    return HiddenItemTableRef();
}

// ==================================================================================================
// 掩码 / 槽位
// ==================================================================================================
uint32 ItemMod::GetEnchantStartSlot(uint32 itemMask)
{
    switch (itemMask)
    {
        case ITEM_MASK_SUIT:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 1));
        case ITEM_MASK_ORNAMENT:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 2));
        case ITEM_MASK_2H_WEAPON:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 3));
        case ITEM_MASK_1H_WEAPON:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 4));
        case ITEM_MASK_OFFHAND:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 5));
        case ITEM_MASK_RANGED:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 6));
        case ITEM_MASK_SHIRT:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 7));
        case ITEM_MASK_TABARD:
            return MAX_ENCHANTMENT_SLOT - uint32(sSwitch->GetValueByIndex(ST_ENCHANTSLOT_MAX, 8));
        case ITEM_MASK_SIGIL:
            return MAX_ENCHANTMENT_SLOT - COUNT_SIGIL;
        default:
            return 0;
    }
}

uint32 ItemMod::GetItemMask(uint32 entry)
{
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);
    if (!proto)
        return ITEM_MASK_NONE;

    if (proto->Class != ITEM_CLASS_WEAPON && proto->Class != ITEM_CLASS_ARMOR)
        return ITEM_MASK_NONE;

    if (proto->Class == ITEM_CLASS_WEAPON && proto->SubClass == ITEM_SUBCLASS_WEAPON_WAND)
        return ITEM_MASK_RANGED;

    switch (proto->InventoryType)
    {
        // 饰物
        case INVTYPE_NECK:
        case INVTYPE_FINGER:
        case INVTYPE_TRINKET:
        case INVTYPE_CLOAK:
            return ITEM_MASK_ORNAMENT;
        // 八件套
        case INVTYPE_HEAD:
        case INVTYPE_SHOULDERS:
        case INVTYPE_CHEST:
        case INVTYPE_WAIST:
        case INVTYPE_LEGS:
        case INVTYPE_FEET:
        case INVTYPE_WRISTS:
        case INVTYPE_HANDS:
        case INVTYPE_ROBE:
            return ITEM_MASK_SUIT;
        // 衬衣
        case INVTYPE_BODY:
            return ITEM_MASK_SHIRT;
        // 战袍
        case INVTYPE_TABARD:
            return ITEM_MASK_TABARD;
        // 双手 / 弓 / 弩 / 枪
        case INVTYPE_2HWEAPON:
        case INVTYPE_RANGEDRIGHT:   // 不能包括魔杖
        case INVTYPE_RANGED:
            return ITEM_MASK_2H_WEAPON;
        // 单手 / 主手
        case INVTYPE_WEAPON:
        case INVTYPE_WEAPONMAINHAND:
            return ITEM_MASK_1H_WEAPON;
        // 盾 / 副手
        case INVTYPE_SHIELD:
        case INVTYPE_WEAPONOFFHAND:
            return ITEM_MASK_OFFHAND;
        // 远程
        case INVTYPE_THROWN:        // 包括魔杖
        case INVTYPE_RELIC:
            return ITEM_MASK_RANGED;
        case INVTYPE_BAG:
        case INVTYPE_HOLDABLE:
        case INVTYPE_AMMO:
        case INVTYPE_QUIVER:
        default:
            return ITEM_MASK_NONE;
    }
}

bool ItemMod::CanApply(uint32 mask, Item* item, ITEM_ENCHANT_TYPES type)
{
    ItemTemplate const* proto = item->GetTemplate();
    if (!proto)
        return false;

    switch (type)
    {
        case ITEM_ENCHANT_UPGRADE:
            return (mask & GetItemMask(item->GetEntry())) != 0;
        case ITEM_ENCHANT_WEAPON_PERM:
            return (mask & ITEM_MASK_WEAPON_PERM) != 0;
        case ITEM_ENCHANT_SIGIL:
            return (mask & ITEM_MASK_SIGIL) != 0;
        default:
            return false;
    }
}

bool ItemMod::CheckClass(Player* player, uint32 classMask)
{
    return (classMask & player->getClassMask()) != 0;
}

uint32 ItemMod::ComputeEnchantMask(Item* item)
{
    // 替代旧核心缓存字段 Item::enchantMask(setEnchantMask 写回物品)。
    // 纯函数: 遍历物品当前全部附魔位, 把命中 UpgradeVec 的分组掩码按位或起来。
    UpgradeTable const& UpgradeVec = UpgradeTableRef();   // ★ 局部名遮蔽(批 3)

    uint32 mask = 0;

    for (uint8 slot = PROP_ENCHANTMENT_SLOT_0; slot < MAX_ENCHANTMENT_SLOT; ++slot)
    {
        uint32 currEnchantId = item->GetEnchantmentId(EnchantmentSlot(slot));
        if (!currEnchantId)
            continue;

        for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
            if (upgrade.enchantId == currEnchantId)
                if ((mask & upgrade.enchantMask) != upgrade.enchantMask)
                    mask |= upgrade.enchantMask;
    }

    return mask;
}

bool ItemMod::hasEnchantByMask(Item* item, uint32 enchantId)
{
    UpgradeTable const& UpgradeVec = UpgradeTableRef();   // ★ 局部名遮蔽(批 3)

    uint32 enchantMask = 0;
    for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
        if (enchantId == upgrade.enchantId)
            enchantMask = upgrade.enchantMask;

    if (enchantMask == 0)
        return true;

    // 旧核心读 item->enchantMask(setEnchantMask 的缓存), 这里现算, 语义相同
    return (enchantMask & ComputeEnchantMask(item)) != enchantMask;
}

bool ItemMod::IsUpgradeSetted(Player* player, Item* item, ITEM_ENCHANT_TYPES type)
{
    // ★ 局部名遮蔽(批 3): 本函数内下方有 3 处读同一张表 ⇒ 只取一次引用。
    UpgradeTable const& UpgradeVec = UpgradeTableRef();

    uint32 itemMask = GetItemMask(item->GetEntry());

    switch (type)
    {
        case ITEM_ENCHANT_UPGRADE:
            for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
                if (upgrade.prevEnchantId == 0 && (upgrade.itemMask & itemMask) != 0
                    && (upgrade.classMask & player->getClassMask()) != 0)
                    return true;
            break;
        case ITEM_ENCHANT_WEAPON_PERM:
            for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
                if (upgrade.prevEnchantId == 0 && (upgrade.itemMask & ITEM_MASK_WEAPON_PERM) != 0
                    && (upgrade.classMask & player->getClassMask()) != 0)
                    return true;
            break;
        case ITEM_ENCHANT_SIGIL:
            for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
                if (upgrade.prevEnchantId == 0 && (upgrade.itemMask & ITEM_MASK_SIGIL) != 0
                    && (upgrade.classMask & player->getClassMask()) != 0)
                    return true;
            break;
        default:
            return false;
    }

    return false;
}

// ==================================================================================================
// 描述文本
// ==================================================================================================
std::string ItemMod::GetExDes(uint32 entry, uint32 flag)
{
    // ★ 局部名遮蔽(批 3)。⚠️ 本函数全仓**零调用者**(死代码), 但读者代码仍必须走访问器。
    ItemExchangeTable const& ItemExchangeInfo = ItemExchangeTableRef();

    std::ostringstream oss;
    uint32 reqId = 0;

    for (ItemExchangeTemplate const& exchange : ItemExchangeInfo)
        if (entry == exchange.item && flag == exchange.flag)
        {
            if (sObjectMgr->GetItemTemplate(exchange.exchangeditem))
            {
                reqId = exchange.reqId;
                break;
            }
        }

    if (reqId != 0)
    {
        // 旧核心两个分支输出同一串(flag==0 与 else 内容相同), 这里合并, 输出不变
        oss << "|cFF00FF00「升级需要满足」|r\n";
        oss << sReq->GetExtraDes(reqId);
    }

    return oss.str();
}

std::string ItemMod::GetUnbindDes(uint32 entry)
{
    if (!sObjectMgr->GetItemTemplate(entry))
        return "";

    // ★ 局部名遮蔽(批 3)。⚠️ 本函数全仓**零调用者**(死代码), 但读者代码仍必须走访问器。
    ItemUnbindCostTable const& ItemUnbindCostInfo = ItemUnbindCostTableRef();

    std::ostringstream oss;
    uint32 reqId = 0;

    for (ItemUnbindCostTemplate const& cost : ItemUnbindCostInfo)
        if (entry == cost.entry)
        {
            reqId = cost.reqId;
            break;
        }

    if (reqId != 0)
    {
        oss << "|cFF00FF00「解绑需要满足」|r\n";
        oss << sReq->GetExtraDes(reqId);
    }

    return oss.str();
}

std::string ItemMod::GetMaxGemDes(uint32 entry)
{
    std::ostringstream oss;

    for (GemCountLimitTemplate const& limit : GemCountLimitInfo)
        if (entry == limit.entry)
        {
            oss << "|cFF00FF00「最大镶嵌数量";
            oss << limit.limitCount;
            oss << "」|r\n";
            return oss.str();
        }

    return "";
}

std::string ItemMod::GetUseDes(uint32 entry)
{
    // ★ 局部名遮蔽: 原 `extern` 全局已收进匿名命名空间(见上方"配置表 —— RCU-lite 双缓冲"),
    //   取一次引用后函数体其余代码零改动。
    ItemUseTable const& ItemUseVec = ItemUseTableRef();

    std::ostringstream oss;
    uint32 reqId = 0;

    for (ItemUseTemplate const& use : ItemUseVec)
        if (entry == use.entry)
        {
            reqId = use.reqId;
            break;
        }

    if (reqId != 0)
    {
        oss << "|cFF00FF00「使用需要满足」|r\n";
        oss << sReq->GetExtraDes(reqId);
    }

    return oss.str();
}

std::string ItemMod::GetEquipDes(uint32 entry)
{
    std::ostringstream oss;

    uint32 reqId = GetEquipInfo(entry);

    if (reqId != 0)
    {
        oss << "|cFF00FF00「装备需要满足」|r\n";
        oss << sReq->GetExtraDes(reqId);
    }

    return oss.str();
}

std::string ItemMod::GetBuyDes(uint32 entry)
{
    ItemBuyTable const& ItemBuyVec = ItemBuyTableRef();   // ★ 局部名遮蔽(见上方"配置表 —— RCU-lite 双缓冲")

    std::ostringstream oss;
    uint32 reqId = 0;

    for (ItemBuyTemplate const& buy : ItemBuyVec)
        if (entry == buy.entry)
        {
            reqId = buy.reqId;
            break;
        }

    if (reqId != 0)
    {
        oss << "|cFF00FF00「购买需要满足」|r\n";
        oss << sReq->GetExtraDes(reqId);
    }

    return oss.str();
}

void ItemMod::GetDes(uint32 entry, std::string& description, std::string& heroText)
{
    auto iter = ItemDesMap.find(entry);

    if (iter != ItemDesMap.end())
    {
        description = iter->second.description;
        heroText    = iter->second.heroText;
    }
}

std::string ItemMod::GetDayLimitDes(Player* player, uint32 entry)
{
    std::ostringstream oss;
    uint32 limit = 0;
    uint32 count = 0;

    auto itr = DayLimitItemMap.find(entry);
    if (itr != DayLimitItemMap.end())
        limit = itr->second;
    else
        return "";

    count = GetDayLimitItemCount(player, entry);

    if (count > limit)
        count = limit;

    oss << "|cFF00FF00「每日上限 |cFFFFCC00" << count << "/" << limit << "|r |cFF00FF00」|r\n";

    return oss.str();
}

// ==================================================================================================
// 模板查询
// ==================================================================================================
uint32 ItemMod::GetBuyReqId(uint32 entry, uint32 vendor, uint8 slot)
{
    // ★ 本函数读**两张**表 ⇒ 各取一次引用(见上方"配置表 —— RCU-lite 双缓冲")
    ItemVendorBuyTable const& ItemVendorBuyVec = ItemVendorBuyTableRef();
    ItemBuyTable const& ItemBuyVec = ItemBuyTableRef();

    for (ItemVendorBuyTemplate const& vendorBuy : ItemVendorBuyVec)
        if (entry == vendorBuy.item && vendor == vendorBuy.vendor && slot == vendorBuy.clientSlot)
        {
            if (vendorBuy.reqId != 0)
                return vendorBuy.reqId;

            break;
        }

    for (ItemBuyTemplate const& buy : ItemBuyVec)
        if (entry == buy.entry)
            return buy.reqId;

    return 0;
}

uint32 ItemMod::GetBuyMaxCount(uint32 entry, uint32 vendor, uint8 slot)
{
    ItemVendorBuyTable const& ItemVendorBuyVec = ItemVendorBuyTableRef();   // ★ 局部名遮蔽

    for (ItemVendorBuyTemplate const& vendorBuy : ItemVendorBuyVec)
        if (entry == vendorBuy.item && vendor == vendorBuy.vendor && slot == vendorBuy.clientSlot)
            return vendorBuy.buyMaxCount;

    return 0;
}

uint32 ItemMod::GetEquipInfo(uint32 entry)
{
    ItemEquipTable const& ItemEquipMap = ItemEquipTableRef();   // ★ 局部名遮蔽

    if (!sObjectMgr->GetItemTemplate(entry))
        return 0;

    auto itr = ItemEquipMap.find(entry);
    if (itr != ItemEquipMap.end())
        return itr->second;

    return 0;
}

void ItemMod::GetSaleInfo(uint32 entry, uint32& rewId, uint32& rewChance, std::string& command)
{
    ItemSaleTable const& ItemSaleVec = ItemSaleTableRef();   // ★ 局部名遮蔽

    if (!sObjectMgr->GetItemTemplate(entry))
        return;

    for (ItemSaleTemplate const& sale : ItemSaleVec)
        if (entry == sale.entry)
        {
            rewId     = sale.rewId;
            rewChance = sale.rewChance;
            command   = sale.command;
            break;
        }
}

void ItemMod::GetUseInfo(uint32 entry, uint32& reqId, uint32& rewId, uint32& rewChance,
                         std::string& command, uint32& spellId1, uint32& spellId2, uint32& spellId3)
{
    ItemUseTable const& ItemUseVec = ItemUseTableRef();   // ★ 局部名遮蔽

    if (!sObjectMgr->GetItemTemplate(entry))
        return;

    for (ItemUseTemplate const& use : ItemUseVec)
        if (entry == use.entry)
        {
            reqId     = use.reqId;
            rewId     = use.rewId;
            rewChance = use.rewChance;
            command   = use.command;
            spellId1  = use.spellId1;
            spellId2  = use.spellId2;
            spellId3  = use.spellId3;
            break;
        }
}

// ==================================================================================================
// gossip sender 编解码
// ==================================================================================================
uint8 ItemMod::getSlot(uint32 sender)
{
    return uint8((sender - GOSSIP_SENDER_MAIN) >> 24);
}

uint32 ItemMod::getEnchant(uint32 sender)
{
    return uint32((sender - GOSSIP_SENDER_MAIN) & 0xFFFFFF);
}

uint32 ItemMod::getGemId(uint32 sender)
{
    return uint32((sender - GOSSIP_SENDER_MAIN) & 0xFFFFFF);
}

uint32 ItemMod::senderValue(uint8 slot, uint32 id)
{
    return uint32(GOSSIP_SENDER_MAIN + ((slot << 24) | (id & 0xFFFFFF)));
}

// ==================================================================================================
// 附魔 / 宝石描述
// ==================================================================================================
std::string ItemMod::GetEnchantDescription(Item* /*item*/, uint32 enchantId)
{
    SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(enchantId);
    if (!enchantEntry)
        return sString->GetText(CORE_STR_TYPES(STR_NO_EFFECT));

    for (uint8 i = 0; i < 16; ++i)
        if (strlen(enchantEntry->description[i]))
            return enchantEntry->description[i];

    return sString->GetText(CORE_STR_TYPES(STR_NO_EFFECT));
}

std::string ItemMod::GetItemEnchantDescription(Player* /*player*/, uint32 enchantId)
{
    UpgradeTable const& UpgradeVec = UpgradeTableRef();   // ★ 局部名遮蔽(批 3)

    SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(enchantId);
    if (!enchantEntry)
        return sString->GetText(CORE_STR_TYPES(STR_NO_EFFECT));

    for (ItemUpgradeTemplate const& upgrade : UpgradeVec)
        if (enchantEntry->ID == upgrade.enchantId)
            if (!upgrade.description.empty())
                return upgrade.description;

    for (uint8 i = 0; i < 16; ++i)
        if (strlen(enchantEntry->description[i]))
            return enchantEntry->description[i];

    return sString->GetText(CORE_STR_TYPES(STR_NO_EFFECT));
}

std::string ItemMod::GetGemName(Item* item, uint8 slot)
{
    uint32 enchantId = item->GetEnchantmentId(EnchantmentSlot(slot));
    if (!enchantId)
        return "";

    SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(enchantId);
    if (!enchantEntry)
        return "";

    uint32 gemid = enchantEntry->GemID;
    if (!gemid)
        return "";

    ItemTemplate const* gemProto = sObjectMgr->GetItemTemplate(gemid);
    if (!gemProto)
        return "";

    ItemDisplayInfoEntry const* displayInfo = sItemDisplayInfoStore.LookupEntry(gemProto->DisplayInfoID);
    if (!displayInfo)
        return "";

    std::ostringstream oss;
    oss << "|TInterface/ICONS/" << displayInfo->inventoryIcon << ":28:28:0:0|t "
        << "|c" << std::hex << ItemQualityColors[gemProto->Quality] << std::dec
        << "|Hitem:" << gemid << ":0:0:0:0:0:0:0:0:0|h[" << gemProto->Name1 << "]|h|r";

    return oss.str();
}

uint32 ItemMod::getGemId(Item* item, uint8 slot)
{
    uint32 enchantId = item->GetEnchantmentId(EnchantmentSlot(slot));
    if (!enchantId)
        return 0;

    SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(enchantId);
    if (!enchantEntry)
        return 0;

    return enchantEntry->GemID;
}

std::string ItemMod::GetUIEnchantDescription(Item* item, EnchantmentSlot slot)
{
    uint32 enchantId = item->GetEnchantmentId(slot);
    SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(enchantId);
    if (!enchantEntry)
        return "0";

    for (uint8 i = 0; i < 16; ++i)
        if (strlen(enchantEntry->description[i]))
            return enchantEntry->description[i];

    return "0";
}

// ==================================================================================================
// 几率宝石
// ==================================================================================================
uint32 ItemMod::GetRate(Player* player, RateStoneTypes type)
{
    for (RateStoneTemplate const& stone : RateStoneVec)
        if (type == stone.type)
            if (player->HasItemCount(stone.entry, 1))
                return stone.rate;

    return 0;
}

uint32 ItemMod::GetRateAndDes(Player* player, RateStoneTypes type)
{
    for (RateStoneTemplate const& stone : RateStoneVec)
        if (type == stone.type)
            if (player->HasItemCount(stone.entry, 1))
            {
                player->DestroyItemCount(stone.entry, 1, true);
                return stone.rate;
            }

    return 0;
}

// ==================================================================================================
// 幻化标记
// ==================================================================================================
bool ItemMod::HasTransFlag(Item* item)
{
    for (uint8 slot = PROP_ENCHANTMENT_SLOT_0; slot < MAX_ENCHANTMENT_SLOT; ++slot)
        if (item->GetEnchantmentId(EnchantmentSlot(slot)) == TRANS_FLAG_ENCHANT_ID)
            return true;

    return false;
}

// ==================================================================================================
// 隐藏物品(背包中获得属性)
//
// 旧核心: player->_ApplyItemModsCustom(item, 0, apply) —— 把背包内物品的属性直接叠加到玩家。
// 新核心 `Player::_ApplyItemMods` 为 private 且无钩子, 无法在零核心改动下复现, 故此处只保留
// 判定与 GS 联动(与旧核心同序), 不施加属性。详见 ItemMod.h 顶部"二"。
// ==================================================================================================
void ItemMod::ApplyHiddenItem(Player* player, Item* item, bool apply)
{
    // ★ 局部名遮蔽(批 4): `HiddenItemInfo` 已收进本文件匿名命名空间 ⇒ 走公开访问器(取一次引用)。
    HiddenItemTable const& HiddenItemInfo = HiddenItemTableRef();

    for (HiddenItemTemplate const& hidden : HiddenItemInfo)
        if (item->GetEntry() == hidden.entry)
        {
            // [已知差异] 旧核心此处为 player->_ApplyItemModsCustom(item, 0, apply);
            //            属性施加未迁移(无钩子), 仅保留 GS 评分联动。
            sGS->UpdateGS(player, item->GetEntry(), GS_TYPE_ITEM_HIDDEN, apply);
            return;
        }
}

// ==================================================================================================
// 徽章类物品
// ==================================================================================================
bool ItemMod::IsCurrencyLike(uint32 itemid)
{
    // ★ 必须**只取一次**引用: `find` 的 begin/end 必须来自同一张表(见上方"配置表 —— RCU-lite 双缓冲")
    CurrencyLikeTable const& CurrencyLikeItemVec = CurrencyLikeTableRef();

    return std::find(CurrencyLikeItemVec.begin(), CurrencyLikeItemVec.end(), itemid)
           != CurrencyLikeItemVec.end();
}

// ==================================================================================================
// 每日上限
//
// 旧核心: 数量存在 Player::PDayLimitItemMap(内存) + `item_day` 表(角色库), 由
//         World.cpp 的 ResetDayLimitItem 在每日重置时清空。
// 这里: 数量存在 ItemModPlayerState::dayLimitItems(内存) + `_物品_每日上限记录` 表(角色库)。
//
// 三件套缺一不可:
//   ① 计数 —— `AddDayLimitItemCount()`, 唯一调用点 = 钩子 `OnPlayerStoreNewItem`(ItemModHooks.cpp);
//   ② 下发 —— `SendDayLimitData()`(全量) / `SendDayLimitItemUpdate()`(单条), 客户端
//             `Ghost.Char.DayLimitItem[entry]` 只由 `GC_S_DAYLIMIT` 填充, 不发就恒显示 0/上限;
//   ③ 重置 —— `ResetDayLimitItem()`, 清内存 + 清表, 并给在线玩家补一条 0 的下发。
// ⚠️ 超上限**不拦截**: 核心的 `PlayerScript::OnPlayerStoreNewItem` 是 void(无法否决), 要拦截
//    得在核心加带 bool 返回的入包钩子(未做, 需求见 mod-zh-framework/features.txt 待办)。
// ==================================================================================================
void ItemMod::ResetDayLimitItem()
{
    for (auto const& [accountId, session] : sWorldSessionMgr->GetAllSessions())
    {
        (void)accountId;

        Player* player = session->GetPlayer();
        if (!player)
            continue;

        ItemModPlayerState* state = GetItemModState(player);
        if (!state)
            continue;

        // 先把"昨天非 0 的那些 entry"抄下来 —— clear 之后就不知道要通知哪些物品了。
        // 不发这一轮, 在线玩家的 tooltip 会一直停在昨天的 5/5(客户端只在收到包时更新)。
        std::vector<uint32> entries;
        entries.reserve(state->dayLimitItems.size());
        for (auto const& [entry, count] : state->dayLimitItems)
        {
            (void)count;
            entries.push_back(entry);
        }

        state->dayLimitItems.clear();

        for (uint32 entry : entries)
            SendDayLimitItemUpdate(player, entry, 0);
    }

    CharacterDatabase.Execute("DELETE FROM _物品_每日上限记录");
}

void ItemMod::LoadDayLimitItem(Player* player)
{
    ItemModPlayerState* state = GetItemModState(player, true);
    if (!state)
        return;

    state->dayLimitItems.clear();

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT 物品ID, 今日已获得 FROM _物品_每日上限记录 WHERE 角色GUID = {}",
            player->GetGUID().GetCounter()))
    {
        do
        {
            Field* fields = result->Fetch();
            state->dayLimitItems[fields[0].Get<uint32>()] = fields[1].Get<uint32>();
        } while (result->NextRow());
    }
}

uint32 ItemMod::GetDayLimitItemCount(Player* player, uint32 entry)
{
    ItemModPlayerState* state = GetItemModState(player);
    if (!state)
        return 0;

    auto itr = state->dayLimitItems.find(entry);
    return itr != state->dayLimitItems.end() ? itr->second : 0;
}

void ItemMod::AddDayLimitItemCount(Player* player, uint32 entry, uint32 count)
{
    if (!player || !count)
        return;

    // 只记账 `_物品_每日上限` 里登记过的物品: 未登记的 entry 记了也不会显示, 白占内存 + 白写库。
    if (DayLimitItemMap.find(entry) == DayLimitItemMap.end())
        return;

    ItemModPlayerState* state = GetItemModState(player, true);
    if (!state)
        return;

    uint32& stored = state->dayLimitItems[entry];
    stored += count;

    CharacterDatabase.Execute(
        "INSERT INTO _物品_每日上限记录 (角色GUID, 物品ID, 今日已获得) VALUES ({}, {}, {}) "
        "ON DUPLICATE KEY UPDATE 今日已获得 = {}",
        player->GetGUID().GetCounter(), entry, stored, stored);

    // 立即回推 —— 否则玩家要等下一次 GC_C_RELOAD(重登/重载界面)才能看到分子变化。
    SendDayLimitItemUpdate(player, entry, stored);
}

// 单条下发。客户端 `Ghost_FetchData_DayLimitData`(`GhostPanel/GhostItem.lua:47`) 按**空格**
// 切两段: `<物品ID> <今日已获得>`。上限值不走这里 —— 那是 `GC_S_ITEMENTRY` 第 4 段。
void ItemMod::SendDayLimitItemUpdate(Player* player, uint32 entry, uint32 count)
{
    if (!player)
        return;

    std::ostringstream oss;
    oss << entry << " " << count;
    sGCAddon->SendPacketTo(player, "GC_S_DAYLIMIT", oss.str());
}

// 全量下发(登录补发 / 客户端 GC_C_RELOAD)。只发"该角色确实有计数"的条目。
// ⚠️ 客户端**不会清表**: `Ghost_FetchData_DayLimitData` 只逐个 key 覆盖, 没有 wipe
//    (`GhostPanel/GhostItem.lua:47`), 本地 Lua 表靠重登重建。所以"归零"必须**显式发 0**
//    —— 见 `ResetDayLimitItem()`; 这里少发一条不会自动变 0, 只会保持旧值。
void ItemMod::SendDayLimitData(Player* player)
{
    if (!player)
        return;

    ItemModPlayerState* state = GetItemModState(player);
    if (!state)
        return;

    for (auto const& [entry, count] : state->dayLimitItems)
        SendDayLimitItemUpdate(player, entry, count);
}

// ==================================================================================================
// 分类发放
//
// 旧核心 ItemAddVec 恒为空(加载被注释), 因此循环体从不执行。这里保持同样的空行为。
// ==================================================================================================
void ItemMod::AddCategoryItem(Player* player, Player* target, uint32 categoryId)
{
    for (ItemAddTemplate const& add : ItemAddVec)
    {
        if (categoryId != add.categoryId)
            continue;

        if (ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(add.entry))
        {
            if (AddItem(target, add.entry, add.count))
                ChatHandler(player->GetSession()).PSendSysMessage(
                    "{}获得{} X {}", target->GetName(), pProto->Name1, add.count);
            else
                ChatHandler(player->GetSession()).PSendSysMessage("添加{}失败", pProto->Name1);
        }
    }
}

// ==================================================================================================
// 宝石限制
// ==================================================================================================
bool ItemMod::IsGemLimited(Player* player)
{
    bool flag = false;

    for (auto const& [gemEntry, limitCount] : GetmCountLimitMap)
    {
        int32 count = 0;
        for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
            if (Item* pItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
                count += pItem->GetGemCountWithID(gemEntry);

        if (count >= int32(limitCount))
            flag = true;
    }

    return flag;
}

int32 ItemMod::GetGemCount(Item* pItem, uint32 gemEntry)
{
    if (!pItem)
        return 0;

    int32 count = 0;

    for (uint8 slot = SOCK_ENCHANTMENT_SLOT; slot <= SOCK_ENCHANTMENT_SLOT_3; ++slot)
    {
        uint32 enchantId = pItem->GetEnchantmentId(EnchantmentSlot(slot));

        if (SpellItemEnchantmentEntry const* pEnchant = sSpellItemEnchantmentStore.LookupEntry(enchantId))
            if (sObjectMgr->GetItemTemplate(pEnchant->GemID))
                if (gemEntry == pEnchant->GemID)
                    ++count;
    }

    return count;
}

bool ItemMod::IsGemLimited(Player* player, Item* pItem1, Item* pItem2)
{
    for (auto const& [gemEntry, limitCount] : GetmCountLimitMap)
    {
        int32 count = 0;
        for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
            if (Item* pItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
                count += pItem->GetGemCountWithID(gemEntry);

        if (count + GetGemCount(pItem2, gemEntry) - GetGemCount(pItem1, gemEntry) >= int32(limitCount))
            return true;
    }

    return false;
}

// ==================================================================================================
// GC 插件下发
// ==================================================================================================
void ItemMod::SendData(Player* player)
{
    Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, INVENTORY_SLOT_ITEM_START);
    if (!item)
        return;

    std::ostringstream oss;
    oss << item->GetEntry() << "#";
    oss << item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT) << "*";
    oss << item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT) << "*";
    oss << item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_2) << "*";
    oss << item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_3) << "*";
    oss << item->GetEnchantmentId(BONUS_ENCHANTMENT_SLOT) << "*";
    oss << item->GetItemRandomPropertyId() << "*";

    for (uint8 i = PROP_ENCHANTMENT_SLOT_0; i < MAX_ENCHANTMENT_SLOT; ++i)
        oss << GetUIEnchantDescription(item, EnchantmentSlot(i)) << "*";

    sGCAddon->SendPacketTo(player, "GC_S_ITEMDATA", oss.str());

    // 旧核心此处为 sLog->outString(...), 新核心统一走 LOG_* 且需要分类
    LOG_DEBUG("modules.mod-zh-items", "GC_S_ITEMDATA: {}", oss.str());
}

void ItemMod::SendAllData(Player* player)
{
    SendData(player);
}

namespace
{
// 按旧核心 `GCAddon.cpp:1027-1052` 的字段顺序拼 `GC_S_ITEMENTRY` 的负载:
// 16 段 `^` 分隔, 末段 `gs` 之后**不加**分隔符。顺序与 `UIItemEntryTemplate` 的成员声明一致。
// ⚠️ 单独抽出来是因为下方有**两条**下发路径(表内命中 / 表外合成)必须产出**逐位相同**的串 ——
//    两处各写一遍 ostringstream 迟早会漂移。
void SendItemEntryPacket(Player* player, uint32 entry, UIItemEntryTemplate const& data)
{
    std::ostringstream oss;
    oss << entry << "^";
    oss << data.des << "^";
    oss << data.heroText << "^";
    oss << data.daylimit << "^";
    oss << data.maxGems << "^";
    oss << data.exchange1 << "^";
    oss << data.exchangeReqId1 << "^";
    oss << data.exchange2 << "^";
    oss << data.exchangeReqId2 << "^";
    oss << data.unbindReqId << "^";
    oss << data.useReqId << "^";
    oss << data.equipReqId << "^";
    oss << data.buyReqId << "^";
    oss << data.sellRewId << "^";
    oss << data.recoveryRewId << "^";
    oss << data.gs;

    sGCAddon->SendPacketTo(player, "GC_S_ITEMENTRY", oss.str());
}
} // namespace

// 旧 `GCAddon.cpp:1027-1052 GCAddon::SendItemEntryData(Player*, uint32)`, 逐字等价。
// 链路: 客户端上行 `GC_C_ITEMENTRY <entry>`(旧 `:370-373`) → 本函数 → 下行 `GC_S_ITEMENTRY`。
// 上行 handler 的注册点在 `ItemModHooks.cpp` 的 `AddSC_zh_items_itemmod()`。
// 字段顺序照抄旧核心(16 段 `^` 分隔; 末段 `gs` 之后**不加**分隔符), 与 `UIItemEntryTemplate`
// 的成员声明顺序一致; 未命中 entry 时**不发包**(旧核心同样如此)。
//
// ⚠️ 线程安全: `UIItemEntryMap` 的**唯一写者**是 `InitUIItemEntryData()` —— 批 5 起它既在启动期
//    (`OnLoadCustomDatabaseTable`)也在 `.reload config` 时(`OnAfterConfigLoad(true)`)被调用;
//    本函数的唯一调用者(GCAddon 上行分发)宿主 opcode 是 `CMSG_MESSAGECHAT` =
//    `PROCESS_THREADUNSAFE`(只世界线程), 与写者**同线程** ⇒ 无并发 ⇒ 无需加锁。
//    ★ 将来若新增**地图线程**读者, 这张表必须改双缓冲(否则静默 UB)。
//    (本函数现查的 `sCF->GetRecoveryRewId(...)` 也一样: 提供器的写方 `Recovery::Load()` 与这里
//     同在**世界更新线程** —— 见 `mod-zh-economy/src/Recovery/Recovery.h` 的 [跨批发现] (5)。)
//
// ★ 2026-09-20 补全 `recoveryRewId` 那一位(原为恒 0):
//   旧核心在**装载期**遍历经济域的全局 `RecoveryMap` 填这一列(旧 `ItemMod.cpp:2427-2452`)。
//   新架构禁止"领域→领域"include ⇒ 改走 base 中立接缝 `sCF->GetRecoveryRewId(entry, rewid)`
//   (说明见 `CommonFunc.h` 上方 (9)), 且**由装载期改为运行时现查**。两条理由:
//     ① 装载期会引入"经济域必须先装载"的隐式顺序假设(同类脆弱性本轮已在 `AntiCheat::SetParams`
//        处修掉一次 —— 见 §4.2 "静默失效类");
//     ② 经济域的 `Recovery::Load()` 现已可被 `.reload config` 重跑, 现查能自动跟上。
//   未注册(经济域被 `-DDISABLED_AC_MODULES` 关掉)或该 entry 无回收配置 ⇒ 保持 0。
//
// ★ 已修复的旧核心缺陷 (x): 旧核心填的是 `iter->first`(物品 entry 自身, 自引用), 应为
//   `iter->second.rewid`(= `_物品_回收` 第 6 列"奖励模板 ID")。四条证据见
//   `mod-zh-economy/src/Recovery/Recovery.h` 的 [跨批发现] (2)。
void ItemMod::SendItemEntryData(Player* player, uint32 entry)
{
    // 现查"找回奖励模板 ID"(base 中立接缝)。返回值区分"该 entry 有回收配置"与"没有":
    // ⚠️ 不能拿 `rewid == 0` 当"没有" —— `rewid == 0` 是**合法配置值**(回收但不发奖励)。
    uint32 recoveryRewId = 0;
    bool const hasRecovery = sCF->GetRecoveryRewId(entry, recoveryRewId);

    auto iter = UIItemEntryMap.find(entry);

    if (iter == UIItemEntryMap.end())
    {
        // 旧核心 `ItemMod.cpp:2432-2451` 的 `else` 分支: 若该 entry **只在** `RecoveryMap` 里
        // (不在 UI 汇总表的任何其它数据源里), 旧核心会**插入**一条"其余字段全 0"的行再下发。
        // 新架构不再往共享表里插行(那是装载期动作, 且会让该表依赖经济域), 改为**在这里合成**同款
        // 模板 ⇒ 下发的包**逐位相同**; 且因为不落表, 重载经济域配置后无需重建本表。
        if (!hasRecovery)
            return;                       // 两个来源都没有 ⇒ 旧核心同样不发包

        UIItemEntryTemplate temp;         // 默认构造 = 全 0(NSDMI, 见 ItemMod.h)
        temp.recoveryRewId = recoveryRewId;
        SendItemEntryPacket(player, entry, temp);
        return;
    }

    // 命中路径: 表里存的 15 个"静态字段"直接用, 唯一需要现查的 `recoveryRewId` 在这里补上。
    // 拷一份再改, **不动**共享表(它被设计成装载后只读)。
    UIItemEntryTemplate data = iter->second;
    data.recoveryRewId = hasRecovery ? recoveryRewId : 0;

    SendItemEntryPacket(player, entry, data);
}

// ==================================================================================================
// UI 汇总表
//
// 旧实现: 对 9 个数据源逐个遍历, "命中则改字段 / 未命中则插入一条其余字段为 0 的条目"。
// 这里用一个 EnsureEntry 帮助函数表达同一语义(默认构造即全 0, 见 ItemMod.h 的 NSDMI 说明)。
//
// ★ 2026-09-20 更正(B2 遗留的不实注释): 原文写"旧核心该表**只写不读**(全工程无任何读取点),
//   属保留性死代码" —— **这是错的**。旧核心 `GCAddon.cpp:1027 SendItemEntryData()` 就在读它:
//     `:1029 auto iter = UIItemEntryMap.find(entry);` … `:1050 SendPacketTo(player, "GC_S_ITEMENTRY", …)`
//   完整链路: 客户端上行 `GC_C_ITEMENTRY <entry>`(`GCAddon.cpp:370`) → 服务端 `:372` 调
//   `SendItemEntryData` → 回下行 `GC_S_ITEMENTRY`(16 个 `^` 分隔字段, 含 `recoveryRewId`)。
//   ⇒ 本表**不是死代码**, 它是那套 addon 物品详情面板的数据源。
//   ⚠️ 现状: `GC_C_ITEMENTRY` / `GC_S_ITEMENTRY` 在 `modules/` 下**完全不存在**(逐仓 grep 确认)
//     ⇒ 新架构里这张表确实"只写不读", 但那是**下行包尚未迁移**的结果, 不是旧核心的语义。
//     已登记进 `mod-zh-framework/features.txt` 待办 ⑥ 的"未迁下行包清单"。
// ==================================================================================================
void ItemMod::InitUIItemEntryData()
{
    // ★ 调用方 = `OnLoadCustomDatabaseTable`(启动) + reload 分支(`OnAfterConfigLoad(true)`,
    //   批 5 纳入 —— 同线程: 唯一读者 `SendItemEntryData()` 的宿主 opcode 是 `PROCESS_THREADUNSAFE`)。
    //   它读 6 张双缓冲表 ⇒ 仍必须走访问器(见上方"配置表 —— RCU-lite 双缓冲")。
    ItemUseTable const& ItemUseVec = ItemUseTableRef();
    ItemEquipTable const& ItemEquipMap = ItemEquipTableRef();
    ItemBuyTable const& ItemBuyVec = ItemBuyTableRef();
    ItemSaleTable const& ItemSaleVec = ItemSaleTableRef();
    // 批 3 追加 2 张
    ItemExchangeTable const& ItemExchangeInfo = ItemExchangeTableRef();
    ItemUnbindCostTable const& ItemUnbindCostInfo = ItemUnbindCostTableRef();

    UIItemEntryMap.clear();

    auto ensure = [](uint32 entry) -> UIItemEntryTemplate&
    {
        return UIItemEntryMap[entry];
    };

    // des / heroText
    for (auto const& [entry, des] : ItemDesMap)
    {
        UIItemEntryTemplate& ui = ensure(entry);
        ui.des      = des.description;
        ui.heroText = des.heroText;
    }

    // daylimit
    for (auto const& [entry, limit] : DayLimitItemMap)
        ensure(entry).daylimit = limit;

    // maxGems
    for (GemCountLimitTemplate const& gem : GemCountLimitInfo)
        ensure(gem.entry).maxGems = gem.limitCount;

    // exchange
    for (ItemExchangeTemplate const& exchange : ItemExchangeInfo)
    {
        UIItemEntryTemplate& ui = ensure(exchange.item);
        if (exchange.flag == 0)
        {
            ui.exchange1      = exchange.exchangeditem;
            ui.exchangeReqId1 = exchange.reqId;
        }
        else
        {
            ui.exchange2      = exchange.exchangeditem;
            ui.exchangeReqId2 = exchange.reqId;
        }
    }

    // unbind
    for (ItemUnbindCostTemplate const& unbind : ItemUnbindCostInfo)
        ensure(unbind.entry).unbindReqId = unbind.reqId;

    // use
    for (ItemUseTemplate const& use : ItemUseVec)
        ensure(use.entry).useReqId = use.reqId;

    // equip
    for (auto const& [entry, reqId] : ItemEquipMap)
        ensure(entry).equipReqId = reqId;

    // buy
    for (ItemBuyTemplate const& buy : ItemBuyVec)
        ensure(buy.entry).buyReqId = buy.reqId;

    // sell
    for (ItemSaleTemplate const& sale : ItemSaleVec)
        ensure(sale.entry).sellRewId = sale.rewId;

    // recovery —— ⚠️ 2026-09-20: 这一段**已删除**。旧核心在这里遍历经济域的 `RecoveryMap` 填
    //             `recoveryRewId`(旧 `ItemMod.cpp:2427-2452`); 新架构禁止"领域→领域"include,
    //             改在 `SendItemEntryData()` 里**运行时现查** base 接缝
    //             `sCF->GetRecoveryRewId(entry, rewid)`。两条理由(顺序依赖 / 重载正确性)与旧核心
    //             那行的缺陷(`= iter->first` 自引用 ⇒ 应为 `iter->second.rewid`)见
    //             `mod-zh-economy/src/Recovery/Recovery.h` 的 [跨批发现] (1)(2)。
    //             ⇒ `UIItemEntryTemplate::recoveryRewId` 在**本表里恒为 0**, 由下发路径补上
    //               (这是本表**唯一**不在装载期落定的字段, 因为它是跨域数据)。

    // gs —— GS 模块(序位 15)已迁移, 直接用它的 GSVec
    for (GSTemplate const& gs : GSVec)
        if (gs.type == GS_TYPE_ITEM_EQUIP || gs.type == GS_TYPE_ITEM_HIDDEN)
            ensure(gs.id).gs = gs.gs;
}
