#ifndef MODZH_ITEMS_ITEMMOD_H__
#define MODZH_ITEMS_ITEMMOD_H__

#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "GS.h"     // HiddenItemTemplate (批 4: `HiddenItemInfo` 归本模块, 见下方说明)
#include "Item.h"

class Item;
class ItemTemplate;
class Player;

// ==================================================================================================
// 物品改造 (ItemMod) —— 序位 20
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/ItemMod/ (9 文件 / 5711 行)
//   ItemMod.h 479 · ItemMod.cpp 2486 · NoPatchItem.h 267 · NoPatchItem.cpp 1930
//   CreationEnchant.cpp 147 · WeaponPermEnchant.cpp 203 · NeckUp.cpp 57
//   ItemGUID.h 36 · ItemGUID.cpp 106
//
// --------------------------------------------------------------------------------------------------
// 一、迁移范围(本轮已落地, 见 ScriptLoader.cpp 的 AddSC_zh_items_itemmod)
//
//   [数据层]   Load() / LoadBuyEquipSaleUse() / InitUIItemEntryData()
//   [查询层]   购买/装备/售卖/使用/解绑/升级/强化/宝石上限/每日上限/额外描述/鉴定 的模板查询
//   [交互层]   全部 gossip 菜单与事务 (AddCastMenu / EnchantItem / ExchangeItem / RemoveGem / ...)
//   [附属]     WeaponPermEnchant · NeckUp · CreationEnchant(鉴定) · ItemGUID(GC 下发)
//
//   这部分的旧核心外部调用点全部由新核心钩子承载(零核心改动), 对照表见 .cpp 顶部注释与
//   MIGRATION_PROGRESS.md §5.5。
//
// --------------------------------------------------------------------------------------------------
// 二、**未迁移**的部分及原因(重要)
//
//   NoPatchItem (自定义装备/无补丁装备, 1930 行) + `_itemmod_hidden`(背包中获得属性) 未迁移。
//   原因: 它们不是"脚本", 而是**核心级功能**, 依赖三处旧核心对核心的侵入式改造:
//
//     1) 旧核心 `Item` 上新增了 11 个字段(旧 Item.h:205-219):
//          _Spell Spells[5] / _ItemStat Stats[] / _Damage Damages[] / std::string Name
//          uint64 LevelData / uint32 NpDelay / uint32 TempIndex / uint64 MapData
//          uint32 enchantMask / uint8 enchantType / bool UnBinded
//        新核心 `Item`(Item.h:219+) **完全没有**这些字段, 也没有任何"实例级属性数组"等价 API:
//        新核心的实例级差异只有 RandomPropertyId + SuffixFactor + 12 个附魔位。
//
//     2) 旧核心把 `Player::_ApplyItemMods` 整体分叉成 `_ApplyItemModsCustom` /
//        `_ApplyItemBonusesCustom` / `ApplyEnchantmentCustom`(旧 Player.cpp:29569+),
//        在其中读 `item->Stats[]`。新核心 `_ApplyItemMods` 是 private 且无钩子可插入
//        "背包内物品也提供属性"的逻辑(OnPlayerApplyItemModsBefore 只对**已装备**物品触发)。
//
//     3) 旧核心给 `item_instance` 表加了 6 个列(Name/LevelData/MapData/NpDelay/TempIndex/UnBinded),
//        给 `npc_vendor` 加了 3 个列(reqId/clientSlot/buyMaxCount)。
//
//   结论: 在"零核心改动"红线下 NoPatchItem 无法逐行迁移。它的**功能价值**(同一物品ID 生成
//   不同属性/附魔的实例)在新核心已有原生替代路径 —— 即 RandomPropertyId/SuffixFactor + 附魔位,
//   也正是本模块序位 19 RandomEnchant 所走的路。若确需恢复该玩法, 应作为**功能重设计**单独立项,
//   而不是迁移。详见 MIGRATION_PROGRESS.md §5.3。
//
//   同理 `_itemmod_hidden`(HiddenItemInfo / ApplyHiddenItem)只保留数据加载与接口, 其
//   属性施加依赖第 2) 点, 未实现(调用为空操作并在日志提示一次)。
//
// --------------------------------------------------------------------------------------------------
// 三、零核心改动的三处替代设计
//
//   1) 旧核心 Player 上的 4 个自定义字段改由本模块状态承载(见 ItemModState.h):
//        playerItem / flag_i / rowId / pageId  ->  ItemModPlayerState
//        PDayLimitItemMap / InitDayLimitItem() ->  ItemModPlayerState::dayLimitItems
//   2) 旧核心 Item 上的 `enchantMask` / `enchantType` **不再缓存**, 改为按需计算:
//        enchantMask 由 setEnchantMask/ComputeEnchantMask 现算(纯函数, 无副作用);
//        enchantType 作为参数在调用链中显式传递(不再写回物品)。
//   3) 旧核心 Item 上的 `UnBinded`(解绑标记, 需要持久化)改由本模块的**角色库表**承载:
//        `_物品_解绑记录` (guid, unbinded)  ->  ItemModState.h 的 GetItemUnbinded/SetItemUnbinded
//
// --------------------------------------------------------------------------------------------------
// 四、数据表 (世界库; 线上库已是中文名, 零迁移)
//
//   _物品_当购买时     旧 _itemmod_on_buy            物品ID, 需求模板ID
//   _物品_当装备时     旧 _itemmod_on_equip          物品ID, 需求模板ID
//   _物品_当售卖时     旧 _itemmod_on_sale           物品ID, 奖励模板ID, 获得奖励几率, GM命令组
//   _物品_当使用时     旧 _itemmod_on_use            物品ID, 需求模板ID, 奖励模板ID, 获得奖励几率,
//                                                    GM命令组, 触发技能ID1/2/3
//   _物品_额外描述     旧 _itemmod_description       物品ID, 额外描述, 英雄模式文本
//   _物品_几率宝石     旧 _itemmod_rate_stone        物品ID, 类型, 提高成功几率
//   _物品_解除绑定     旧 _itemmod_unbind            物品ID, 需求模板ID
//   _物品_移除宝石     旧 _itemmod_gem_remove        宝石物品ID, 需求模板ID, 成功几率
//   _物品_升级         旧 _itemmod_exchange_item     物品ID, 升级后物品ID, 需求模板ID, 成功几率,
//                                                    升级方式, 失败时奖励模板ID,
//                                                    失败时是否摧毁原物品, 升级后是否保留附魔效果
//   _物品_强化         旧 _itemmod_strengthen_item   附魔ID, 上级附魔ID, 需求模板ID,
//                                                    移除时附魔奖励模板ID, 菜单文本, 成功几率,
//                                                    物品类型掩码, 分组掩码, 职业掩码
//   _物品_宝石上限     旧 _itemmod_gem_limit         宝石物品ID, 数量上限
//   _物品_刷新附魔     旧 _itemmod_refresh           物品ID, 附魔组模板ID, 需求模板ID, 附魔位置,
//                                                    菜单文本, 是否需要当前位置有附魔
//   _物品_自带附魔     旧 _itemmod_creation_enchant  物品ID, 附魔组模板ID, 附魔位置, 自带附魔几率
//   _模板_附魔组       旧 _itemmod_enchant_groups    附魔组模板ID, 附魔ID, 抽取几率
//   _物品_背包中获得属性 旧 _itemmod_hidden          物品ID          (见上文"二", 仅数据层)
//   _物品_徽章掉落方式 旧 _itemmod_currency_like     物品ID
//   _物品_每日上限     旧 _itemmod_day_limit         物品ID, 每日上限
//   _物品_商人购买     旧 npc_vendor 的 3 个自定义列  物品ID, 商人ID, 客户端位, 需求模板ID, 购买上限
//
//   `_物品_商人购买` 是**替代设计**: 旧核心把 reqId/clientSlot/buyMaxCount 三列加在核心表
//   npc_vendor 上, 新核心的 npc_vendor 没有这三列(data/sql/base/db_world/npc_vendor.sql)。
//   为不触碰核心表, 改为本模块自管的独立表, 并由 sql/base 的迁移块从 npc_vendor 拷贝存量数据
//   (仅当旧列存在时执行)。
// ==================================================================================================

// ---- 常量: 数值与旧核心 ItemMod.h 完全一致, 不可改动 ----
#define TRANS_FLAG_ENCHANT_ID   6000000

// 强化位数量
#define COUNT_SUIT              2
#define COUNT_ORNAMENT          2
#define COUNT_2H_WEAPON         3
#define COUNT_1H_WEAPON         3
#define COUNT_OFFHAND           3
#define COUNT_RANGED            3
#define COUNT_SHIRT             2
#define COUNT_TABARD            2
#define COUNT_SIGIL             10

// 强化时是否保留附魔效果
#define KEEP_ENCHANT_SUIT       true
#define KEEP_ENCHANT_ORNAMENT   true
#define KEEP_ENCHANT_2H_WEAPON  true
#define KEEP_ENCHANT_1H_WEAPON  true
#define KEEP_ENCHANT_OFFHAND    true
#define KEEP_ENCHANT_RANGED     true
#define KEEP_ENCHANT_SHIRT      true
#define KEEP_ENCHANT_TABARD     true

// 附魔等操作成功时施加的视觉特效技能ID
#define VISUAL_SPELL_ID                 61456

// 查看武器永久附魔时的等待秒数
#define LOOKUP_WEAPON_PERM_SECONDS      8

// 每页显示的附魔条数
#define MAX_ROWS_COUNT                  25

// 符印自带附魔
#define SIGIL_OWN_ENCHANT               true
#define SIGIL_OWN_ENCHANT_ID_START      220000
#define SIGIL_OWN_ENCHANT_TITLE_0       220000
#define SIGIL_OWN_ENCHANT_TITLE_1       220006

// 鉴定/星象的 reqId
#define ITEM_IDENTIFY_REQID             2000
#define ITEM_ASTROLOGY_REQID            2001

// 默认移除附魔的金币消耗
#define DEFAULT_REMOVE_ENCHANT_GOLDS    0

#define MENU_ID 7890
#define ACTION_MAINMENU_BACK                        1001
#define ACTION_ITEM_ENCHANT_CURR_MENU_SHOW          1002
#define ACTION_WEAPON_PERMENCHANT_CURR_MENU_SHOW    1003
#define ACTION_ITEM_ENCHANT_NEXT_MENU_SHOW          1004
#define ACTION_WEAPON_PERMENCHANT_NEXT_MENU_SHOW    1005
#define ACTION_SIGIL_ENCHANT_NEXT_MENU_SHOW         1006
#define ACTION_ITEM_ENCHANT                         1007
#define ACTION_ITEM_REMOVE_ENCHANT                  1008
#define ACTION_REMOVE_ENCHANT_UNDEFINE              1009
#define ACTION_ITEM_EXCHANGE                        1010
#define ACTION_GEM_MENU_SHOW                        1011
#define ACTION_ITEM_REMOVEBIND                      1012
#define ACTION_ITEM_REMOVEGEM                       1013
#define ACTION_ITEM_IDENTIFY                        1014
#define ACTION_ITEM_NO_PATCH_COMPOUND               1015
#define ACTION_PREV_PAGE                            1016
#define ACTION_WEAPON_LOOKUPANDBUY_SHOW             1017
#define ACTION_WEAPONPERM_LOOKUP                    1028
#define ACTION_WEAPONPERM_BUY                       1029
#define ACTION_TRANS                                1030

const std::string ENCHANT_ACTION_STRING = "镶嵌";
const std::string ENCHANT_NAME_STRING   = "附魔";

// ==================================================================================================
// 倍率来源的依赖注入 (替代旧核心直接调用 sVIP->GetRate / sHR->GetRate)
//
// 旧核心在 EnchantItem / ExchangeItem / RemoveGem 里直接向 VIP 与军衔模块取"成功率加成"。
// 这两个模块属于后续批次(mod-zh-chars), 本轮尚未迁移, 因此改为注入式:
//   - 未注册时一律返回 0, 等价于"没有加成", 主流程不受影响;
//   - mod-zh-chars 落地后在它的加载钩子里调用 ItemMod::RegisterRateProvider 注入即可。
//
// ★ 2026-09-18(序位 39 HonorRank 落地时改): 注入口由"**单个**提供者"改为"**多播**"
//   —— 原来一个 `std::function` 要同时填 vipRate 与 hrRate 两个出参, 而 VIP(序位 41)与
//   军衔(序位 39)是**两个模块、分两批**落地, 后注册的那个必然把前一个整体覆盖掉。
//   改成 `std::vector` 后两个域各注册一次、互不干扰。
//   ⚠️ 约定: 提供者只能用 `+=` 累加**自己那一半**, 不要给另一半赋值
//      (GetInjectRate 已把两个出参清零, 直接赋值会清掉别人先加进来的值)。
//
// 枚举取值与旧核心 VIPRateTypes / HRRateTypes 完全同序, 便于后续直接对接。
// ==================================================================================================
enum ItemModRateType
{
    ITEMMOD_RATE_NONE = 0,
    ITEMMOD_RATE_LOOT,
    ITEMMOD_RATE_ITEM_EXCHANGE_0,
    ITEMMOD_RATE_ITEM_EXCHANGE_1,
    ITEMMOD_RATE_ITEM_STRENGTHEN,
    ITEMMOD_RATE_SIGIL,
    ITEMMOD_RATE_GEM_REMOVE
};

// 返回值约定: (vipRate, hrRate) 分别对应旧核心 sVIP->GetRate / sHR->GetRate
using ItemModRateProvider = std::function<void(Player*, uint32 rateType, uint32& vipRate, uint32& hrRate)>;

// ==================================================================================================
// 数据模板 (字段顺序与旧核心 ItemMod.h 一一对应)
// ==================================================================================================

// 客户端 UI 汇总表(InitUIItemEntryData 组装, 供 GC 插件一次性拉取)
//
// 注: 旧核心该结构体没有默认初始化, InitUIItemEntryData 靠逐字段显式赋 0 来保证"新增条目
//     其余字段为 0"。这里补上 NSDMI 使默认构造即全 0, 语义完全一致且不依赖调用方记得清零。
struct UIItemEntryTemplate
{
    std::string des;
    std::string heroText;
    uint32 daylimit{ 0 };
    uint32 maxGems{ 0 };
    uint32 exchange1{ 0 };
    uint32 exchangeReqId1{ 0 };
    uint32 exchange2{ 0 };
    uint32 exchangeReqId2{ 0 };
    uint32 unbindReqId{ 0 };
    uint32 useReqId{ 0 };
    uint32 equipReqId{ 0 };
    uint32 buyReqId{ 0 };
    uint32 sellRewId{ 0 };
    // ⚠️ 本表里**恒为 0** —— 它是这 16 个字段里**唯一跨域**的一个, 由 `SendItemEntryData()` 在
    //    下发时现查 base 接缝 `sCF->GetRecoveryRewId(...)` 补上(见上方"找回(Recovery)的跨域数据")。
    uint32 recoveryRewId{ 0 };
    uint32 gs{ 0 };
};

// ⚠️ 维持裸全局(**不转双缓冲**): 写者 `InitUIItemEntryData()` 与唯一读者 `SendItemEntryData()`
//    同在世界线程(后者的宿主 opcode `CMSG_MESSAGECHAT` 是 `PROCESS_THREADUNSAFE`)⇒ 批 5 让它在
//    `.reload config` 时就地重建即安全。★ 新增地图线程读者时必须改双缓冲。
extern std::unordered_map<uint32 /*entry*/, UIItemEntryTemplate> UIItemEntryMap;

struct ItemBuyTemplate
{
    uint32 entry;
    uint32 reqId;
};
// ★ 2026-09-28: `ItemBuyVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间
//   (读者全在 `ItemMod.cpp` 内 ⇒ 无跨文件访问器)。查询口 = `ItemMod::GetBuyReqId` / `GetBuyDes`。

// 旧核心来自 npc_vendor 的 3 个自定义列; 现改为自管表 `_物品_商人购买`
struct ItemVendorBuyTemplate
{
    uint32 item;
    uint32 reqId;
    uint32 vendor;
    uint8  clientSlot;
    uint32 buyMaxCount;
};
// ★ 2026-09-28: `ItemVendorBuyVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间
//   (读者全在 `ItemMod.cpp` 内 ⇒ 无跨文件访问器)。查询口 = `ItemMod::GetBuyReqId` / `GetBuyMaxCount`。

// ★ 2026-09-28: `ItemEquipMap` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间
//   (读者全在 `ItemMod.cpp` 内 ⇒ 无跨文件访问器)。查询口 = `ItemMod::GetEquipInfo`。

struct ItemSaleTemplate
{
    uint32      entry;
    uint32      rewId;
    uint32      rewChance;
    std::string command;
};
// ★ 2026-09-28: `ItemSaleVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间
//   (读者全在 `ItemMod.cpp` 内 ⇒ 无跨文件访问器)。查询口 = `ItemMod::GetSaleInfo`
//   (经济域经 base 中立接缝 `sCF->GetItemSaleInfo` 调用, 不直接取表)。

struct ItemUseTemplate
{
    uint32      entry;
    uint32      reqId;
    uint32      rewId;
    uint32      rewChance;
    std::string command;
    uint32      spellId1;
    uint32      spellId2;
    uint32      spellId3;
};
// ★ 2026-09-28: `ItemUseVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间
//   (读者全在 `ItemMod.cpp` 内 ⇒ 无跨文件访问器)。查询口 = `ItemMod::GetUseInfo` / `GetUseDes`。

struct ItemDesTemplate
{
    std::string description;
    std::string heroText;
};
extern std::unordered_map<uint32, ItemDesTemplate> ItemDesMap;

// 隐藏物品(背包中获得属性)。见顶部"二": 仅保留数据层, 属性施加未迁移。
//
// ★ 2026-09-28(批 4): `HiddenItemInfo` 已改为 RCU-lite 双缓冲, 且**归属改为本模块(ItemMod)** ——
//   归属判据是"**按写点不按声明点**": `HiddenItemTemplate`(struct) 仍由 GS.h 定义(GS 计算背包评分
//   需要它), 但**装载方是 `ItemMod::Load()`** ⇒ 双缓冲的 atomic/墓地必须与写者同 TU, 故定义落在
//   `ItemMod.cpp` 的匿名命名空间。读者跨文件(`GS.cpp` 的 `GS::UpdateGS` + 本模块 `ApplyHiddenItem`)
//   ⇒ 走公开访问器 `ItemMod::GetHiddenItemTable()`。
//   ⚠️ 因此本头需要 `#include "GS.h"`(取 `HiddenItemTemplate` 的完整类型)。

// 物品改造(缩放)模板
struct ItemModTemplate
{
    uint32 entry;
    uint32 src_entry;
    float  stat_muilt;
    float  mindmg_muilt;
    float  maxdmg_muilt;
};
extern std::vector<ItemModTemplate> ItemModVec;

// 解绑消耗
struct ItemUnbindCostTemplate
{
    uint32 entry;
    uint32 reqId;
};
// ★ 2026-09-28(批 3): `ItemUnbindCostInfo` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 匿名命名空间。
//   读者跨文件(`ItemModMenu.cpp` 的 AddItemRemovBindMenu / RemoveBind) ⇒ 走 `ItemMod::GetItemUnbindCostTable()`。
//   (本文件内的 `GetUnbindDes` 是**死代码**, 零调用者 —— 读者判据不靠它。)

// 去除宝石
struct RemoveGemTemplate
{
    uint32 entry;
    uint32 reqId;
    uint32 chance;
};
// ⚠️ 2026-09-28(批 3): `RemoveGemInfo` **维持不转**(保留裸全局) —— 逐个调用点核实后确认:
//   它的读者只有 `ItemModMenu.cpp` 的 `AddGemList` / `RemoveGem` 两个, 而二者**只能**由
//   `OnPlayerGossipSelect`(ItemModHooks.cpp:481/484)到达 ⇒ `CMSG_GOSSIP_SELECT_OPTION` 是
//   **`PROCESS_THREADUNSAFE`(只世界线程)**, 与 `.reload config` 驱动 `Load()` 的线程**相同** ⇒
//   就地 clear + 重填即安全, 无需双缓冲。(★ 注意: `AddCastMenu` 调的是 `AddRemoveGemMenu`,
//   而后者只查 `GetGemName`, **不读**本表 ⇒ 本表**不在**地图线程可达集里。)
//   ⚠️ 前提: 一旦新增**地图线程**读者(如挂到物品创建/装备钩子上), **必须**改为双缓冲。
extern std::vector<RemoveGemTemplate> RemoveGemInfo;

// 装备升级 / 强化
struct ItemExchangeTemplate
{
    uint32 item;
    uint32 exchangeditem;
    uint32 reqId;
    uint32 chance;
    uint32 flag;            // 0 升级 / 1 强化
    uint32 rewIdOnFail;
    bool   destroyOnFail;
    bool   keepEnchant;
};
// ★ 2026-09-28(批 3): `ItemExchangeInfo` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 匿名命名空间。
//   读者跨文件(`ItemModMenu.cpp` 的 AddItemExchangeMenu / ExchangeItem) ⇒ 走 `ItemMod::GetItemExchangeTable()`。
//   (本文件内的 `GetExDes` 是**死代码**, 零调用者。) 地图线程可达: AddItemExchangeMenu ← AddCastMenu
//   ← `spell_item_mod::HandleAfterCast`。

struct ItemUpgradeTemplate
{
    uint32      enchantId;
    uint32      prevEnchantId;
    uint32      enchantReqId;
    uint32      removeEnchantRewId;
    std::string description;
    uint32      chance;

    uint32      itemMask;
    uint32      enchantMask;
    uint32      classMask;
};
// ★ 2026-09-28(批 3): `UpgradeVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 匿名命名空间。
//   读者跨文件(`ItemModMenu.cpp` 的 SetFilterVec / EnchantItem / RemoveItemEnchant + `ItemModHooks.cpp`
//   的装载日志) ⇒ 走 `ItemMod::GetUpgradeTable()`。地图线程可达: IsUpgradeSetted ← AddItemEnchantMenu
//   ← AddCastMenu ← `spell_item_mod::HandleAfterCast`。

struct FilterTemplate
{
    uint32      enchantId;
    uint32      prevEnchantId;
    uint32      enchantReqId;
    uint32      removeEnchantRewId;
    std::string description;
    uint32      chance;

    uint32      itemMask;
    uint32      enchantMask;
    uint32      classMask;
};
extern std::vector<FilterTemplate> FilterVec;

// 宝石数量上限
struct GemCountLimitTemplate
{
    uint32 entry;
    uint32 limitCount;
};
extern std::vector<GemCountLimitTemplate> GemCountLimitInfo;

extern std::unordered_map<uint32 /*entry*/, uint32 /*count*/> GetmCountLimitMap;

// 鉴定 / 刷新附魔
struct IdentifyTemplate
{
    uint32      entry;
    uint32      groupId;
    uint32      reqId;
    uint32      slot;
    std::string gossipText;
    bool        slotHasEnchant;
};
// ★ 2026-09-28(批 3): `IdentifyVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 匿名命名空间。
//   读者跨文件(`ItemModMisc.cpp` 的 GetIdentifyGroupId / GetIdentifyEnchantId) ⇒ 走
//   `ItemMod::GetIdentifyTable()`。地图线程可达: GetIdentifyGroupId ← AddIdentifyMenu ← AddCastMenu
//   ← `spell_item_mod::HandleAfterCast`。

// 自带附魔 (序位 19 RandomEnchant 依赖, 签名与语义**不可更改**)
struct CreateEnchantTemplate
{
    uint32 entry;       // 物品ID
    uint32 groupId;     // 附魔组模板ID
    uint8  slot;        // 附魔位置
    float  chance;      // 自带附魔几率
};
// ★ 2026-09-28: `CreateEnchantVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间。
//   读者跨文件(`ItemModMisc.cpp` 的 GenerateEnchantId + `RandomEnchant.cpp` 的 spell_refresh_create_enchant)
//   ⇒ 走公开访问器 `ItemMod::GetCreateEnchantTable()`。

// 附魔组 (序位 19 RandomEnchant 依赖, 签名与语义**不可更改**)
struct EnchantGroupTemplate
{
    uint32 groupId;     // 附魔组模板ID
    uint32 enchantId;   // 附魔ID
    float  chance;      // 抽取几率(权重)
};
// ★ 2026-09-28: `EnchantGroupVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间。
//   读者跨文件(`ItemModMisc.cpp` 的 GenerateEnchantId / GetIdentifyGroupId / GetIdentifyEnchantId)
//   ⇒ 走公开访问器 `ItemMod::GetEnchantGroupTable()`。
extern std::list<uint32> GCAddonEnchantGroupVec;   // ⚠️ 维持不转: 全仓**零读者**(只写不读) ⇒ 不涉数据竞争

// 分类发放物品
struct ItemAddTemplate
{
    uint32 categoryId;
    uint32 entry;
    uint32 count;
};
extern std::vector<ItemAddTemplate> ItemAddVec;

enum ITEM_ENCHANT_TYPES
{
    ITEM_ENCHANT_UPGRADE,
    ITEM_ENCHANT_WEAPON_PERM,
    ITEM_ENCHANT_SIGIL,
};

enum ITEM_MASK
{
    ITEM_MASK_NONE          = 0,
    ITEM_MASK_SUIT          = 1,
    ITEM_MASK_ORNAMENT      = 2,
    ITEM_MASK_2H_WEAPON     = 4,
    ITEM_MASK_1H_WEAPON     = 8,
    ITEM_MASK_OFFHAND       = 16,
    ITEM_MASK_RANGED        = 32,
    ITEM_MASK_SHIRT         = 64,
    ITEM_MASK_TABARD        = 128,
    ITEM_MASK_WEAPON_PERM   = 256,
    ITEM_MASK_SIGIL         = 512,
};

enum RateStoneTypes
{
    RATE_ITEM_EXCHANGE_0 = 1,
    RATE_ITEM_EXCHANGE_1,
    RATE_ITEM_STRENGTHEN,
    RATE_SIGIL,
    RATE_GEM_REMOVE,
};

struct RateStoneTemplate
{
    uint32         entry;
    RateStoneTypes type;
    uint32         rate;
};

extern std::vector<RateStoneTemplate> RateStoneVec;

// ★ 2026-09-28: `CurrencyLikeItemVec` 已改为 RCU-lite 双缓冲 —— 定义移入 `ItemMod.cpp` 的匿名命名空间
//   (读者全在 `ItemMod.cpp` 内 ⇒ 无跨文件访问器)。查询口 = `ItemMod::IsCurrencyLike`。

// 世界库 `_物品_每日上限`: 物品ID -> 每日上限
extern std::unordered_map<uint32, uint32> DayLimitItemMap;

// ==================================================================================================
class ItemMod
{
public:
    static ItemMod* instance()
    {
        static ItemMod instance;
        return &instance;
    }

    // ---- 数据加载 ----
    void Load();
    void LoadBuyEquipSaleUse();
    void InitUIItemEntryData();

    // ---- 倍率注入 (见顶部说明) ----
    void RegisterRateProvider(ItemModRateProvider fn);

    // ---- 跨文件读者访问口 (RCU-lite 双缓冲, 定义见 ItemMod.cpp) ----
    // ⚠️ 匿名命名空间跨不了文件 ⇒ 同模块另一 .cpp / 跨模块读者必须走这里。
    //   ★ 内联声明 + .cpp 里转发到 `XxxTableRef()` ⇒ 只重编引用本头的 .cpp(ItemModMisc/RandomEnchant),
    //     不必重编 ItemMod 全部 6 个 .cpp。
    //   ★ 每个调用点**只取一次引用**(局部名遮蔽), 保证 `find` 的 begin/end 来自同一张表。
    static std::vector<CreateEnchantTemplate> const& GetCreateEnchantTable();
    static std::vector<EnchantGroupTemplate> const& GetEnchantGroupTable();
    // 批 3(菜单 5 张里转双缓冲的 4 张; `RemoveGemInfo` 因"读者全在 gossip 路径"维持不转)
    static std::vector<ItemUpgradeTemplate>    const& GetUpgradeTable();
    static std::vector<ItemExchangeTemplate>   const& GetItemExchangeTable();
    static std::vector<ItemUnbindCostTemplate> const& GetItemUnbindCostTable();
    static std::vector<IdentifyTemplate>       const& GetIdentifyTable();
    // 批 4: 表定义在 GS.h、装载在 ItemMod ⇒ 归属按"写点"归本模块(读者含 GS.cpp)。
    static std::vector<HiddenItemTemplate>     const& GetHiddenItemTable();

    // ---- 找回(Recovery)的跨域数据 ----
    // ⚠️ 2026-09-20: 这里原有 `RegisterRecoveryEntries(std::vector<uint32> const&)` —— B2 预留的
    //    "由经济域把 `RecoveryMap` 的条目推过来"注入口。它**从未有过调用方**, 且已被 base 的
    //    中立接缝取代(见 `CommonFunc.h` 上方 (9)): 经济域的 `Recovery` 注册
    //    `sCF->RegisterRecoveryRewIdProvider(...)`, 本模块在 `SendItemEntryData()` 里
    //    **运行时现查** `sCF->GetRecoveryRewId(entry, rewid)`。
    //    为什么不用 push(那个注入口的形态): ① 它要求经济域先于本模块装载(隐式顺序假设);
    //    ② 它的签名只带 entry、带不了 `rewid` 值; ③ 经济域 `Load()` 可被 `.reload config` 重跑,
    //    现查能自动跟上而装载期快照会留陈旧值。逐条论证见 `mod-zh-economy/src/Recovery/Recovery.h`
    //    的 [跨批发现] (1)。
    //    ⇒ 同时删除了成员 `m_recoveryEntries` 与 `InitUIItemEntryData()` 里的消费循环;
    //      `UIItemEntryTemplate::recoveryRewId` 在**本表里恒为 0**, 由下发路径补上。

    // ---- 文本描述 ----
    std::string GetExDes(uint32 entry, uint32 flag = 0);
    std::string GetUnbindDes(uint32 entry);
    std::string GetMaxGemDes(uint32 entry);
    std::string GetUseDes(uint32 entry);
    std::string GetEquipDes(uint32 entry);
    std::string GetBuyDes(uint32 entry);
    void        GetDes(uint32 entry, std::string& description, std::string& heroText);
    std::string GetDayLimitDes(Player* player, uint32 entry);

    // ---- 模板查询 ----
    uint32 GetBuyReqId(uint32 entry, uint32 vendor, uint8 slot);
    uint32 GetBuyMaxCount(uint32 entry, uint32 vendor, uint8 slot);
    uint32 GetEquipInfo(uint32 entry);
    void   GetSaleInfo(uint32 entry, uint32& rewId, uint32& rewChance, std::string& command);
    void   GetUseInfo(uint32 entry, uint32& reqId, uint32& rewId, uint32& rewChance, std::string& command,
                      uint32& spellId1, uint32& spellId2, uint32& spellId3);

    // ---- gossip sender 编解码 (高 8 位=槽位, 低 24 位=附魔ID/宝石ID) ----
    uint8  getSlot(uint32 sender);
    uint32 getEnchant(uint32 sender);
    uint32 getGemId(uint32 sender);
    uint32 senderValue(uint8 slot, uint32 id);

    // ---- 附魔/宝石描述 ----
    std::string GetEnchantDescription(Item* item, uint32 enchantId);
    std::string GetItemEnchantDescription(Player* player, uint32 enchantId);
    std::string GetGemName(Item* item, uint8 slot);
    uint32      getGemId(Item* item, uint8 slot);
    std::string GetUIEnchantDescription(Item* item, EnchantmentSlot slot);

    // ---- 掩码判定 ----
    uint32 GetItemMask(uint32 entry);
    uint32 GetEnchantStartSlot(uint32 itemMask);
    bool   CanApply(uint32 mask, Item* item, ITEM_ENCHANT_TYPES type = ITEM_ENCHANT_UPGRADE);
    bool   CheckClass(Player* player, uint32 classMask);
    bool   hasEnchantByMask(Item* item, uint32 enchantId);
    uint32 ComputeEnchantMask(Item* item);
    bool   IsUpgradeSetted(Player* player, Item* item, ITEM_ENCHANT_TYPES type = ITEM_ENCHANT_UPGRADE);

    // ---- gossip 菜单 ----
    void AddCastMenu(Player* player, Item* item);
    bool AddItemEnchantMenu(Player* player, Item* item);
    void AddItemCurrEnchantList(Player* player, Item* item, ITEM_ENCHANT_TYPES type = ITEM_ENCHANT_UPGRADE);
    void AddItemNextEnchantList(Player* player, Item* item, uint32 sender,
                                ITEM_ENCHANT_TYPES type = ITEM_ENCHANT_UPGRADE);
    void SetFilterVec(Player* player, Item* item, ITEM_ENCHANT_TYPES type, uint32 currEnchantId);
    bool AddItemExchangeMenu(Player* player, Item* item, uint32 update = 0);
    bool AddItemRemovBindMenu(Player* player, Item* item);
    bool AddRemoveGemMenu(Player* player, Item* item);
    void AddGemList(Player* player, Item* item);
    bool AddIdentifyMenu(Player* player, Item* item);

    // ---- 事务 ----
    void   EnchantItem(Player* player, Item* item, uint8 slot, uint32 enchantId);
    void   RemoveItemEnchant(Player* player, Item* item, uint8 slot, uint32 enchantId);
    void   RemoveUndefinEnchant(Player* player, Item* item, uint8 slot, uint32 enchantId);
    void   RemoveGem(Player* player, Item* item, uint32 sender);
    void   RemoveBind(Player* player, Item* item);
    void   ExchangeItem(Player* player, Item* item, uint32 update = 0 /*0 升级 1强化*/);
    void   RefreshItem(Player* player, Item* item, EnchantmentSlot slot);
    Item*  AddItem(Player* player, uint32 itemId, uint32 count);

    // ---- 鉴定 ----
    uint32 GetIdentifyGroupId(uint32 entry, EnchantmentSlot slot);
    uint32 GetIdentifyEnchantId(uint32 entry, EnchantmentSlot slot);
    void   GetIdentifyInfo(uint32 entry, EnchantmentSlot slot, uint32& reqId,
                           std::string& gossipText, bool& slotHasEnchant);

    // ---- 几率宝石 ----
    uint32 GetRate(Player* player, RateStoneTypes type);
    uint32 GetRateAndDes(Player* player, RateStoneTypes type);

    // ---- 武器永久附魔 ----
    void AddWeaponPermList(Player* player, Item* item);
    void LookupOrBuyWeaponPermEnchant(Player* player, Item* item, uint32 sender);
    void LookupWeaponPermEnchant(Player* player, Item* item, uint32 enchantId);
    void BuyWeaponPermEnchant(Player* player, Item* item, uint32 enchantId);
    void RecoverWeaponPermEnchant(Player* player);

    // ---- 自带附魔 (序位 19 依赖, 语义不可更改) ----
    uint32 GenerateEnchantId(uint32 entry, uint8 slot);

    // ---- 项链成长 ----
    void NeckUp(Player* player, bool isPVP);

    // ---- 幻化标记 ----
    bool HasTransFlag(Item* item);

    // ---- 隐藏物品(背包中获得属性) —— 见顶部"二", 属性施加未迁移 ----
    void ApplyHiddenItem(Player* player, Item* item, bool apply);

    // ---- 徽章类物品 ----
    bool IsCurrencyLike(uint32 itemid);

    // ---- 每日上限 ----
    void ResetDayLimitItem();
    // 由 OnPlayerLogin 调用, 从 `_物品_每日上限记录`(角色库) 载入
    void LoadDayLimitItem(Player* player);
    uint32 GetDayLimitItemCount(Player* player, uint32 entry);
    void AddDayLimitItemCount(Player* player, uint32 entry, uint32 count);
    // GC 下发 `GC_S_DAYLIMIT "<物品ID> <今日已获得>"`(客户端 GhostPanel 的「每日上限 x/y」分子)。
    //   全量: 登录补发 / 客户端 GC_C_RELOAD(经 GCAddon::RegisterDataSender("DAYLIMIT"))。
    //   单条: 计数变化后立即推一次, 玩家不用重载界面就能看到 1/5、2/5 …
    void SendDayLimitData(Player* player);
    void SendDayLimitItemUpdate(Player* player, uint32 entry, uint32 count);

    // ---- 分类发放 ----
    void AddCategoryItem(Player* player, Player* target, uint32 categoryId);

    // ---- 宝石限制 ----
    bool  IsGemLimited(Player* player);
    int32 GetGemCount(Item* pItem, uint32 gemEntry);
    bool  IsGemLimited(Player* player, Item* pItem1, Item* pItem2);

    // ---- GC 插件下发 ----
    void SendData(Player* player);
    void SendAllData(Player* player);

    // ---- GC 上行: 物品详情 ----
    // 旧 `GCAddon.cpp:1027 GCAddon::SendItemEntryData(Player*, uint32)`, 逐字等价。
    // 客户端上行 `GC_C_ITEMENTRY <entry>`(旧 `:370-373`) ⇒ 回发 `GC_S_ITEMENTRY`。
    // ⚠️ 旧核心该函数住在 GCAddon 里, 读的却是**本模块**的 `UIItemEntryMap` —— 迁移后数据在
    //    `mod-zh-items`, 故函数随之迁到数据持有者这边(否则 GCAddon 要 include ItemMod.h =
    //    新的"领域→领域"include)。上行 handler 的注册点见 `ItemModHooks.cpp`。
    void SendItemEntryData(Player* player, uint32 entry);

private:
    ItemMod() = default;
    ~ItemMod() = default;
    ItemMod(ItemMod const&) = delete;
    ItemMod& operator=(ItemMod const&) = delete;

    // 未注册任何提供者时返回 (0, 0); 多个提供者**逐个累加**(见本文件顶部"倍率来源的依赖注入")
    void GetInjectRate(Player* player, ItemModRateType type, uint32& vipRate, uint32& hrRate) const;

    std::vector<ItemModRateProvider> m_rateProviders;
};

#define sItemMod ItemMod::instance()

#endif // MODZH_ITEMS_ITEMMOD_H__
