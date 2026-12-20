#include "ExtraEquipment.h"

#include "Creature.h"
#include "Player.h"
#include "ScriptedGossip.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 双甲 NPC (creature_template.ScriptName = 'NPCExtraEquipment')
//
// 菜单结构 (与旧核心 NPCExtraEquipment 一致):
//   第一层 19 个装备位 -> sender = 槽位号, action = EXTRA_EQUIPMENT_NEXT_MENULIST(90004)
//   第二层 背包内可吸收物品 -> sender = 物品 GUID 低位, action = EXTRA_EQUIPMENT_UPDATE(90003)
//          分页 -> action = 90000(下页) / 90001(上页) / 90002(返回)
//
// 零核心改动说明: 这里全程使用 NPC 自身的真实 gossip 菜单, 由 CreatureScript 钩子接事件,
// 不使用旧核心 CommonFunc::SendAcceptOrCancel 那种"裸封包假面板 + menuId 核心分派"的做法
// (该分派点在新核心 HandleGossipSelectOptionOpcode 的三道硬校验下不会触发)。
// ==================================================================================================
class ZhItemsExtraEquipmentNpc : public CreatureScript
{
public:
    ZhItemsExtraEquipmentNpc() : CreatureScript("NPCExtraEquipment") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        ClearGossipMenuFor(player);
        sExtraEquipment->AddMenuList(player, creature);
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        ClearGossipMenuFor(player);

        switch (action)
        {
            case EXTRA_EQUIPMENT_NEXT_MENULIST:
                // sender 是槽位号; 进入某槽位时总是从第 0 页开始
                // 防御性校验: 菜单由服务端自建, sender 本应恒在 [0, EQUIPMENT_SLOT_END) 内
                if (sender >= EQUIPMENT_SLOT_END)
                    break;
                sExtraEquipment->AddNextMenuList(player, creature, EquipmentSlots(uint8(sender)), 0, true);
                break;
            case EXTRA_EQUIPMENT_NEXT_PAGE:
            case EXTRA_EQUIPMENT_PREV_PAGE:
            {
                // 这两个动作的 sender 是 GOSSIP_SENDER_MAIN, 拿不到槽位, 只能从模块状态里取
                ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player);
                if (!state)
                    break;

                uint32 page = state->page;
                if (action == EXTRA_EQUIPMENT_NEXT_PAGE)
                    page += 1;
                else
                    page = page > 0 ? page - 1 : 0;

                sExtraEquipment->AddNextMenuList(player, creature, EquipmentSlots(state->selectedSlot), page, false);
                break;
            }
            case EXTRA_EQUIPMENT_BACK:
                sExtraEquipment->AddMenuList(player, creature);
                break;
            case EXTRA_EQUIPMENT_UPDATE:
                sExtraEquipment->Action(player, creature, sender);
                break;
            default:
                break;
        }

        return true;
    }
};

// ==================================================================================================
// 玩家生命周期: 登录加载并施加, 登出摘除并清理状态
// ==================================================================================================
class ZhItemsExtraEquipment_PlayerScript : public PlayerScript
{
public:
    ZhItemsExtraEquipment_PlayerScript() : PlayerScript("ZhItemsExtraEquipment_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sExtraEquipment->LoadPlayerData(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sExtraEquipment->UnloadPlayerData(player);
    }
};

// ==================================================================================================
// 世界表加载 (旧核心挂在 Custom/DataLoader/DataLoader.cpp, 新架构改为模块自管)
// ==================================================================================================
class ZhItemsExtraEquipment_WorldScript : public WorldScript
{
public:
    ZhItemsExtraEquipment_WorldScript() : WorldScript("ZhItemsExtraEquipment_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sExtraEquipment->Load();
    }

    // ★★ 2026-09-28 补回 —— 旧核心把自定义表装载统一挂在
    //   `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad`(启动 + `.reload config` 都跑),
    //   本序位原先只挂启动钩子 ⇒ 相对旧核心**少了手工重载**。现已补齐。
    //   ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //     `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会把两张表白读一遍(打两遍 INFO)。
    //
    //   ★ 本序位**无需**双缓冲(与 combat 的 ZoneAura/CharMod/CreatureMod/PetMod 不同) ——
    //     依据 = **本模块的全部读者都在世界线程**, 与 `.reload config` 天然串行。
    //     读者清单与逐条出处见 `ExtraEquipment.cpp::Load()` 的函数头注释(含将来必须改双缓冲的前提条件)。
    //   ⚠️ 本类钩子列表**是显式的** ⇒ 不登记 `WORLDHOOK_ON_AFTER_CONFIG_LOAD` 就静默不触发。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sExtraEquipment->Load();
    }
};

void AddSC_zh_items_extraequipment()
{
    new ZhItemsExtraEquipmentNpc();
    new ZhItemsExtraEquipment_PlayerScript();
    new ZhItemsExtraEquipment_WorldScript();
}
