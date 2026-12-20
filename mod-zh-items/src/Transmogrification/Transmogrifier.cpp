#include "Transmogrification.h"

#include <sstream>

#include "Bag.h"
#include "Chat.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptedGossip.h"
#include "ScriptMgr.h"
#include "UpdateFields.h"
#include "World.h"

// ==================================================================================================
// 幻化 NPC (creature_template.ScriptName = 'Creature_Transmogrify')
//
// sender 取值约定(与旧核心一致):
//   EQUIPMENT_SLOT_START..END-1 : 选中部位后展示候选外观(action = 部位)
//   EQUIPMENT_SLOT_END          : 展示某部位的可幻化物品(action = 部位)
//   EQUIPMENT_SLOT_END + 1      : 返回主菜单
//   EQUIPMENT_SLOT_END + 2      : 清除全部幻化
//   EQUIPMENT_SLOT_END + 3      : 清除单件幻化(action = 部位)
//   EQUIPMENT_SLOT_END + 4      : 幻化套装管理菜单
//   EQUIPMENT_SLOT_END + 5      : 使用套装(action = 套装ID)
//   EQUIPMENT_SLOT_END + 6      : 查看套装(action = 套装ID)
//   EQUIPMENT_SLOT_END + 7      : 删除套装(action = 套装ID)
//   EQUIPMENT_SLOT_END + 8      : 保存套装
//   EQUIPMENT_SLOT_END + 9      : 幻化说明
//   EQUIPMENT_SLOT_END + 10     : 套装说明
//   其他                        : 执行幻化(sender = 部位, action = 源物品低GUID)
// ==================================================================================================
class ZhItemsTransmogNpc : public CreatureScript
{
public:
    ZhItemsTransmogNpc() : CreatureScript("Creature_Transmogrify") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        WorldSession* session = player->GetSession();

        if (sTransmogrification->GetEnableTransmogInfo())
            AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                "|TInterface/ICONS/INV_Misc_Book_11:30:30:-18:0|t 请选择需要幻化的部位",
                EQUIPMENT_SLOT_END + 9, 0);

        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        {
            if (char const* slotName = sTransmogrification->GetSlotName(slot))
            {
                Item* newItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
                uint32 entry = newItem ? sTransmogrification->GetFakeEntry(newItem->GetGUID()) : 0;
                std::string icon = entry
                    ? sTransmogrification->GetItemIcon(entry, 30, 30, -18, 0)
                    : sTransmogrification->GetSlotIcon(slot, 30, 30, -18, 0);
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG, icon + std::string(slotName), EQUIPMENT_SLOT_END, slot);
            }
        }

#ifdef PRESETS
        if (sTransmogrification->GetEnableSets())
            AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                "|TInterface/RAIDFRAME/UI-RAIDFRAME-MAINASSIST:30:30:-18:0|t 幻化管理",
                EQUIPMENT_SLOT_END + 4, 0);
#endif

        AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
            "|TInterface/ICONS/INV_Enchant_Disenchant:30:30:-18:0|t 清除所有幻化效果",
            EQUIPMENT_SLOT_END + 2, 0,
            "您确定要移除所有装备的幻化效果么？", 0, false);
        AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
            "|TInterface/PaperDollInfoFrame/UI-GearManager-Undo:30:30:-18:0|t 刷新菜单",
            EQUIPMENT_SLOT_END + 1, 0);

        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, creature->GetGUID());
        (void)session;
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        ClearGossipMenuFor(player);
        WorldSession* session = player->GetSession();

        switch (sender)
        {
            case EQUIPMENT_SLOT_END: // 展示某部位可用的幻化外观
                ShowTransmogItems(player, creature, uint8(action));
                break;

            case EQUIPMENT_SLOT_END + 1: // 返回主菜单
                OnGossipHello(player, creature);
                break;

            case EQUIPMENT_SLOT_END + 2: // 清除全部幻化
            {
                bool removed = false;
                CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
                for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
                {
                    if (Item* newItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                    {
                        if (!sTransmogrification->GetFakeEntry(newItem->GetGUID()))
                            continue;
                        sTransmogrification->DeleteFakeEntry(player, slot, newItem, trans);
                        removed = true;
                    }
                }

                if (removed)
                {
                    session->SendAreaTriggerMessage(LANG_ERR_UNTRANSMOG_OK);
                    CharacterDatabase.CommitTransaction(trans);
                }
                else
                    ChatHandler(session).SendNotification(LANG_ERR_UNTRANSMOG_NO_TRANSMOGS);

                OnGossipHello(player, creature);
                break;
            }

            case EQUIPMENT_SLOT_END + 3: // 清除单件幻化
            {
                if (Item* newItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, uint8(action)))
                {
                    if (sTransmogrification->GetFakeEntry(newItem->GetGUID()))
                    {
                        sTransmogrification->DeleteFakeEntry(player, uint8(action), newItem);
                        session->SendAreaTriggerMessage(LANG_ERR_UNTRANSMOG_OK);
                    }
                    else
                        ChatHandler(session).SendNotification(LANG_ERR_UNTRANSMOG_NO_TRANSMOGS);
                }
                OnGossipSelect(player, creature, EQUIPMENT_SLOT_END, action);
                break;
            }

#ifdef PRESETS
            case EQUIPMENT_SLOT_END + 4: // 幻化套装管理
            {
                if (!sTransmogrification->GetEnableSets())
                {
                    OnGossipHello(player, creature);
                    return true;
                }

                if (sTransmogrification->GetEnableSetInfo())
                    AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                        "|TInterface/ICONS/INV_Misc_Book_11:30:30:-18:0|t 把身上的幻化效果保存为套装",
                        EQUIPMENT_SLOT_END + 10, 0);

                for (auto const& [presetID, presetName] : sTransmogrification->presetByName[player->GetGUID()])
                    AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                        "|TInterface/ICONS/INV_Misc_Statue_02:30:30:-18:0|t" + presetName,
                        EQUIPMENT_SLOT_END + 6, presetID);

                if (sTransmogrification->presetByName[player->GetGUID()].size() < sTransmogrification->GetMaxSets())
                    AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                        "|TInterface/GuildBankFrame/UI-GuildBankFrame-NewTab:30:30:-18:0|t 保存套装",
                        EQUIPMENT_SLOT_END + 8, 0);

                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/ICONS/Ability_Spy:30:30:-18:0|t 返回", EQUIPMENT_SLOT_END + 1, 0);

                SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, creature->GetGUID());
                break;
            }

            case EQUIPMENT_SLOT_END + 5: // 使用套装
            {
                if (!sTransmogrification->GetEnableSets())
                {
                    OnGossipHello(player, creature);
                    return true;
                }
                for (auto const& [slot, entry] : sTransmogrification->presetByID[player->GetGUID()][action])
                    if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                        sTransmogrification->PresetTransmog(player, item, entry, slot);

                OnGossipSelect(player, creature, EQUIPMENT_SLOT_END + 6, action);
                break;
            }

            case EQUIPMENT_SLOT_END + 6: // 查看套装
            {
                if (!sTransmogrification->GetEnableSets())
                {
                    OnGossipHello(player, creature);
                    return true;
                }

                for (auto const& [slot, entry] : sTransmogrification->presetByID[player->GetGUID()][action])
                    AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                        sTransmogrification->GetItemIcon(entry, 30, 30, -18, 0) +
                        sTransmogrification->GetItemLink(entry, session), sender, action);

                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/ICONS/INV_Misc_Statue_02:30:30:-18:0|t 使用套装",
                    EQUIPMENT_SLOT_END + 5, action,
                    "使用后会让装备变得不可退回，不可交易。\n您确定要继续么？\n\n" +
                    sTransmogrification->presetByName[player->GetGUID()][action], 0, false);
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/PaperDollInfoFrame/UI-GearManager-LeaveItem-Opaque:30:30:-18:0|t 移除套装",
                    EQUIPMENT_SLOT_END + 7, action,
                    "你确定要删除已经保存的【" + sTransmogrification->presetByName[player->GetGUID()][action] + "】套装么？",
                    0, false);
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/ICONS/Ability_Spy:30:30:-18:0|t 返回", EQUIPMENT_SLOT_END + 4, 0);

                SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, creature->GetGUID());
                break;
            }

            case EQUIPMENT_SLOT_END + 7: // 删除套装
            {
                if (!sTransmogrification->GetEnableSets())
                {
                    OnGossipHello(player, creature);
                    return true;
                }

                CharacterDatabase.Execute("DELETE FROM _幻化套装 WHERE 角色GUID = {} AND 预设编号 = {}",
                    player->GetGUID().GetCounter(), action);
                sTransmogrification->presetByID[player->GetGUID()][action].clear();
                sTransmogrification->presetByID[player->GetGUID()].erase(uint8(action));
                sTransmogrification->presetByName[player->GetGUID()].erase(uint8(action));

                OnGossipSelect(player, creature, EQUIPMENT_SLOT_END + 4, 0);
                break;
            }

            case EQUIPMENT_SLOT_END + 8: // 保存套装(输入名称)
            {
                if (!sTransmogrification->GetEnableSets() ||
                    sTransmogrification->presetByName[player->GetGUID()].size() >= sTransmogrification->GetMaxSets())
                {
                    OnGossipHello(player, creature);
                    return true;
                }

                uint32 cost = 0;
                bool canSave = false;
                for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
                {
                    if (!sTransmogrification->GetSlotName(slot))
                        continue;

                    if (Item* newItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                    {
                        uint32 entry = sTransmogrification->GetFakeEntry(newItem->GetGUID());
                        if (!entry)
                            continue;

                        ItemTemplate const* temp = sObjectMgr->GetItemTemplate(entry);
                        if (!temp)
                            continue;

                        if (!sTransmogrification->SuitableForTransmogrification(player, temp))
                            continue;

                        cost += sTransmogrification->GetSpecialPrice(temp);
                        canSave = true;
                        AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                            sTransmogrification->GetItemIcon(entry, 30, 30, -18, 0) +
                            sTransmogrification->GetItemLink(entry, session), EQUIPMENT_SLOT_END + 8, 0);
                    }
                }

                if (canSave)
                    AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                        "|TInterface/GuildBankFrame/UI-GuildBankFrame-NewTab:30:30:-18:0|t 保存套装",
                        0, 0,
                        "请你设置要保存的套装的名字",
                        uint32(float(cost) * sTransmogrification->GetSetCostModifier()) +
                            uint32(sTransmogrification->GetSetCopperCost()), true);

                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/PaperDollInfoFrame/UI-GearManager-Undo:30:30:-18:0|t 刷新菜单", sender, action);
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/ICONS/Ability_Spy:30:30:-18:0|t 返回", EQUIPMENT_SLOT_END + 4, 0);

                SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, creature->GetGUID());
                break;
            }

            case EQUIPMENT_SLOT_END + 10: // 套装说明
            {
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/ICONS/Ability_Spy:30:30:-18:0|t 返回", EQUIPMENT_SLOT_END + 4, 0);
                SendGossipMenuFor(player, sTransmogrification->GetSetNpcText(), creature->GetGUID());
                break;
            }
#endif

            case EQUIPMENT_SLOT_END + 9: // 幻化说明
            {
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    "|TInterface/ICONS/Ability_Spy:30:30:-18:0|t 返回", EQUIPMENT_SLOT_END + 1, 0);
                SendGossipMenuFor(player, sTransmogrification->GetTransmogNpcText(), creature->GetGUID());
                break;
            }

            default: // 执行幻化: sender = 部位, action = 源物品低GUID
            {
                if (!sender && !action)
                {
                    OnGossipHello(player, creature);
                    return true;
                }

                TransmogTrinityStrings res = sTransmogrification->Transmogrify(
                    player, ObjectGuid(HighGuid::Item, 0, action), uint8(sender));

                if (res == LANG_ERR_TRANSMOG_OK)
                    session->SendAreaTriggerMessage(LANG_ERR_TRANSMOG_OK);
                else
                    ChatHandler(session).SendNotification(res);

                CloseGossipMenuFor(player);
                break;
            }
        }
        return true;
    }

#ifdef PRESETS
    bool OnGossipSelectCode(Player* player, Creature* creature, uint32 sender, uint32 action, char const* code) override
    {
        ClearGossipMenuFor(player);

        if (sender || action)
            return true; // 不应发生

        if (!sTransmogrification->GetEnableSets())
        {
            OnGossipHello(player, creature);
            return true;
        }

        std::string name(code ? code : "");
        if (name.find('"') != std::string::npos || name.find('\\') != std::string::npos)
            ChatHandler(player->GetSession()).SendNotification(LANG_PRESET_ERR_INVALID_NAME);
        else
        {
            for (uint8 presetID = 0; presetID < sTransmogrification->GetMaxSets(); ++presetID)
            {
                if (sTransmogrification->presetByName[player->GetGUID()].find(presetID) !=
                    sTransmogrification->presetByName[player->GetGUID()].end())
                    continue;

                int32 cost = 0;
                std::map<uint8, uint32> items;
                for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
                {
                    if (!sTransmogrification->GetSlotName(slot))
                        continue;

                    if (Item* newItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                    {
                        uint32 entry = sTransmogrification->GetFakeEntry(newItem->GetGUID());
                        if (!entry)
                            continue;

                        ItemTemplate const* temp = sObjectMgr->GetItemTemplate(entry);
                        if (!temp)
                            continue;

                        if (!sTransmogrification->SuitableForTransmogrification(player, temp))
                            continue;

                        cost += int32(sTransmogrification->GetSpecialPrice(temp));
                        items[slot] = entry;
                    }
                }

                if (items.empty())
                    break; // 没有任何已幻化部位可保存

                cost = int32(float(cost) * sTransmogrification->GetSetCostModifier()) +
                    sTransmogrification->GetSetCopperCost();

                if (!player->HasEnoughMoney(cost))
                {
                    ChatHandler(player->GetSession()).SendNotification(LANG_ERR_TRANSMOG_NOT_ENOUGH_MONEY);
                    break;
                }

                std::ostringstream ss;
                for (auto const& [slot, entry] : items)
                {
                    ss << uint32(slot) << ' ' << entry << ' ';
                    sTransmogrification->presetByID[player->GetGUID()][presetID][slot] = entry;
                }
                sTransmogrification->presetByName[player->GetGUID()][presetID] = name;

                CharacterDatabase.Execute(
                    "REPLACE INTO _幻化套装 (角色GUID, 预设编号, 预设名称, 预设数据) VALUES ({}, {}, \"{}\", \"{}\")",
                    player->GetGUID().GetCounter(), uint32(presetID), name, ss.str());

                if (cost)
                    player->ModifyMoney(-cost, false);

                break;
            }
        }

        CloseGossipMenuFor(player);
        return true;
    }
#endif

    void ShowTransmogItems(Player* player, Creature* creature, uint8 slot)
    {
        WorldSession* session = player->GetSession();
        Item* oldItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);

        if (oldItem)
        {
            uint32 limit = 0;
            uint32 price = sTransmogrification->GetSpecialPrice(oldItem->GetTemplate());
            price = uint32(float(price) * sTransmogrification->GetScaledCostModifier()) +
                uint32(sTransmogrification->GetCopperCost());

            std::ostringstream ss;
            ss << std::endl;
            if (sTransmogrification->GetRequireToken())
                ss << std::endl << std::endl << sTransmogrification->GetTokenAmount() << " x "
                   << sTransmogrification->GetItemLink(sTransmogrification->GetTokenEntry(), session);

            for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
            {
                if (limit > MAX_OPTIONS)
                    break;

                Item* newItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i);
                if (!newItem)
                    continue;
                if (!sTransmogrification->CanTransmogrifyItemWithItem(player, oldItem->GetTemplate(),
                                                                     newItem->GetTemplate()))
                    continue;
                if (sTransmogrification->GetFakeEntry(oldItem->GetGUID()) == newItem->GetEntry())
                    continue;

                ++limit;
                AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                    sTransmogrification->GetItemIcon(newItem->GetEntry(), 30, 30, -18, 0) +
                    sTransmogrification->GetItemLink(newItem, session),
                    slot, uint32(newItem->GetGUID().GetCounter()),
                    "用这件装备幻化以后将和你绑定，将不能交易！\n你要继续吗？\n\n" +
                    sTransmogrification->GetItemIcon(newItem->GetEntry(), 40, 40, -15, -10) +
                    sTransmogrification->GetItemLink(newItem, session) + ss.str(),
                    price, false);
            }

            for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
            {
                Bag* bag = player->GetBagByPos(i);
                if (!bag)
                    continue;

                for (uint32 j = 0; j < bag->GetBagSize(); ++j)
                {
                    if (limit > MAX_OPTIONS)
                        break;

                    Item* newItem = player->GetItemByPos(i, uint8(j));
                    if (!newItem)
                        continue;
                    if (!sTransmogrification->CanTransmogrifyItemWithItem(player, oldItem->GetTemplate(),
                                                                         newItem->GetTemplate()))
                        continue;
                    if (sTransmogrification->GetFakeEntry(oldItem->GetGUID()) == newItem->GetEntry())
                        continue;

                    ++limit;
                    AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
                        sTransmogrification->GetItemIcon(newItem->GetEntry(), 30, 30, -18, 0) +
                        sTransmogrification->GetItemLink(newItem, session),
                        slot, uint32(newItem->GetGUID().GetCounter()),
                        "用这件装备幻化以后将和你绑定，将不能交易！\n你要继续吗？\n\n" +
                        sTransmogrification->GetItemIcon(newItem->GetEntry(), 40, 40, -15, -10) +
                        sTransmogrification->GetItemLink(newItem, session) + ss.str(),
                        price, false);
                }
            }
        }

        AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
            "|TInterface/ICONS/INV_Enchant_Disenchant:30:30:-18:0|t 移除幻化效果",
            EQUIPMENT_SLOT_END + 3, slot, "你确定要移除这个部位的幻化效果么？", 0, false);
        AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
            "|TInterface/PaperDollInfoFrame/UI-GearManager-Undo:30:30:-18:0|t 刷新菜单",
            EQUIPMENT_SLOT_END, slot);
        AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG,
            "|TInterface/ICONS/Ability_Spy:30:30:-18:0|t 返回", EQUIPMENT_SLOT_END + 1, 0);

        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, creature->GetGUID());
    }
};

// ==================================================================================================
// 玩家脚本: 登录载入幻化数据 + 外观落地 + 登出清理
//
// 幻化外观生效的唯一机制:
//   Player::SetVisibleItemSlot 写完 PLAYER_VISIBLE_ITEM_1_ENTRYID 后回调本钩子,
//   这里用 FakeEntry 覆盖该字段, 客户端即显示幻化外观。
// ==================================================================================================
class ZhItemsTransmogPlayerScript : public PlayerScript
{
public:
    ZhItemsTransmogPlayerScript() : PlayerScript("ZhItemsTransmogPlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_AFTER_SET_VISIBLE_ITEM_SLOT
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sTransmogrification->LoadPlayerData(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sTransmogrification->OnPlayerLogout(player);
    }

    void OnPlayerAfterSetVisibleItemSlot(Player* player, uint8 slot, Item* item) override
    {
        if (!item || slot >= EQUIPMENT_SLOT_END)
            return;

        if (uint32 fakeEntry = sTransmogrification->GetFakeEntry(item->GetGUID()))
            player->SetUInt32Value(uint16(PLAYER_VISIBLE_ITEM_1_ENTRYID + (slot * 2)), fakeEntry);
    }
};

// ==================================================================================================
// 世界脚本: 配置装载 + 启动期脏数据清理
// ==================================================================================================
class ZhItemsTransmogWorldScript : public WorldScript
{
public:
    ZhItemsTransmogWorldScript() : WorldScript("ZhItemsTransmogWorldScript", {
        WORLDHOOK_ON_AFTER_CONFIG_LOAD,
        WORLDHOOK_ON_STARTUP
    }) { }

    void OnAfterConfigLoad(bool reload) override
    {
        sTransmogrification->LoadConfig(reload);
    }

    void OnStartup() override
    {
        sTransmogrification->LoadConfig(false);

        // 清理已被销毁物品 / 已删除角色的残留幻化记录(与旧核心一致)
        CharacterDatabase.Execute(
            "DELETE FROM _幻化 WHERE NOT EXISTS "
            "(SELECT 1 FROM item_instance WHERE item_instance.guid = _幻化.物品GUID)");

#ifdef PRESETS
        CharacterDatabase.Execute(
            "DELETE FROM _幻化套装 WHERE NOT EXISTS "
            "(SELECT 1 FROM characters WHERE characters.guid = _幻化套装.角色GUID)");
#endif

#ifdef PRESETS
        LOG_INFO("module.zhitems", "Transmogrification: 幻化模块已装载 (套装功能: {}).",
            sTransmogrification->GetEnableSets() ? "开启" : "关闭");
#else
        LOG_INFO("module.zhitems", "Transmogrification: 幻化模块已装载.");
#endif
    }
};

void AddSC_zh_items_transmog()
{
    new ZhItemsTransmogNpc();
    new ZhItemsTransmogPlayerScript();
    new ZhItemsTransmogWorldScript();
}
