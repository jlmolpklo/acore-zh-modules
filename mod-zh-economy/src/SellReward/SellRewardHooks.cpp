// ==================================================================================================
// mod-zh-economy / B6 · 序位 48 SellReward(出售奖励) —— 脚本层
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/SellReward/SellReward.{h,cpp}
//             (16 + 70 = 86 行, 实测活行 **70**: .h 15 + .cpp 55)
// 旧核心注册: 旧 `ScriptLoader.cpp` 里 `AddSC_SellReward()`(函数体为空 —— 该功能**没有**自己的
//             脚本类, 它完全靠核心 `ItemHandler.cpp` 的两处直调驱动)。
//
// ⚠️ 本序位**没有**独立文件对(`SellReward.h/.cpp`)可搬 —— 旧核心那 70 活行里:
//      * `Load()`        : 旧 `.h` 声明了, 但**全工程无定义、无调用**(死声明);
//      * `CanRefund()`   : 旧核心靠核心 `ItemHandler.cpp:863` 直调; 新核心**买回侧无钩子**
//                          ⇒ 在**本文件内**重写为"进槽后摘槽", 见下 [已实现 1];
//      * `GetSellDes()`  : 见下 [死代码 1];
//      * `Reward()`      : 唯一活着的一支 ⇒ 本文件就是它的新家。
//    ⇒ 不为了"凑三件套"造一个只含几个函数的空头文件(与 47b-3 GurubashiChest 的处理一致)。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新落点                                | 级别
//   --------------------------------------------------|---------------------------------------|-----
//   `ItemHandler.cpp:822 sSellReward->Reward(...)`    | PlayerScript::OnPlayerCanSellItem     | (B)
//     (在 `ModifyMoney(money)` **之后**)              |   (`PLAYERHOOK_CAN_SELL_ITEM`)        |
//   `ItemHandler.cpp:863 sSellReward->CanRefund(...)` | PlayerScript::OnPlayerUpdate          | (B')
//     (在 `HandleBuybackItem` 开头)                   |   (`PLAYERHOOK_ON_UPDATE`)            |
//
//   (B)  = 语义近似, 但**调用时机前移**(见 [已知差异 1]/[已知差异 2]);
//   (B') = 买回侧**没有钩子** ⇒ 改在"物品进槽之后"把它摘掉。判据(物品 entry)逐字沿用旧核心,
//          但**玩家可见的机制**不同(见 [已实现 1] / [已知差异 3])。
//
// [已实现 1] `CanRefund` —— 买回(退还)拦截(旧核心位置: `HandleBuybackItem` 开头)
// --------------------------------------------------------------------------------------------------
//   旧核心语义: 在 `WorldSession::HandleBuybackItem` 的**最开头**调
//   `sSellReward->CanRefund(_player, pItem)`, 命中时**拒绝买回**并提示
//   "可获得随机售卖奖励的物品不能退还！"。判据是**物品 entry**:
//       for (uint32 i = 0; i < ItemSaleVec.size(); i++)
//           if (ItemSaleVec[i].entry == pItem->GetEntry()) return false;
//   ⇒ "凡在 `_物品_当售卖时` 表里登记过的 entry, 一律不许买回"(与数量无关、与物品实例无关)。
//
//   ⚠️ **新核心 `HandleBuybackItem`(`ItemHandler.cpp:748`) 不经过任何脚本钩子**:
//      `PlayerScript` 钩子全集里没有买回/退还钩子(2026-09-20 逐条核对 `ScriptDefines/PlayerScript.h`),
//      `grep -E "BuyBack|Buyback|BUYBACK" src/server/game/Scripting` ⇒ **无匹配**
//      ⇒ 零核心改动下**无法在"买回那一刻"拦截**。
//
//   ✅ 等价表达(本实现): **在物品进入买回槽之后, 把命中 entry 的槽摘掉**。
//      为什么不能挂在卖出钩子里做: `CAN_SELL_ITEM` 在 `ItemHandler.cpp:604` 触发, 而物品进槽在
//      `:723`(部分卖出走 `CloneItem`) / `:732`(整叠) —— 钩子点**在进槽之前**, 且其后还有 7 个
//      `return` 分支(金币上限 / 耐久度表缺失 / `CloneItem` 失败…), 这笔卖出**可能根本不成立**
//      ⇒ 钩子里既拿不到 slot, 也不知道该不该动槽位。
//      ⇒ 挂 `PLAYERHOOK_ON_UPDATE`(下一 tick), 扫一遍买回槽:
//          `Player::GetItemFromBuyBackSlot(slot)` → entry 命中 ⇒ `RemoveItemFromBuyBackSlot(slot, true)`。
//      三个接口/常量都是 **public**: `Player.h:1374-1376` 声明两个方法,
//      `BUYBACK_SLOT_START/END = 74/86` 在 `Player.h:708-712`(另见 `src/server/scripts/Commands/`
//      下的使用, 佐证 public)。`del = true` ⇒ 物品 `SetState(ITEM_REMOVED)` **销毁** ——
//      这正是核心自己在槽位复用时走的同一条路径(`AddItemToBuyBackSlot` 内部先调
//      `RemoveItemFromBuyBackSlot(slot, true)`), 安全。
//
//   ✅ 闭环被堵死: 物品拿不回来 ⇒ 无法"卖 → 买回 → 再卖", 这正是旧核心 `CanRefund` 堵的那条。
//   ✅ 影响面: 仅限"配置了售卖奖励的物品"(`_物品_当售卖时` 表有行), 且判定与发奖**共用同一判据**
//      (`sCF->GetItemSaleInfo`) ⇒ 物品域被 `-DDISABLED_AC_MODULES` 关掉时两者一致地都不生效。
//   ⚠️ 与旧核心逐字一致的一点: 判据是 **entry** 而非物品实例 ⇒ 玩家从商人/交易/掉落得到的
//      **同 entry** 物品同样拿不回来。这是 entry 粒度的必然代价, 旧核心亦如此 —— 本序位
//      **刻意不改成"物品实例"粒度**(那会改变线上行为, 属于新语义, 不在本序位范围内)。
//
//   ⚠️ 线程: `OnPlayerUpdate` 由 `Map::Update()` 调(`PlayerUpdates.cpp:310`, **地图线程**);
//      `CMSG_SELL_ITEM` 是 `PROCESS_INPLACE`(`Opcodes.cpp:547`) ⇒ 也被 `Map::Update()` 处理
//      (`MapSessionFilter::Process` 对 `PROCESS_INPLACE` 返回 true, `WorldSession.cpp:70-71`)
//      ⇒ **两条路在同一线程**, 本文件**不需要任何状态、也就不需要锁**。
//
// [死代码 1] `GetSellDes(uint32 entry)` —— 不迁移
// --------------------------------------------------------------------------------------------------
//   它拼的是"|cFF00FF00「售卖 |cFFFFCC00X%|r |cFF00FF00几率获得」|r\n" + 奖励描述, 显然是给
//   物品 tooltip 用的。但 **全工程 grep 无任何调用点**(旧核心唯一的 `GetSellDes` 出现在
//   `SellReward.cpp:53` 的定义与 `SellReward.h:12` 的声明本身; 另有一个同名的
//   `ItemMod::GetSellDes` 属另一支, 与此无关)。
//   ⇒ 与 B0/B5 的"整文件注释掉的废弃版本"同判据: **无调用点 ⇒ 不迁移**, 在此登记备查。
//
// [跨域依赖 1] `sNoPatchItem->GetSellRewId(pItem)` —— 分支不落地
// --------------------------------------------------------------------------------------------------
//   `SellReward::Reward()` 的第一段是:
//       uint32 rewId = sNoPatchItem->GetSellRewId(pItem);
//       if (rewId != 0) { sRew->Rew(player, rewId, pItem->GetCount()); return; }
//   `NoPatchItem` 属 B2 序位 20 的**已登记未迁移**项(`mod-zh-items/features.txt` 差异 A) ⇒
//   `GetSellRewId` 在新架构里不存在。该分支**恒不成立**(旧核心在 NoPatchItem 未装载时同样
//   取不到值), 因此等价地略去 —— 剩余的第二段(表驱动)是实际生效的路径。
//
// [跨域依赖 2] `sItemMod->GetSaleInfo(...)` / `ItemSaleVec` —— 走 base 中立接缝
// --------------------------------------------------------------------------------------------------
//   数据的持有者是 mod-zh-items(`ItemSaleVec` 由 `ItemMod::LoadBuyEquipSaleUse()` 从
//   `_物品_当售卖时` / `_itemmod_on_sale` 装载)。旧核心是**直接调用**, 但迁移后
//   `modules/` 禁止"领域→领域"include(唯一例外 chars→items, 见 §8.2) ⇒ 改走
//   `sCF->GetItemSaleInfo(...)`(说明见 `mod-zh-base/src/CommonFunc/CommonFunc.h` 上方 (7),
//   注册方是 `mod-zh-items/src/ItemMod/ItemModHooks.cpp` 的 `OnLoadCustomDatabaseTable`)。
//   ⚠️ 若物品域被 `-DDISABLED_AC_MODULES` 关掉或尚未装载, 该口未注册 ⇒ 三个出参保持调用方
//      初值(0/0/"") ⇒ 等价于"这件物品没有配置售卖奖励", **不会更糟**。
//
// 已知差异(无法在零核心改动下等价实现, 逐条注明)
// --------------------------------------------------------------------------------------------------
//   [1] **奖励发放时机前移**: 旧核心在 `ModifyMoney(money)` **之后**(`ItemHandler.cpp:822`),
//       新实现挂在钩子里 = `HandleSellItemOpcode` 的**早期**(新核心 :604)。
//       由此带来两个可感知后果:
//         a) 奖励(经验/金币/积分/物品…)先于"卖价入账"到手。若之后 `ModifyMoney` 因
//            **金币上限**被拒(`ItemHandler.cpp:656`), 旧核心不会发奖励, 新实现**已经发了**。
//            概率极低(需金币接近上限), 且损失方是玩家自己拿到的奖励(不会丢东西)。
//         b) 奖励里若含**物品**而背包已满, `RewItem` 的补发邮件路径与旧核心相同, 无差异。
//   [2] **数量口径**: 旧核心传的是 `pItem->GetCount()`, 且该值是在
//       `ItemHandler.cpp:717 pItem->SetCount(GetCount() - packet.Count)` **之后**读的 ⇒
//       部分卖出时它是**剩余**数量; 整叠卖出时物品已移入买回列表, 仍是原数量。
//       新实现只有一个时机可读 ⇒ 一律是**卖出前**的数量。整叠卖出(最常见)完全一致;
//       部分卖出时旧给"剩余数"、新给"整叠数"。
//   [3] **买回拦截的机制不同**(见 [已实现 1]): 旧核心在 `HandleBuybackItem` 开头**拒绝请求**
//       —— 物品仍留在买回列表里(客户端看得到、点不动), 直到被顶掉, 或登出时随
//       `WorldSession::LogoutPlayer`(`WorldSession.cpp:790-796`)清空 12 个槽的字段而消失;
//       本实现是**进槽后下一 tick 把该槽摘掉并销毁**(客户端看不到它)。
//       对玩家的净效果一致(都拿不回来) ⇒ 无漏洞。差异只在**显示**与**槽位占用**:
//       本实现槽位立即可复用, 玩家其它物品反而能在买回列表里留得更久 ⇒ 对玩家更有利。
//       ⚠️ 连带差异: 旧核心那句"可获得随机售卖奖励的物品不能退还！"是在**点击买回时**发的,
//          新机制下不存在那个点击时刻 ⇒ **该文案在本序位不再出现**(不另发提示, 不发明行为)。
//   [4] `NoPatchItem` 分支不落地(见 [跨域依赖 1])。
//   [5] `GetSellDes` 死代码不迁移(见 [死代码 1])。
//
// 已修复的旧核心缺陷
// --------------------------------------------------------------------------------------------------
//   (a) `CanRefund` 里的 `for (uint32 i = 0; i < ItemSaleVec.size(); i++)` —— `size()` 是
//       `size_t`, 而 `i` 是 `uint32`; 在 64 位下 `ItemSaleVec.size()` 超过 4G 才会出问题,
//       实际不可达 ⇒ **不是缺陷**, 仅在新实现里用 range-for 顺手消除符号比较告警。
//   (b) 旧 `Reward()` 在 `chance == 0` 时仍会调 `sCustomCommand->DoCommand(player, command)`;
//       当物品**不在** `_物品_当售卖时` 表里时 `command` 是空串 ⇒ 新 `CustomCommand::DoCommand`
//       首行 `if (command.empty()) return;` 已等价短路(逐字核对 `Command.cpp:79`) ⇒ 无需改动。
//
// 注册
// --------------------------------------------------------------------------------------------------
//   `AddSC_zh_economy_sellreward()` 在 `ScriptLoader.cpp` 里被调用(序位 48)。
//   ⚠️ `PLAYERHOOK_CAN_SELL_ITEM` 是**布尔否决型**(`CALL_ENABLED_BOOLEAN_HOOKS`,
//      `ScriptMgrMacros.h:76`: 任一脚本返回 false 即否决) ⇒ 本脚本**永远返回 true**,
//      只借这个时机发奖励, 绝不否决售卖本身。
// ==================================================================================================

#include <string>

#include "CommonFunc.h"
#include "Command.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Player.h"
#include "Random.h"
#include "Reward.h"
#include "ScriptMgr.h"
#include "UpdateFields.h"   // PLAYER_FIELD_VENDORBUYBACK_SLOT_1 (买回槽的 GUID 字段)

namespace
{
// --------------------------------------------------------------------------------------------------
// "本次售卖会不会被核心接受" —— 逐条复刻核心在钩子点(新 `ItemHandler.cpp:604`)**之后**还会做的
// **客户端可触发**校验。不复刻的话, 玩家可以在"必然被核心拒绝"的售卖上白拿奖励
// (最典型的: 把一个**装着东西的背包**拖给商人 —— 客户端允许发这个包, 核心 :618 才拒绝)。
//
// 逐条对照 `src/server/game/Handlers/ItemHandler.cpp:578-746`(2026-09-20 核对):
//   :611  卖方必须是物品所有者        —— 略去: 钩子收到的 `item` 来自 `Player::GetItemByGuid`,
//                                         只会在**自己**的背包里找, 所有者恒为自己。
//   :618  `IsNotEmptyBag()`           —— 复刻(客户端可触发)。
//   :625  `GetLootGUID() == GUID`     —— 复刻(客户端可触发: 边拾取边卖)。
//   :634  `IsRefundable()`            —— 复刻(客户端可触发; 核心此处是**静默 return**)。
//   :653  `SellPrice > 0`             —— 复刻(客户端可触发: 手工构造包卖 0 价物品)。
//   :656  金币上限                    —— 复刻(罕见但可达: 金币接近上限时)。
//   :666+ 耐久度/克隆失败的服务器数据错误 —— **不复刻**: 属"服务端 DBC/内存异常", 不是玩家
//                                         可构造的输入; 且届时会打 `LOG_ERROR` 便于排查。
// --------------------------------------------------------------------------------------------------
bool SaleWillBeAccepted(Player* player, Item* item)
{
    if (item->IsNotEmptyBag())
        return false;

    if (player->GetLootGUID() == item->GetGUID())
        return false;

    if (item->IsRefundable())
        return false;

    ItemTemplate const* proto = item->GetTemplate();
    if (!proto || proto->SellPrice == 0)
        return false;

    // 核心: `if (GetMoney() >= MAX_MONEY_AMOUNT - money) { 报错; return; }`
    // 这里 `packet.Count` 不可见, 用整叠数保守估算(估多了只会"少发一次奖励", 不会多给)。
    uint32 money = proto->SellPrice * item->GetCount();
    if (money > MAX_MONEY_AMOUNT || player->GetMoney() >= MAX_MONEY_AMOUNT - money)
        return false;

    return true;
}

// --------------------------------------------------------------------------------------------------
// 旧 `SellReward::Reward(Player*, Item*)` 的等价实现(见文件头 [跨域依赖 1]/[跨域依赖 2])
//
// 旧代码:
//     uint32 rewId = sNoPatchItem->GetSellRewId(pItem);          // ← 分支不落地
//     if (rewId != 0) { sRew->Rew(player, rewId, pItem->GetCount()); return; }
//     uint32 chance = 0; std::string command = "";
//     sItemMod->GetSaleInfo(pItem->GetEntry(), rewId, chance, command);
//     if (urand(1, 100) <= chance) sRew->Rew(player, rewId, pItem->GetCount());
//     sCustomCommand->DoCommand(player, command);
// --------------------------------------------------------------------------------------------------
void TryGrantSellReward(Player* player, Item* item)
{
    uint32 rewId = 0;
    uint32 chance = 0;
    std::string command;

    sCF->GetItemSaleInfo(item->GetEntry(), rewId, chance, command);

    // 未注册(物品域被禁用)或表里没有这一行 ⇒ rewId/chance/command 都保持初值 ⇒ 整个函数是空操作。
    if (rewId == 0 && command.empty())
        return;

    if (urand(1, 100) <= chance)
        sRew->Rew(player, rewId, item->GetCount());

    // 旧核心**无条件**执行命令组(与上面的几率判定无关), 逐字保留。
    sCustomCommand->DoCommand(player, command);
}

// --------------------------------------------------------------------------------------------------
// 旧 `SellReward::CanRefund` 的判据(见文件头 [已实现 1])
//
// 旧代码:
//     if (sNoPatchItem->GetSellRewId(pItem) != 0) return false;          // ← 分支不落地(跨域依赖 1)
//     for (uint32 i = 0; i < ItemSaleVec.size(); i++)
//         if (ItemSaleVec[i].entry == pItem->GetEntry()) return false;   // ← 判据 = 表里有这一行
//     return true;
//
// ⇒ 等价判据 = "该 entry 在 `_物品_当售卖时` 表里有行"。新核心经 base 中立接缝问
//    `sCF->GetItemSaleInfo`(见 [跨域依赖 2]): 未命中时三个出参保持调用方初值(0/0/"")。
//    ⚠️ 用**三字段全默认**表示"不在表里"。理论上"表里有一行且三字段全为默认值"会被漏判,
//       但那种行本身不产生任何效果(不发奖、不执行命令), 且经 `GetItemSaleInfo` 这层接缝
//       **无法与"没有这一行"区分** ⇒ 视为"没配奖励"。
//    ⚠️ 本判据**刻意包含 `chance`** —— 旧核心判的是"表里有这一行", 与 chance 是否为 0 无关
//       ⇒ `rewId != 0` / `chance != 0` / `command` 非空, 任一成立即算"在表里"。
// --------------------------------------------------------------------------------------------------
bool IsSellRewardEntry(uint32 entry)
{
    uint32 rewId = 0;
    uint32 chance = 0;
    std::string command;

    sCF->GetItemSaleInfo(entry, rewId, chance, command);

    return rewId != 0 || chance != 0 || !command.empty();
}

// --------------------------------------------------------------------------------------------------
// 把玩家买回列表里"命中售卖奖励表"的物品摘掉 —— 旧 `CanRefund` 的等价表达(见 [已实现 1])
//
// 旧核心是在 `HandleBuybackItem` 里**拒绝请求**(物品仍留在列表里、点不动); 买回侧无钩子
// ⇒ 改为**进槽之后把它摘掉**。判据(物品 entry)与旧核心的拒绝判据逐字一致
// ⇒ 玩家"拿不回来"的东西完全相同。
//
// 线程: 只在 `PlayerScript::OnPlayerUpdate` 里被调 ⇒ **地图线程**, 与 `CMSG_SELL_ITEM`
//       (`PROCESS_INPLACE`)同线程(见 [已实现 1] 末段) ⇒ 无共享状态、无需加锁。
// 代价: 每 tick 每玩家 12 次 `GetGuidValue`(纯字段读)。**先判 GUID 字段再取值** ——
//       `GetItemFromBuyBackSlot` 带 `LOG_DEBUG("entities.player.items", ...)`, 空槽时不该去调它;
//       买回列表绝大多数时间是空的 ⇒ 快路径命中率极高。
// --------------------------------------------------------------------------------------------------
void SweepBuyBackRewardItems(Player* player)
{
    for (uint32 slot = BUYBACK_SLOT_START; slot < BUYBACK_SLOT_END; ++slot)
    {
        // 快路径: 该槽为空(ObjectGuid::Empty) ⇒ 跳过, 不调带日志的取值函数。
        if (player->GetGuidValue(PLAYER_FIELD_VENDORBUYBACK_SLOT_1 + (slot - BUYBACK_SLOT_START) * 2).IsEmpty())
            continue;

        Item* item = player->GetItemFromBuyBackSlot(slot);
        if (!item || !IsSellRewardEntry(item->GetEntry()))
            continue;

        // `del = true` ⇒ 与核心自己在槽位复用时(`AddItemToBuyBackSlot` 内部)走同一条销毁路径。
        player->RemoveItemFromBuyBackSlot(slot, true);
    }
}
} // namespace

class ZhEconomySellReward_PlayerScript : public PlayerScript
{
public:
    ZhEconomySellReward_PlayerScript() : PlayerScript("ZhEconomySellReward_PlayerScript", {
        PLAYERHOOK_CAN_SELL_ITEM,
        PLAYERHOOK_ON_UPDATE
    }) { }

    // 旧核心 `ItemHandler.cpp:822 sSellReward->Reward(_player, pItem)`(在 `ModifyMoney` 之后)。
    bool OnPlayerCanSellItem(Player* player, Item* item, Creature* /*creature*/) override
    {
        // 先复刻核心在钩子点之后还会做的校验(见 `SaleWillBeAccepted`) —— 不通过就当没这回事,
        // 让核心自己去报错(与旧核心"核心拒绝 ⇒ 不发奖励"一致)。
        if (SaleWillBeAccepted(player, item))
            TryGrantSellReward(player, item);

        // 布尔否决型钩子(`ScriptMgrMacros.h` 的 `CALL_ENABLED_BOOLEAN_HOOKS`, 派发点
        // `PlayerScript.cpp:517`: 任一脚本返回 false 即否决) ⇒ **绝不否决售卖本身**。
        return true;
    }

    // 旧核心 `ItemHandler.cpp:863 sSellReward->CanRefund(_player, pItem)`(买回拦截)。
    // 买回侧无钩子 ⇒ 改为"物品进槽之后把命中 entry 的槽摘掉"(见文件头 [已实现 1])。
    // ⚠️ 本钩子必须与 `PLAYERHOOK_CAN_SELL_ITEM` **一起显式列出** —— 本类显式给了
    //    enabledHooks 集合, 漏列某个钩子 = 它**静默失效**(无编译期报错, 买回拦截直接不生效)。
    void OnPlayerUpdate(Player* player, uint32 /*p_time*/) override
    {
        SweepBuyBackRewardItems(player);
    }
};

void AddSC_zh_economy_sellreward()
{
    new ZhEconomySellReward_PlayerScript();
}
