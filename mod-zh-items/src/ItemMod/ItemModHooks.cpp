#include "ItemMod.h"

#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "Bag.h"
#include "Chat.h"
#include "Command.h"
#include "Common.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "DBCStores.h"
#include "Duration.h"
#include "GCAddon.h"
#include "GS.h"
#include "Group.h"
#include "Item.h"
#include "ItemModState.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "LootMgr.h"
#include "NoPatchItem.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "SpellDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "SpellScript.h"
#include "Timer.h"
#include "World.h"

// ==================================================================================================
// 物品改造 (ItemMod) —— 核心钩子接入 (序位 20 收口文件)
//
// 旧核心对核心源码共有 29 处直接调用, 本文件把其中**可在零核心改动下等价复刻**的部分
// 逐一挂到新核心的公共钩子上。逐条对照如下:
//
//   旧核心调用点                                      新核心钩子
//   -----------------------------------------------  ----------------------------------------------
//   Item.cpp:316  GenerateEnchantId (Item::Create)   MiscScript::OnItemCreate
//   Player.cpp:12693 HasTransFlag  (CanEquipItem)    PlayerScript::OnPlayerCanEquipItem
//   Player.cpp:12698 GetEquipInfo  (CanEquipItem)    PlayerScript::OnPlayerCanEquipItem
//   SpellHandler.cpp:114 HasTransFlag (使用物品)      PlayerScript::OnPlayerCanCastItemUseSpell
//   SpellHandler.cpp:199 GetUseInfo + 3 技能/奖励/命令  AllItemScript::CanItemUse
//   ItemHandler.cpp:732  HasTransFlag (卖出)          PlayerScript::OnPlayerCanSellItem
//   ItemHandler.cpp:941/976 GetBuyReqId (买入前置)     PlayerScript::OnPlayerBeforeBuyItemFromVendor
//   Player.cpp:10846(后) 需求扣除                     PlayerScript::OnPlayerAfterStoreOrEquipNewItem
//   LootMgr.cpp:506/539 IsCurrencyLike (徽章自动入包)  MiscScript::OnAfterLootTemplateProcess
//   Player.cpp:2282  RecoverWeaponPermEnchant        PlayerScript::OnPlayerLogout
//   Player.cpp:13408/13892 ApplyHiddenItem           PlayerScript::OnPlayerEquip / OnPlayerUnequip
//   Player.cpp:13678/13704/13826 sNoPatchItem->UpdateAuras  PlayerScript::OnPlayerEquip / OnPlayerUnequip
//   Player.cpp:26330  sNoPatchItem->Create(map, item)  PlayerScript::OnPlayerLootItem
//   Group.cpp:1392/1460  sNoPatchItem->Create(map, item)  PlayerScript::OnPlayerGroupRollRewardItem
//   SpellHandler.cpp:335 sNoPatchItem->CanOpenItem    PlayerScript::OnPlayerBeforeOpenItem
//   Player.cpp:13740/Item.cpp:1045 Item::SetBinding 覆写   PlayerScript::OnPlayerEquip (清灵魂绑定标志)
//   Item.cpp:1045 Item::SetEnchantment 幻化守卫      (无钩子, 见下)
//   World.cpp:3072 ResetDayLimitItem                WorldScript::OnUpdate (监听每日重置时点变化)
//   DataLoader.cpp:210/269 Load + InitUIItemEntryData WorldScript::OnLoadCustomDatabaseTable
//                                              + WorldScript::OnAfterConfigLoad(true) (批 5: 手工 .reload config)
//   GCAddon.cpp:370-373  GC_C_ITEMENTRY 上行分发     sGCAddon->RegisterHandler (2026-09-20 补)
//
//   (末行不属"核心源码调用", 而是旧 GCAddon 自己的 opcode 分发; 因数据源在本模块而一并记于此。)
//
// --------------------------------------------------------------------------------------------------
// 已知差异 (无法在零核心改动下等价实现, 逐条注明; 与 ItemModMenu.cpp / ItemMod.h 顶部"二"呼应)
//
//   [A] NoPatchItem —— **服务端已落地(2026-09-30)**, 仅剩 2 项未落地(见 [A-1] / [A-2])。
//
//       已接线的调用点(旧核心 -> 新核心钩子, 逐点核对时机一致):
//         * Player.cpp:13678/13704/13826  UpdateAuras   -> OnPlayerEquip / OnPlayerUnequip / OnPlayerLogin
//         * Player.cpp:26330  Create(map, item)         -> OnPlayerLootItem
//         * Group.cpp:1392/1460  Create(map, item)      -> OnPlayerGroupRollRewardItem
//         * SpellHandler.cpp:335  CanOpenItem           -> OnPlayerBeforeOpenItem
//         * ItemMod.cpp:723-757  GetExchange/CanCompound-> AddItemExchangeMenu 的 IsNoPatch 分支
//         * ItemMod.cpp:1644-1653  LevelUp/Compound     -> ACTION_ITEM_EXCHANGE / ACTION_ITEM_NO_PATCH_COMPOUND
//         * DataLoader.cpp:260  Load()                  -> ItemMod::Load() 尾部(含 LoadStateAll)
//       状态载体: 旧"挂在 Item 上的 8 个自定义字段 + item_instance 的 9 个自定义列"
//                 -> 新 `_物品_无补丁实例`(角色库) + NoPatchItem 自管 map。见 NoPatchItem.h 顶部。
//
//   [A-1] ★ 未落地 1: `Create(Player*, Item*)`(自动装备路径)
//         旧核心调用点 = `ItemHandler.cpp:227`, 在 `HandleAutoEquipItemOpcode` 里: 玩家右键把
//         "源物品"装上身时, 不穿它, 而是掷点换出一件新物品。
//         新核心 `HandleAutoEquipItemOpcode`(ItemHandler.cpp:153-215) **前置无任何脚本钩子**:
//         它走 GetItemByPos -> FindEquipSlot -> CanEquipItem -> EquipItem。
//         唯一能插进去的 `OnPlayerCanEquipItem` 是从 `Player::CanEquipItem` 内部调的
//         (PlayerStorage.cpp:1886); 在那里 `DestroyItem(源物品)` 会让调用方随后
//         `SendEquipError(msg, pSrcItem, pDstItem)` 拿到**悬空指针** ⇒ 不能这么接。
//         待定方案: ①`OnPlayerCanEquipItem` 返回 false + 下一拍(world tick)再执行 Create;
//                   ②放弃自动装备入口, 只保留掉落入口(即上面已接线的部分)。
//         **需真机确认"源物品"是装备类还是可使用类** —— 若是可使用类, 改挂
//         `AllItemScript::CanItemUse` 就能绕开这个死结。
//
//   [A-2] ★ 未落地 2: 显示层(用户已同意单独开一轮)
//         * `ItemHandler.cpp:502  ItemQuery` —— 新核心无物品查询钩子(`CMSG_ITEM_QUERY_SINGLE`
//           拦不到), 且新核心 `ItemTemplate` **没有** `InitializeQueryData()`(fork 加的),
//           必须手拼 `SMSG_ITEM_QUERY_SINGLE_RESPONSE`。当前 `ItemQuery()` 是占位(返回 false)。
//         * `Item.cpp:637  GetQueryId -> ITEM_FIELD_PROPERTY_SEED`(LoadFromDB 路径)
//           与 `Item.cpp:823  SetItemFlag -> ITEM_FIELD_RANDOM_PROPERTIES_ID`
//           (`Item::SetState(ITEM_CHANGED)` 路径)—— 这两处是**插件走私通道**,
//           新核心 `Item` 的这两个方法都没有钩子。`Create/LevelUp/Compound` 内部已各写过一次
//           PROPERTY_SEED, 但**服务器重启后从 DB 载入的物品不会被重写**。
//           待定方案: 在 `OnPlayerLogin` 里遍历玩家物品, 对 `GetState(item)` 命中的实例补写
//           这两个字段 + `SetState(ITEM_CHANGED, player)`(零核心改动, 等价复刻)。
//           与 ItemQuery 属同一轮。
//   [B] `Item::SetEnchantment` 的幻化守卫(旧 Item.cpp:1045) 未实现 —— 新核心该方法无钩子;
//       而 OnPlayerCanApplyEnchantment 粒度太粗, 拦它会破坏正常脱装/换装流程。
//       卖/用/穿三条守卫已完整落地(见上表), 唯独"改附魔"这条缺失。
//   [C] 买家的"确认购买"两步交互被折叠为一次即时校验。
//       旧核心用 sCF->SendAcceptOrCancel(quest=true) 弹 SMSG_QUEST_CONFIRM_ACCEPT 假对话框,
//       靠 MiscHandler 里一行核心改动接住 CMSG_QUEST_CONFIRM_ACCEPT 的回执。
//       新核心 HandleQuestConfirmAccept 里没有任何钩子, 该回执无法被模块截获
//       (与 features.txt 中 TransmogrificationItem 的结论同源)。
//       现改为: 买入前置钩子里直接 sReq->Check, 不满足则 item = 0 取消本次购买(核心随即 return),
//       满足则放行, 并在 OnPlayerAfterStoreOrEquipNewItem 里真正扣除需求。
//       玩家可感知差异: 不再有"先看需求再确认"的一步; 失败时仍会收到需求提示。
//   [D] `GetBuyMaxCount`(旧 ItemHandler.cpp:1088/1165) 改的是**商人列表封包**里的 BuyCount 字段,
//       新核心没有可修改该封包的钩子, 故"每次最多可买 N 个"的限制未生效。
//       数据库 `_物品_商人购买`.`购买上限` 仍会被 Load 读入, 保留以便后续用其它方式落地。
//   [E] 旧 `item_mod_playerscript::OnUpdateZone` 函数体**整体被注释掉**(旧 ItemMod.cpp:1714-1717),
//       属死代码, 未迁移。
//   [F] 使用物品的优先级: 旧核心"ItemMod 的 item use 块"先于"MainFunc 的 ItemScript::OnUse"执行;
//       新核心 AllItemScript 走 ScriptRegistry 的注册顺序, mod-zh-framework 先于 mod-zh-items 注册,
//       故若某物品**同时**配了 `__主功能配置` 菜单和 `_物品_当使用时`, 由菜单接管(旧核心反之)。
//       两类配置在线上是互斥的, 实际影响可忽略, 但顺序差异如实记录。
//   [G] 徽章类物品的"自动入包"在**新核心已有原生实现**, 与本模块的 `_物品_徽章掉落方式` 是两套开关:
//       新核心 LootMgr.cpp:612-630 (Loot::FillNotNormalLootFor 内 "Process currency items")
//       会按 `item_template.bag_family` 的 BAG_FAMILY_MASK_CURRENCY_TOKENS 位自动入包;
//       旧核心没有这个原生路径, 靠 `sItemMod->IsCurrencyLike()` 查 `_itemmod_currency_like` 表。
//       本模块已把旧路径按原语义接到 OnAfterLootTemplateProcess 上(见下), 并**跳过**已被原生
//       标记为 currency token 的物品, 避免同一件东西被两条路径各入包一次。
//       差异: ①旧核心不要求 freeforall, 本实现也不要求(保持旧行为);
//             ②旧核心用 `player->IsInMap(lootOwner)` 判距离, 本实现改用新核心自己在这个循环里
//               用的 `IsAtLootRewardDistance(lootOwner)`(新核心的 lootSource 在钩子里拿不到)。
//   [H] 旧 ItemHandler.cpp:941 里有一个 `VendorFromCommand() ? GetBuyReqId(item, GetCurrentVendorGUID(), ...)
//       : GetBuyReqId(item, GUID_ENPART(vendorguid), ...)` 的三元分支。新核心的买入路径只有
//       `packet.VendorGuid` 一条(ItemHandler.cpp:830/841 -> Player::BuyItemFromVendorSlot),
//       `WorldSession::GetCurrentVendor()` 只用于发商人列表、不再参与买入, 因此该分支在新核心
//       不可达, 无需移植。钩子拿到的 vendorguid 就是客户端回传的商人 GUID, GetEntry() 等价于
//       旧核心的 GUID_ENPART(vendorguid)。
// ==================================================================================================

namespace
{
    // 便捷: 取玩家会话的提示通道
    void Notify(Player* player, std::string const& text)
    {
        if (player && !text.empty())
            ChatHandler(player->GetSession()).SendNotification(std::string_view(text));
    }

    // ----------------------------------------------------------------------------------------------
    // 徽章类物品自动入包 —— 旧 LootMgr.cpp:499-518 / 532-543 的等价实现
    //
    // 旧核心在 Loot::FillLoot 的"队伍"与"个人拾取"两个分支里, 各自遍历一遍 loot->items:
    //   队伍分支: 对每个在奖励范围内的队员, 若 itemid 属"徽章类" →
    //             自己是战利品主 → StoreLootItem 并置 is_looted; 否则直接 AddItem。
    //   个人分支: 战利品主直接 StoreLootItem 并置 is_looted。
    //
    // 这里保持同样的分支语义, 只是被拆成一个按"接收者"调用的辅助函数。
    // 跳过条件: ①已 is_looted ②新核心原生 currency token(见顶部 [G], 避免重复入包)。
    // ----------------------------------------------------------------------------------------------
    void StoreCurrencyLikeLoot(Loot* loot, Player* receiver, Player* lootOwner)
    {
        if (!loot || !receiver || !lootOwner)
            return;

        for (uint8 i = 0; i < loot->items.size(); ++i)
        {
            LootItem& lootItem = loot->items[i];
            if (lootItem.is_looted)
                continue;

            if (!sItemMod->IsCurrencyLike(lootItem.itemid))
                continue;

            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(lootItem.itemid);
            if (!proto)
                continue;

            // 新核心的原生路径会处理它, 这里让路, 否则同一件物品会入包两次
            if (proto->IsCurrencyToken())
                continue;

            if (receiver->GetGUID() == lootOwner->GetGUID())
            {
                // 旧核心: player->StoreLootItem(i, this); item.is_looted = true;
                InventoryResult msg;
                receiver->StoreLootItem(i, loot, msg);
                lootItem.is_looted = true;
            }
            else
            {
                // 旧核心: player->AddItem(proto->ItemId, count);  (非战利品主不置 is_looted)
                receiver->AddItem(proto->ItemId, lootItem.count);
            }
        }
    }
}

// ==================================================================================================
// 祭炼入口: 对目标装备施放指定技能后弹出改造菜单
// 旧核心 spell_item_mod (ItemMod.cpp:1521-1561) 的 SpellScriptLoader 子类,
// 新核心改为直接 RegisterSpellScript(spell_item_mod)。
// ==================================================================================================
class spell_item_mod : public SpellScript
{
    PrepareSpellScript(spell_item_mod);

    void HandleAfterCast()
    {
        Player* player = GetCaster() ? GetCaster()->ToPlayer() : nullptr;
        if (!player)
            return;

        Item* item = GetExplTargetItem();
        if (!item)
            return;

        if (item->GetOwner() != player)
        {
            Notify(player, "你不拥有这件装备！");
            return;
        }

        // 旧核心 player->playerItem = item
        SetItemModSelectedItem(player, item);

        sItemMod->AddCastMenu(player, item);
    }

    void Register() override
    {
        AfterCast += SpellCastFn(spell_item_mod::HandleAfterCast);
    }
};

// ==================================================================================================
// 自带附魔: 物品创建时按 `_物品_自带附魔` + `_模板_附魔组` 抽取并写入
// 旧核心是 Item::Create 里的一段补丁 (Item.cpp:311-321);
// 新核心在完全相同的位置 (Item::Create 末尾, Item.cpp:305) 提供了 MiscScript::OnItemCreate。
// ==================================================================================================
class ZhItemsItemMod_MiscScript : public MiscScript
{
public:
    ZhItemsItemMod_MiscScript() : MiscScript("ZhItemsItemMod_MiscScript", {
        MISCHOOK_ON_ITEM_CREATE,
        MISCHOOK_ON_AFTER_LOOT_TEMPLATE_PROCESS
    }) { }

    void OnItemCreate(Item* item, ItemTemplate const* itemProto, Player const* owner) override
    {
        if (!item || !itemProto)
            return;

        // 旧核心补丁带 `owner && owner->IsInWorld()` 守卫: 只有真正进入世界的玩家创建物品才附魔
        // (GM 命令/数据库补数据等路径不带 owner, 不参与)
        if (!owner || !owner->IsInWorld())
            return;

        for (uint8 slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
        {
            uint32 enchantId = sItemMod->GenerateEnchantId(itemProto->ItemId, slot);
            if (!enchantId)
                continue;

            // 旧核心同样先用 DBC 校验存在性再写入
            if (sSpellItemEnchantmentStore.LookupEntry(enchantId))
                item->SetEnchantment(EnchantmentSlot(slot), enchantId, 0, 0);
        }
    }

    // ----------------------------------------------------------------------------------------------
    // 徽章类物品自动入包
    // 旧 LootMgr.cpp:499-518(队伍) / 532-543(个人拾取) 两处 IsCurrencyLike 调用点。
    //
    // 新核心在 Loot::FillLoot 里提供了 OnAfterLootTemplateProcess
    // (LootMgr.cpp:563, 位于"队伍/个人"分支**之前**, 且早于 FillNotNormalLootFor),
    // 位置与旧补丁一致, 因此可以按原语义复刻。
    // ----------------------------------------------------------------------------------------------
    void OnAfterLootTemplateProcess(Loot* loot, LootTemplate const* /*tab*/, LootStore const& /*store*/,
                                    Player* lootOwner, bool personal, bool /*noEmptyError*/,
                                    uint16 /*lootMode*/) override
    {
        if (!loot || !lootOwner)
            return;

        Group* group = lootOwner->GetGroup();

        // 个人拾取 / 无队伍: 只有战利品主自己
        if (personal || !group)
        {
            StoreCurrencyLikeLoot(loot, lootOwner, lootOwner);
            return;
        }

        // 队伍拾取: 旧核心对每个"在奖励范围内"的队员各跑一遍
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            if (Player* member = itr->GetSource())
                if (member->IsAtLootRewardDistance(lootOwner))
                    StoreCurrencyLikeLoot(loot, member, lootOwner);
    }
};

// ==================================================================================================
// 使用物品: `_物品_当使用时` 的需求校验 + 触发技能 + 奖励 + 命令组
// 旧核心是 HandleUseItemOpcode 里的一段核心补丁 (SpellHandler.cpp:190-264)。
//
// 为什么挂在 AllItemScript::CanItemUse 而不是 PlayerScript::OnPlayerCanUseItem:
//   Player::CanUseItem 除了"使用物品"外还被**装备/读信/装弹药**等路径调用
//   (PlayerStorage.cpp:1947/2153/2556, ItemHandler.cpp:559), 在其中做"扣需求/发奖励"
//   会产生误触发。而 ScriptMgr::OnItemUse -> AllItemScript::CanItemUse 只在
//   HandleUseItemOpcode (SpellHandler.cpp:278) 触发, 是唯一正确的落点。
//
// 返回值语义 (与旧核心逐句对齐):
//   需求不满足  -> return true  ("已处理" ⇒ 核心跳过 CastItemUseSpell, 等价旧核心的 return;)
//   配置的技能全部施放失败 -> return true (同上)
//   其余情况    -> return false (核心继续 CastItemUseSpell, 等价旧核心继续往下走)
// ==================================================================================================
class ZhItemsItemMod_ItemUseScript : public AllItemScript
{
public:
    ZhItemsItemMod_ItemUseScript() : AllItemScript("ZhItemsItemMod_ItemUseScript") { }

    bool CanItemUse(Player* player, Item* item, SpellCastTargets const& targets) override
    {
        if (!player || !item)
            return false;

        uint32 reqId    = 0;
        uint32 rewId    = 0;
        uint32 chance   = 0;
        uint32 spellId1 = 0;
        uint32 spellId2 = 0;
        uint32 spellId3 = 0;
        std::string command;

        sItemMod->GetUseInfo(item->GetEntry(), reqId, rewId, chance, command, spellId1, spellId2, spellId3);

        // 该物品没有配置任何"当使用时"行为 ⇒ 完全不介入
        if (!reqId && !rewId && command.empty() && !spellId1 && !spellId2 && !spellId3)
            return false;

        // 旧核心: if (!sReq->Check(pUser, reqId)) return;
        // Check 默认 notice=true, 会自行下发"需要满足 XXX"的提示
        if (reqId && !sReq->Check(player, reqId))
            return true;

        SpellInfo const* spellInfo1 = spellId1 ? sSpellMgr->GetSpellInfo(spellId1) : nullptr;
        SpellInfo const* spellInfo2 = spellId2 ? sSpellMgr->GetSpellInfo(spellId2) : nullptr;
        SpellInfo const* spellInfo3 = spellId3 ? sSpellMgr->GetSpellInfo(spellId3) : nullptr;

        if (spellInfo1 || spellInfo2 || spellInfo3)
        {
            // 旧核心用 TRIGGERED_FULL_MASK 逐个施放并统计是否至少成功一个
            auto castOne = [&](SpellInfo const* spellInfo) -> bool
            {
                return spellInfo
                       && player->CastSpell(targets, spellInfo, nullptr,
                                            TriggerCastFlags(TRIGGERED_FULL_MASK)) == SPELL_CAST_OK;
            };

            bool anyOk = false;

            if (castOne(spellInfo1))
                anyOk = true;
            if (castOne(spellInfo2))
                anyOk = true;
            if (castOne(spellInfo3))
                anyOk = true;

            // 旧核心在全部失败时会向客户端补发 SMSG_CAST_FAILED(逐条尝试三个技能)。
            // 该封包的构造依赖 Spell::WriteCastResultInfo 的旧签名, 新核心已改为
            // Spell::SendCastResult(SpellCastResult, uint8, ...) 一族, 此处不再复刻细节,
            // 只保留"全部失败即中止本次使用"的语义(玩家仍会看到客户端本地报错)。
            if (!anyOk)
                return true;
        }

        // 旧核心: sReq->Des(pUser, reqId); —— 真正扣除需求
        if (reqId)
            sReq->Des(player, reqId);

        // 旧核心: if (urand(1, 100) <= chance && rewId > 0) { pUser->CastStop(); sRew->Rew(pUser, rewId); }
        if (rewId > 0 && urand(1, 100) <= chance)
        {
            player->CastStop();
            sRew->Rew(player, rewId);
        }

        if (!command.empty())
            sCustomCommand->DoCommand(player, command);

        // 继续走物品自身的施法流程(旧核心此处并未 return, 会继续到 CastItemUseSpell)
        return false;
    }
};

// ==================================================================================================
// 玩家侧钩子
// ==================================================================================================
class ZhItemsItemMod_PlayerScript : public PlayerScript
{
public:
    ZhItemsItemMod_PlayerScript() : PlayerScript("ZhItemsItemMod_PlayerScript", {
        PLAYERHOOK_ON_GOSSIP_SELECT,
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_EQUIP,
        PLAYERHOOK_ON_UNEQUIP_ITEM,
        PLAYERHOOK_ON_LOOT_ITEM,
        PLAYERHOOK_ON_GROUP_ROLL_REWARD_ITEM,
        PLAYERHOOK_ON_BEFORE_OPEN_ITEM,
        PLAYERHOOK_ON_STORE_NEW_ITEM,
        PLAYERHOOK_CAN_STORE_ITEM,
        PLAYERHOOK_CAN_EQUIP_ITEM,
        PLAYERHOOK_CAN_CAST_ITEM_USE_SPELL,
        PLAYERHOOK_CAN_SELL_ITEM,
        PLAYERHOOK_ON_BEFORE_BUY_ITEM_FROM_VENDOR,
        PLAYERHOOK_ON_AFTER_STORE_OR_EQUIP_NEW_ITEM
    }) { }

    // ----------------------------------------------------------------------------------------------
    // gossip 分派 (旧 item_mod_playerscript::OnGossipSelect, 旧 ItemMod.cpp:1568-1666)
    //
    // 菜单由 SendItemModMenu 显式 SetMenuId(MENU_ID) 生成, 玩家自身的 gossip 因此带上该 menu_id。
    // 旧核心用 player->playerItem 保存"当前操作的物品", 这里用模块状态里的 GUID 解析。
    // ----------------------------------------------------------------------------------------------
    void OnPlayerGossipSelect(Player* player, uint32 menu_id, uint32 sender, uint32 action) override
    {
        if (menu_id != MENU_ID)
            return;

        Item* item = GetItemModSelectedItem(player);

        // 旧核心: if (menu_id != MENU_ID || !player->playerItem || !player->playerItem->IsInWorld())
        //             { player->playerItem = NULL; player->CLOSE_GOSSIP_MENU(); return; }
        if (!item || !item->IsInWorld())
        {
            SetItemModSelectedItem(player, nullptr);
            CloseGossipMenuFor(player);
            return;
        }

        ClearGossipMenuFor(player);

        switch (action)
        {
            case ACTION_MAINMENU_BACK:
                sItemMod->AddCastMenu(player, item);
                break;

                // 物品附魔
            case ACTION_ITEM_ENCHANT_CURR_MENU_SHOW:
                sItemMod->AddItemCurrEnchantList(player, item);
                break;
            case ACTION_ITEM_ENCHANT_NEXT_MENU_SHOW:
                sItemMod->AddItemNextEnchantList(player, item, sender);
                break;

                // 武器永久附魔(光效)
            case ACTION_WEAPON_PERMENCHANT_CURR_MENU_SHOW:
                // 旧核心在此把 flag_i / rowId / pageId 复位; 新约定只有一个 0 基页码
                if (ItemModPlayerState* state = GetItemModState(player, true))
                    state->page = 0;
                sItemMod->AddWeaponPermList(player, item);
                break;
            case ACTION_WEAPON_PERMENCHANT_NEXT_MENU_SHOW:
                if (ItemModPlayerState* state = GetItemModState(player, true))
                    ++state->page;
                sItemMod->AddWeaponPermList(player, item);
                break;
            case ACTION_PREV_PAGE:
                // 旧核心: pageId -= 1; flag_i -= 2 * MAX_ROWS_COUNT;
                // 新实现由 AddWeaponPermList 自行按 page 切片, 越界时回滚(见 ItemModMisc.cpp)
                if (ItemModPlayerState* state = GetItemModState(player, true))
                {
                    if (state->page > 0)
                        --state->page;
                }
                sItemMod->AddWeaponPermList(player, item);
                break;
            case ACTION_WEAPON_LOOKUPANDBUY_SHOW:
                sItemMod->LookupOrBuyWeaponPermEnchant(player, item, sender);
                break;
            case ACTION_WEAPONPERM_LOOKUP:
                sItemMod->LookupWeaponPermEnchant(player, item, sender);
                break;
            case ACTION_WEAPONPERM_BUY:
                sItemMod->BuyWeaponPermEnchant(player, item, sender);
                player->SaveToDB(false, false);
                break;

                // 符印
            case ACTION_SIGIL_ENCHANT_NEXT_MENU_SHOW:
                sItemMod->AddItemNextEnchantList(player, item, sender, ITEM_ENCHANT_SIGIL);
                break;

                // 附魔
            case ACTION_ITEM_ENCHANT:
                sItemMod->EnchantItem(player, item, sItemMod->getSlot(sender), sItemMod->getEnchant(sender));
                player->SaveToDB(false, false);
                break;
            case ACTION_ITEM_REMOVE_ENCHANT:
                sItemMod->RemoveItemEnchant(player, item, sItemMod->getSlot(sender), sItemMod->getEnchant(sender));
                player->SaveToDB(false, false);
                break;
            case ACTION_REMOVE_ENCHANT_UNDEFINE:
                sItemMod->RemoveUndefinEnchant(player, item, sItemMod->getSlot(sender), sItemMod->getEnchant(sender));
                player->SaveToDB(false, false);
                break;

                // 移除宝石
            case ACTION_GEM_MENU_SHOW:
                sItemMod->AddGemList(player, item);
                break;
            case ACTION_ITEM_REMOVEGEM:
                sItemMod->RemoveGem(player, item, sender);
                player->SaveToDB(false, false);
                break;

                // 物品升级 / 强化
            case ACTION_ITEM_EXCHANGE:
                // 旧核心 (ItemMod.cpp:1644-1648):
                //     if (player->playerItem->IsNoPatch()) sNoPatchItem->LevelUp(...);
                //     else                                 sItemMod->ExchangeItem(...);
                //   ★ `IsNoPatch()` 的等价物 = `sNoPatchItem->GetState(item) != nullptr`。
                //   ⚠️ 两个分支**都**要 SaveToDB, 与旧核心一致(LevelUp 内部还会 CloseGossipMenuFor + UpdateAuras)。
                if (sNoPatchItem->GetState(item))
                    sNoPatchItem->LevelUp(player, item);
                else
                    sItemMod->ExchangeItem(player, item, sender);
                player->SaveToDB(false, false);
                break;

                // 无补丁物品"合成"(两件完全相同 -> 一件更高模板)
                // 旧核心 (ItemMod.cpp:1649-1653):
                //     sNoPatchItem->Compound(player, player->playerItem);
                //     player->CLOSE_GOSSIP_MENU();
                //     player->SaveToDB(false, false);
            case ACTION_ITEM_NO_PATCH_COMPOUND:
                sNoPatchItem->Compound(player, item);
                CloseGossipMenuFor(player);
                player->SaveToDB(false, false);
                break;

                // 物品解绑
            case ACTION_ITEM_REMOVEBIND:
                sItemMod->RemoveBind(player, item);
                break;

                // 鉴定 / 刷新附魔
            case ACTION_ITEM_IDENTIFY:
                sItemMod->RefreshItem(player, item, EnchantmentSlot(sender));
                player->SaveToDB(false, false);
                break;

            default:
                break;
        }
    }

    // ----------------------------------------------------------------------------------------------
    // 登录: 背包/银行内的"隐藏物品"补属性 + 每日上限计数载入
    // 旧 item_mod_playerscript::OnLogin (旧 ItemMod.cpp:1673-1712)
    // ----------------------------------------------------------------------------------------------
    void OnPlayerLogin(Player* player) override
    {
        // 主背包
        for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
                sItemMod->ApplyHiddenItem(player, item, true);

        // 额外背包
        for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
            if (Bag* bag = player->GetBagByPos(i))
                for (uint32 j = 0; j < bag->GetBagSize(); ++j)
                    if (Item* item = player->GetItemByPos(i, uint8(j)))
                        sItemMod->ApplyHiddenItem(player, item, true);

        // 银行 (旧核心上界写的是 BANK_SLOT_BAG_END, 保持逐字一致)
        for (uint8 i = BANK_SLOT_ITEM_START; i < BANK_SLOT_BAG_END; ++i)
            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
                sItemMod->ApplyHiddenItem(player, item, true);

        // 银行背包
        for (uint8 i = BANK_SLOT_BAG_START; i < BANK_SLOT_BAG_END; ++i)
            if (Bag* bag = player->GetBagByPos(i))
                for (uint32 j = 0; j < bag->GetBagSize(); ++j)
                    if (Item* item = player->GetItemByPos(i, uint8(j)))
                        sItemMod->ApplyHiddenItem(player, item, true);

        // 旧核心 player->InitDayLimitItem()
        sItemMod->LoadDayLimitItem(player);

        // 旧核心 (ItemMod.cpp:1711) 在 OnLogin 末尾调 `sNoPatchItem->UpdateAuras(player)`
        //   —— 登录时按"当前装备的无补丁物品等级"补发等级光环。
        //   ⚠️ 位置比旧核心**早一句**: 旧核心在 InitDayLimitItem 之后, 这里保持同一顺序。
        sNoPatchItem->UpdateAuras(player);
    }

    // ----------------------------------------------------------------------------------------------
    // 登出: 回滚"查看武器光效"时临时改写的附魔 + 清玩家状态
    // 旧 item_mod_playerscript::OnLogout (旧 ItemMod.cpp:1668-1671)
    // ----------------------------------------------------------------------------------------------
    void OnPlayerLogout(Player* player) override
    {
        sItemMod->RecoverWeaponPermEnchant(player);
        EraseItemModState(player);
    }

    // ----------------------------------------------------------------------------------------------
    // 装备后: ①解绑物品保持"不绑定" ②隐藏物品补属性
    //
    // ① 旧核心覆写了 Item::SetBinding:
    //        void SetBinding(bool val) { UnBinded ? ApplyModFlag(..., false) : ApplyModFlag(..., val); }
    //    新核心不能覆写, 也没有 SetBinding 钩子。改用等效手法: VisualizeItem/StoreNewItem 里
    //    先 SetBinding(true), OnPlayerEquip 在其后触发(PlayerStorage.cpp:2910 等), 此处再把
    //    灵魂绑定标志清掉。**仅覆盖装备路径**; 邮寄/交易/使用物品这几条 SetBinding(true) 路径
    //    无法拦截(如实记录为差异)。
    // ② 旧 Player.cpp:13408 sItemMod->ApplyHiddenItem(this, pItem, true)
    // ----------------------------------------------------------------------------------------------
    void OnPlayerEquip(Player* player, Item* it, uint8 /*bag*/, uint8 /*slot*/, bool /*update*/) override
    {
        if (!it)
            return;

        if (GetItemUnbinded(it->GetGUID().GetCounter()) && it->IsSoulBound())
        {
            it->SetBinding(false);
            it->SetState(ITEM_CHANGED, player);
        }

        sItemMod->ApplyHiddenItem(player, it, true);

        // 旧核心 Player.cpp:13678 / 13704 在 `Player::EquipItem` / `QuickEquipItem` 里调
        //   `sNoPatchItem->UpdateAuras(this)`(位置紧邻 sItemSet->UpdateSpell / sGS->UpdateGS)。
        //   新核心 `OnPlayerEquip` 由 PlayerStorage.cpp:2902/2910/2934 触发, 时机一致 ⇒ 直接落在这里。
        sNoPatchItem->UpdateAuras(player);
    }

    // 卸下: 旧 Player.cpp:13892 的对称调用
    void OnPlayerUnequip(Player* player, Item* it) override
    {
        if (it)
            sItemMod->ApplyHiddenItem(player, it, false);

        // 旧核心 Player.cpp:13826 在 `Player::RemoveItem` 的 `slot < EQUIPMENT_SLOT_END` 分支里
        //   调 `sNoPatchItem->UpdateAuras(this)`。新核心 `OnPlayerUnequip` 由 PlayerStorage.cpp:3751
        //   触发(位置: MoveItemFromInventory 的卸装分支), 与旧核心不完全同点但**同一次装备变化之后**。
        //   UpdateAuras 是幂等的(先 RemoveAura 全部, 再按当前装备重算), 因此位置差一拍无副作用。
        sNoPatchItem->UpdateAuras(player);
    }

    // ----------------------------------------------------------------------------------------------
    // 掉落: 无补丁物品的"地图挑战"掷点 (Create(Map*, Item*))
    //
    // 旧核心共三处调用, 时机全部在"物品已进背包之后":
    //   * Player.cpp:26330  玩家拾取(StoreLootItem 末尾, SendNewItem 之后)
    //   * Group.cpp:1392    NEED  roll 的 StoreNewItem 之后
    //   * Group.cpp:1460    GREED roll 的 StoreNewItem 之后
    // 新核心对应钩子(逐点核对, 位置一致):
    //   * OnPlayerLootItem(Player.cpp:13917, 紧跟 SendNewItem + UpdateLootAchievements)
    //   * OnPlayerGroupRollRewardItem(Group.cpp:1584 NEED / 1668 GREED)
    //
    // ⚠️ `Create(Map*, Item*)` 内部自带守卫: 已有状态、Class 不在 {武器, 护甲, 容器} 之列、
    //    地图/难度/挑战层无模板 —— 任一不满足即直接 return false, 因此挂在**每一次**掉落上
    //    是安全的, 与旧核心"每件掉落都调一次"完全一致。
    // ----------------------------------------------------------------------------------------------
    void OnPlayerLootItem(Player* player, Item* item, uint32 /*count*/, ObjectGuid /*lootguid*/) override
    {
        if (player && item)
            sNoPatchItem->Create(player->GetMap(), item);
    }

    void OnPlayerGroupRollRewardItem(Player* player, Item* item, uint32 /*count*/, RollVote /*voteType*/,
                                     Roll* /*roll*/) override
    {
        if (player && item)
            sNoPatchItem->Create(player->GetMap(), item);
    }

    // ----------------------------------------------------------------------------------------------
    // 每日上限: 物品**入包**即计数
    //
    // 旧核心在入库路径里调 `Player::CanStoreDayLimitItem()` —— 它顺带把 `PDayLimitItemMap[entry]`
    // 累加并落库。迁移后那个函数没有对应物, 于是「今日已获得」永远停在 0(只剩上限值在显示)。
    // 新核心的挂点: `Player::StoreNewItem()` 末尾的 `PLAYERHOOK_ON_STORE_NEW_ITEM`
    // (`src/server/game/Entities/Player/PlayerStorage.cpp:2656`)。
    //
    // 覆盖面: 走 `StoreNewItem` 的一切获得途径 —— GM `._add items` / `.additem`(`Player::AddItem`,
    //   `Player.cpp:16011`)、掉落、任务奖励、邮件领取、商人购买、Roll 到手 … 全部计入。
    //   登录读档走的是 `Player::StoreItem`(`_LoadInventory`), **不经过**本钩子 ⇒ 不会重复计数。
    //
    // ⚠️ 只计数、不拦截: 本钩子是 void, 拿不到否决权; 超上限仍可继续获得。
    //    要真正"卡住上限"需在核心加带 bool 返回的入包钩子(未做)。
    // ----------------------------------------------------------------------------------------------
    void OnPlayerStoreNewItem(Player* player, Item* item, uint32 count) override
    {
        if (!player || !item || !count)
            return;

        // 只对 `_物品_每日上限` 登记过的物品记账(未登记的写进去也不显示, 白占内存 + 白写库)
        if (DayLimitItemMap.find(item->GetEntry()) == DayLimitItemMap.end())
            return;

        sItemMod->AddDayLimitItemCount(player, item->GetEntry(), count);
    }

    // ----------------------------------------------------------------------------------------------
    // 每日上限: 拒绝入包 + 提示
    //
    // 挂点 = 核心 `Player::CanStoreItem()`(`PlayerStorage.cpp`) 里新增的 `OnPlayerCanStoreItem`:
    //   覆盖掉落 / 任务奖励 / 商人购买 / 邮件领取 / 交易 / GM `.additem` / 施法材料 …
    //   背包↔银行、背包内换位这类"自有物品移动"由核心侧按 owner 过滤放行, 不会误拦整理背包。
    //
    // ⚠️ 拒绝时核心统一返回 `EQUIP_ERR_CANT_CARRY_MORE_OF_THIS`, 客户端底部会冒一句
    //    "You can't carry any more of those items." —— 这里再补一条中文彩色提示, 说明是每日上限。
    // ⚠️ `上限 == 0` 视为**不限**(与客户端 tooltip 仅在上限非 0 时才显示「每日上限」一致)。
    // ⚠️ 判定用 `limit - has` 而不是 `has + count <= limit`, 避免 uint32 溢出。
    // ----------------------------------------------------------------------------------------------
    [[nodiscard]] bool OnPlayerCanStoreItem(Player* player, uint32 entry, uint32 count) override
    {
        if (!player || !count)
            return true;

        auto itr = DayLimitItemMap.find(entry);
        if (itr == DayLimitItemMap.end())
            return true;

        uint32 const limit = itr->second;
        if (!limit)
            return true;

        uint32 const has = sItemMod->GetDayLimitItemCount(player, entry);
        if (has <= limit && count <= limit - has)
            return true;

        uint32 const shown = has > limit ? limit : has;

        // 节流: 同一次获得会被核心连续校验多个候选槽位(掉落会试 指定格 → 背包任意格 → 任意格),
        // 不节流同一句提示会刷 2~3 遍。800ms 足够覆盖一次获得的所有候选校验, 又不影响连续两次操作。
        ItemModPlayerState* state = GetItemModState(player, true);
        uint32 const now = getMSTime();
        if (state)
        {
            uint32& lastMs = state->dayLimitMsgMs[entry];
            if (lastMs && getMSTimeDiff(lastMs, now) < 800)
                return false;

            lastMs = now;
        }

        ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);

        if (proto)
            ChatHandler(player->GetSession()).PSendSysMessage(
                "|cFFFF0000「{}」今日获取已达上限 |cFFFFCC00{}/{}|r", proto->Name1, shown, limit);
        else
            ChatHandler(player->GetSession()).PSendSysMessage(
                "|cFFFF0000物品 {} 今日获取已达上限 |cFFFFCC00{}/{}|r", entry, shown, limit);

        return false;
    }

    // ----------------------------------------------------------------------------------------------
    // 开箱: 该地图(按 难度 + 挑战层)登记在 `_物品_无补丁地图` 里时禁止直接开箱
    //
    // 旧核心 SpellHandler.cpp:331-338:
    //     if (!sNoPatchItem->CanOpenItem(pUser))
    //     {
    //         pUser->SendEquipError(EQUIP_ERR_CANT_DO_RIGHT_NOW, item, NULL);
    //         pUser->SendLootError(item->GetGUID(), LOOT_ERROR_DIDNT_KILL);
    //         return;
    //     }
    // 新核心 SpellHandler.cpp:271: `if (sScriptMgr->OnPlayerBeforeOpenItem(pUser, item)) { ...开箱... }`
    //   ⇒ 钩子返回 false 等价于旧核心的 `return`(核心既不发包也不开箱),
    //     所以**两个错误包必须由本钩子自己发**, 与旧核心逐句一致。
    // ----------------------------------------------------------------------------------------------
    bool OnPlayerBeforeOpenItem(Player* player, Item* item) override
    {
        if (!player || !item)
            return true;

        if (sNoPatchItem->CanOpenItem(player))
            return true;

        player->SendEquipError(EQUIP_ERR_CANT_DO_RIGHT_NOW, item, nullptr);
        player->SendLootError(item->GetGUID(), LOOT_ERROR_DIDNT_KILL);
        return false;
    }

    // ----------------------------------------------------------------------------------------------
    // 能否装备: ①幻化标记物品禁止穿戴 ②`_物品_当装备时` 需求校验与扣除
    // 旧 Player.cpp:12692-12710
    //
    // 注意: 钩子返回 false 时, 调用方 PlayerStorage.cpp:1887 会直接 return
    //       EQUIP_ERR_CANT_DO_RIGHT_NOW, 由更外层负责发错误包 —— 此处**不要**自己发。
    // ----------------------------------------------------------------------------------------------
    bool OnPlayerCanEquipItem(Player* player, uint8 /*slot*/, uint16& /*dest*/, Item* pItem,
                              bool /*swap*/, bool not_loading) override
    {
        if (!player || !pItem)
            return true;

        ItemTemplate const* pProto = pItem->GetTemplate();
        if (!pProto)
            return true;

        // 旧核心: if (sItemMod->HasTransFlag(pItem)) return EQUIP_ERR_ITEM_CANT_BE_EQUIPPED;
        // 新核心钩子只能返回 bool, 外层统一给 EQUIP_ERR_CANT_DO_RIGHT_NOW —— 均为"不能装备"提示
        if (sItemMod->HasTransFlag(pItem))
            return false;

        // 旧核心: uint32 reqId = sItemMod->GetEquipInfo(pProto->ItemId);
        //         if (reqId > 0 && not_loading) { if (!sReq->Check(this, reqId)) return EQUIP_ERR_CANT_DO_RIGHT_NOW;
        //                                          sReq->Des(this, reqId); }
        uint32 reqId = sItemMod->GetEquipInfo(pProto->ItemId);
        if (reqId > 0 && not_loading)
        {
            if (!sReq->Check(player, reqId))
                return false;

            sReq->Des(player, reqId);
        }

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // 使用物品前的幻化守卫
    // 旧 SpellHandler.cpp:113-118: HasTransFlag ⇒ SendEquipError(EQUIP_ERR_CANT_DO_RIGHT_NOW) + return
    // 新核心钩子返回 false 时核心只是静默 return(Player.cpp:7578), 故此处自己补发错误包。
    // ----------------------------------------------------------------------------------------------
    bool OnPlayerCanCastItemUseSpell(Player* player, Item* item, SpellCastTargets const& /*targets*/,
                                     uint8 /*cast_count*/, uint32 /*glyphIndex*/) override
    {
        if (!player || !item)
            return true;

        if (sItemMod->HasTransFlag(item))
        {
            player->SendEquipError(EQUIP_ERR_CANT_DO_RIGHT_NOW, item, nullptr);
            return false;
        }

        return true;
    }

    // ----------------------------------------------------------------------------------------------
    // 卖出守卫
    // 旧 ItemHandler.cpp:731-736。新核心在钩子返回 false 时发的正是
    // SendSellError(SELL_ERR_CANT_SELL_ITEM, creature, itemguid, 0) —— 与旧核心完全一致。
    // ----------------------------------------------------------------------------------------------
    bool OnPlayerCanSellItem(Player* /*player*/, Item* item, Creature* /*creature*/) override
    {
        if (!item)
            return true;

        return !sItemMod->HasTransFlag(item);
    }

    // ----------------------------------------------------------------------------------------------
    // 商人买入前置: `_物品_当购买时` / `_物品_商人购买` 的需求校验
    // 旧 ItemHandler.cpp:941/976 —— 命中需求模板则弹确认框, 否则直接买入。
    //
    // 新核心的接入点 (Player.cpp:10882) 明确支持"自定义购买流程":
    //     sScriptMgr->OnPlayerBeforeBuyItemFromVendor(this, vendorguid, vendorslot, item, count, bag, slot);
    //     if (item == 0) return true;   // 钩子把 item 置 0 即取消本次购买
    // 因此这里: 需求不满足 ⇒ item = 0 取消; 满足 ⇒ 放行, 由 AfterStoreOrEquipNewItem 扣需求。
    // (确认交互的折叠见顶部 [C])
    // ----------------------------------------------------------------------------------------------
    void OnPlayerBeforeBuyItemFromVendor(Player* player, ObjectGuid vendorguid, uint32 vendorslot,
                                         uint32& item, uint8 count, uint8 /*bag*/, uint8 /*slot*/) override
    {
        if (!player || !item)
            return;

        // 旧核心用 GUID_ENPART(vendorguid)(= 生物 entry) 作为 vendor 键, 与列表封包一致
        uint32 reqId = sItemMod->GetBuyReqId(item, vendorguid.GetEntry(), uint8(vendorslot + 1));
        if (!reqId || !sReq->IsExist(reqId))
            return;

        // 失败时 Check 会自行下发需求提示; 无论如何都要取消本次购买(与旧核心"先弹框"等价)
        if (!sReq->Check(player, reqId, count))
            item = 0;
    }

    // ----------------------------------------------------------------------------------------------
    // 买入成功后扣除需求
    // 旧核心在确认回调里做 sReq->Des; 新核心无该回调, 改在"确实买到手之后"扣, 更安全
    // (若在 Before 钩子里扣, 玩家钱不够导致购买失败时会白扣)。
    // ----------------------------------------------------------------------------------------------
    void OnPlayerAfterStoreOrEquipNewItem(Player* player, uint32 vendorslot, Item* item, uint8 count,
                                          uint8 /*bag*/, uint8 /*slot*/, ItemTemplate const* pProto,
                                          Creature* pVendor, VendorItem const* /*crItem*/, bool /*bStore*/) override
    {
        if (!player || !item || !pProto || !pVendor)
            return;

        uint32 reqId = sItemMod->GetBuyReqId(pProto->ItemId, pVendor->GetEntry(), uint8(vendorslot + 1));
        if (reqId && sReq->IsExist(reqId))
            sReq->Des(player, reqId, count);
    }
};

// ==================================================================================================
// 世界侧: 数据加载 + 每日上限重置
// ==================================================================================================
class ZhItemsItemMod_WorldScript : public WorldScript
{
public:
    ZhItemsItemMod_WorldScript() : WorldScript("ZhItemsItemMod_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD,          // 批 5: 手工 `.reload config`
        WORLDHOOK_ON_UPDATE
    }) { }

    // 旧核心 DataLoader.cpp:210 sItemMod->Load(); :269 sItemMod->InitUIItemEntryData();
    // (序位 19 时这两行临时挂在 ZhItemsRandomEnchant_WorldScript 上, 现迁回本模块)
    void OnLoadCustomDatabaseTable() override
    {
        sItemMod->Load();
        sItemMod->InitUIItemEntryData();

        // ★ B6(2026-09-20): 把"物品当售卖时"的查询口交给 base 的中立接缝。
        //   旧核心 `SellReward.cpp:23/59` 是**直接** `sItemMod->GetSaleInfo(...)`, 但迁移后
        //   `modules/` 禁止"领域→领域"include(唯一例外 chars→items, 见 §8.2) ⇒ 由**持有者**
        //   (本模块, `ItemSaleVec` 的装载方)注册实现, mod-zh-economy 的 SellReward(序位 48)
        //   通过 `sCF->GetItemSaleInfo(...)` 调用。说明见 `CommonFunc.h` 上方 (7)。
        //   未注册时消费方拿到"没有配置售卖奖励", 与"表里没有这一行"同效。
        sCF->RegisterItemSaleInfoProvider(
            [](uint32 entry, uint32& rewId, uint32& rewChance, std::string& command)
            {
                sItemMod->GetSaleInfo(entry, rewId, rewChance, command);
            });

        // ⚠️ 批 2/批 3: `EnchantGroupVec` / `CreateEnchantVec` / `UpgradeVec` 已收进 `ItemMod.cpp`
        //   匿名命名空间(跨不了文件) ⇒ 这里也走公开访问器(同线程, 装载后立即读, 无竞争)。
        LOG_INFO("modules.mod-zh-items",
                 "ItemMod: 物品改造数据已装载 (自带附魔 {} 组 / 升级附魔 {} 条 / 自带附魔配置 {} 条).",
                 ItemMod::GetEnchantGroupTable().size(), ItemMod::GetUpgradeTable().size(),
                 ItemMod::GetCreateEnchantTable().size());
    }

    // ★ 2026-09-28(批 5) —— **已补** `OnAfterConfigLoad(bool reload)`: 手工 `.reload config` 生效。
    //   本序位原先"刻意不补"(两条独立理由), 现两条各自处置完毕:
    //     ① **线程安全** —— 已由批 1–4 的 **RCU-lite 双缓冲**消除。`ItemMod::Load()` 会 `clear()`
    //        并重填的容器里, 13 张"确有地图线程读者"的(读者含 `MISCHOOK_ON_ITEM_CREATE` /
    //        `PLAYERHOOK_CAN_EQUIP_ITEM` / `PLAYERHOOK_CAN_CAST_ITEM_USE_SPELL` /
    //        `MISCHOOK_ON_AFTER_LOOT_TEMPLATE_PROCESS` / `spell_item_mod`)全部改为
    //        "先填满私有表 → 最后一步 `store(release)` 发布 → 旧表交墓地(永不释放)",
    //        读者侧零阻塞、零调用方改动(各函数开头一行局部名遮蔽)。
    //        余下 12 张经**逐个调用点**核实为"死代码读者 / 恒空 / 运行期缓存 / 只在世界线程读"
    //        ⇒ 就地 `clear()` + 重填即安全(与 base 对 `Switch` 的处置同源)。
    //     ② **`InitUIItemEntryData()` 不可重跑** —— ★ 2026-09-28 复核后**推翻**该判断:
    //        它**不是**注册类写入, 只是把若干只读表聚合成 `UIItemEntryMap`(`clear()` + 逐条重建,
    //        幂等), 全程不碰任何单例注册表。而它的唯一读者 `ItemMod::SendItemEntryData()` 只由
    //        上行 `GC_C_ITEMENTRY` 到达, 宿主 opcode `CMSG_MESSAGECHAT`
    //        (`Protocol/Opcodes.cpp:280`)是 **`PROCESS_THREADUNSAFE`**(只世界线程)
    //        ⇒ 与 `.reload config` **同线程** ⇒ 属"补 reload 四种形态"的**形态①**(最省),
    //        就地重建即安全, 无需双缓冲、无需加锁。纳入后重载即可让物品详情面板反映新表。
    //   ⚠️ 仍**不得**纳入 reload 分支的只有 `sCF->RegisterItemSaleInfoProvider(...)` —— 它才是
    //      真正的"注册进单例接缝"动作, 重跑 = 重复注册(同 `RegisterProviders()` 纪律)。
    //   ⚠️ `if (reload)` 守卫**必需**: 启动时 `OnAfterConfigLoad`(`World.cpp:297`)早于
    //      `OnLoadCustomDatabaseTable`(`:376`) ⇒ 无守卫会与下方重复装载, 且那时自定义表尚未就绪。
    //   ⚠️ 顺序**必须** `Load()` → `InitUIItemEntryData()`: 后者读前者的 6 张双缓冲表。
    void OnAfterConfigLoad(bool reload) override
    {
        if (!reload)
            return;

        sItemMod->Load();
        sItemMod->InitUIItemEntryData();
    }

    // 每日上限重置
    // 旧核心是在 World::ResetDailyQuests() 里直接调用 sItemMod->ResetDayLimitItem() (World.cpp:3072)。
    // 新核心没有"每日重置"钩子, 因此改为监听 sWorld->GetNextDailyQuestsResetTime() 的变化:
    //   - 该值只在 World::ResetDailyQuests() 内被改写;
    //   - World::Update 中的重置判断(World.cpp:1157)早于 OnWorldUpdate(World.cpp:1332),
    //     所以 OnUpdate 里一旦看到该值变化, 就等价于"刚刚发生过一次每日重置"。
    // 首次进入只记录基线, 不触发(避免开服瞬间清空当天已获得的计数)。
    void OnUpdate(uint32 /*diff*/) override
    {
        Seconds const nextReset = sWorld->GetNextDailyQuestsResetTime();

        if (!m_resetBaselineTaken)
        {
            m_resetBaselineTaken = true;
            m_lastNextReset      = nextReset;
            return;
        }

        if (nextReset != m_lastNextReset)
        {
            m_lastNextReset = nextReset;
            sItemMod->ResetDayLimitItem();
        }
    }

private:
    bool    m_resetBaselineTaken{ false };
    Seconds m_lastNextReset{};
};

// ==================================================================================================
// 挂载
// ==================================================================================================
void AddSC_zh_items_itemmod()
{
    RegisterSpellScript(spell_item_mod);

    new ZhItemsItemMod_MiscScript();
    new ZhItemsItemMod_ItemUseScript();
    new ZhItemsItemMod_PlayerScript();
    new ZhItemsItemMod_WorldScript();

    // 旧 `GCAddon.cpp:370-373` 的 `GC_C_ITEMENTRY` 分支, 逐字等价:
    //   `sGCAddon->SendItemEntryData(player, atoi(SplitStr(msg, 1).c_str())); return true;`
    //
    // ⚠️ 旧核心那是 if/else 长链里的一个分支; 新框架改为**按 opcode 精确分发**
    //    (`GCAddon::OnRecv` → `m_handlers.find(opcode)`), 语义等价 —— 旧 `IsOpcode` 本身就是
    //    `strcmp(opcode, _opcode) == 0`(旧 `GCAddon.cpp:54-57`)。
    // ⚠️ 数据源 `UIItemEntryMap` 属**本模块**(旧核心把数据放在 ItemMod、函数却放在 GCAddon)
    //    ⇒ 处理函数随之迁到数据持有者这边(`ItemMod::SendItemEntryData`), 只在此处接线;
    //    否则 GCAddon 要反向 include 领域头文件 = 新的"领域→领域"include。
    // ⚠️ 客户端可控(entry 由 addon 传), 但**无越界风险**: `SplitStr` 越界时回落到第 0 个词、
    //    段数不足时返回空串 ⇒ `atoi("") = 0` ⇒ 查不到 `entry == 0` 的条目 ⇒ **不发包**。
    //    即"任意入参最多只是查一次 `unordered_map`"。
    sGCAddon->RegisterHandler("GC_C_ITEMENTRY", [](Player* player, std::string const& msg) -> bool
    {
        sItemMod->SendItemEntryData(player, uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str())));
        return true;
    }, "物品详情");

    // 每日上限计数的**全量**下发(客户端登录后发 GC_C_RELOAD, 或界面重载时)。
    // ⚠️ 客户端不清表, 只逐个 key 覆盖(`Ghost_FetchData_DayLimitData`, GhostItem.lua:47):
    //    没发的条目保持旧值, 而不是回落成 0 ⇒ 每日重置必须显式补一轮 0(见 ResetDayLimitItem)。
    //    上限值(分母)不走这个包 —— 它在 `GC_S_ITEMENTRY` 第 4 段(`ItemMod.cpp:1547`)。
    sGCAddon->RegisterDataSender("DAYLIMIT", [](Player* player)
    {
        sItemMod->SendDayLimitData(player);
    });
}
