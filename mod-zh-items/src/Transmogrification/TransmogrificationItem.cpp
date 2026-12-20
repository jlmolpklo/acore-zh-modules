#include "Transmogrification.h"

#include <cstdlib>
#include <string>
#include <unordered_map>

#include "Chat.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "DataLoader.h"
#include "ItemTemplate.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Requirement.h"
#include "ScriptedGossip.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 购买幻化物品 NPC (creature_template.ScriptName = 'TRANS_ITEM_NPC')
//
// 迁移要点:
//   1) 旧核心 sGCAddon->GetTransReqId(entry) -> 直接读 mod-zh-base DataLoader 自管的
//      BuyTransItemMap (来源世界表 `_物品_购买幻化`: 物品ID, 需求模板ID);
//   2) 旧核心 Player::trans_item / trans_reqId 自定义字段 -> 本文件内的待确认状态表;
//   3) 旧核心用 CommonFunc::DoAciotnAfterAccept(menuId=999) 接住"假 gossip 面板"的确认事件,
//      该分派点是旧核心对 MiscHandler 的核心改动。新核心的 HandleGossipSelectOptionOpcode 在
//      任何脚本分派之前有三道硬校验:
//        a) PlayerTalkClass->GetGossipMenu().GetItem(gossipListId) 必须存在;
//        b) GetSenderGUID() 必须等于客户端上报的 guid;
//        c) guid 为玩家自身时, menuId 必须等于 PlayerTalkClass 记录中的 menuId。
//      假面板是裸封包, 不写入 PlayerTalkClass, 因此 menuId=999 的钩子在新核心下永远不会触发。
//      迁移方案: 改为在 NPC 自身的真实 gossip 菜单上做两步确认 —— 输入编号后重建菜单, 用
//      popupText 承载确认文案, 玩家确认后由 CreatureScript::OnGossipSelect 接住。全程零核心改动。
// ==================================================================================================
namespace
{
    // gossip 动作号, 与 NPC 菜单项一一对应
    enum TransBuyAction : uint32
    {
        TRANS_BUY_ACTION_INPUT   = GOSSIP_ACTION_INFO_DEF,      // 1000: 输入物品编号(带文本输入框)
        TRANS_BUY_ACTION_CONFIRM = GOSSIP_ACTION_INFO_DEF + 1,  // 1001: 确认购买
        TRANS_BUY_ACTION_CANCEL  = GOSSIP_ACTION_INFO_DEF + 2,  // 1002: 取消
    };

    struct PendingTransBuy
    {
        uint32 itemEntry{ 0 };
        uint32 reqId{ 0 };
    };

    // pGUID -> 待确认购买
    std::unordered_map<ObjectGuid, PendingTransBuy> g_pendingTransBuy;

    // 与旧 GCAddon::GetTransReqId 一致: 查不到该物品时回退到 key=0 的默认需求模板
    uint32 GetTransReqId(uint32 itemId)
    {
        // ★ 热重载: 走 base 的访问器取"当前表"引用
        //   (旧的 `extern BuyTransItemMap` 已改为 `DataLoader` 内的"原子换指针 + 墓地"双缓冲)。
        auto const& BuyTransItemMap = DataLoader::GetBuyTransItemMap();

        auto itr = BuyTransItemMap.find(itemId);
        if (itr != BuyTransItemMap.end())
            return itr->second;

        itr = BuyTransItemMap.find(0);
        if (itr != BuyTransItemMap.end())
            return itr->second;

        return 0;
    }
}

class ZhItemsTransBuyNpc : public CreatureScript
{
public:
    ZhItemsTransBuyNpc() : CreatureScript("TRANS_ITEM_NPC") { }

    bool OnGossipHello(Player* player, Creature* creature) override
    {
        ClearGossipMenuFor(player);
        // coded=true -> 客户端弹出文本输入框(与旧核心 ADD_GOSSIP_ITEM_EXTENDED 的 coded 参数一致)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "输入物品编号",
            GOSSIP_SENDER_MAIN, TRANS_BUY_ACTION_INPUT, "", 0, true);
        SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
        return true;
    }

    bool OnGossipSelectCode(Player* player, Creature* creature, uint32 /*sender*/,
                            uint32 /*action*/, char const* code) override
    {
        ClearGossipMenuFor(player);

        if (!code || !*code)
            return false;

        uint32 entry = uint32(std::atoi(code));

        ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);
        // 与旧核心一致: 物品不存在或超出可幻化物品范围
        if (!proto || entry > 56806)
        {
            ChatHandler(player->GetSession()).SendNotification("该物品不存在, 请输入正确物品ID！");
            return false;
        }

        if (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON)
        {
            ChatHandler(player->GetSession()).SendNotification("该物品不能用于幻化, 请输入正确物品ID！");
            return false;
        }

        uint32 reqId = GetTransReqId(entry);
        g_pendingTransBuy[player->GetGUID()] = PendingTransBuy{ entry, reqId };

        // 需求提示走聊天框(保证可见), 弹窗只放简短确认语
        std::string notice = sReq->Notice(player, reqId, "购买幻化物品\n", sCF->GetItemLink(entry));
        if (!notice.empty())
            ChatHandler(player->GetSession()).SendNotification(notice);

        // 重建为确认菜单: 确认项带 popupText, 客户端会先弹确认框再回报选择
        AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG, "确认购买",
            GOSSIP_SENDER_MAIN, TRANS_BUY_ACTION_CONFIRM, "确认购买该幻化物品？", 0, false);
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "取消",
            GOSSIP_SENDER_MAIN, TRANS_BUY_ACTION_CANCEL);
        SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* /*creature*/, uint32 /*sender*/, uint32 action) override
    {
        if (action != TRANS_BUY_ACTION_CONFIRM && action != TRANS_BUY_ACTION_CANCEL)
            return false;

        ObjectGuid playerGUID = player->GetGUID();
        auto itr = g_pendingTransBuy.find(playerGUID);

        // 取消 或 没有待确认状态: 直接关菜单
        if (action == TRANS_BUY_ACTION_CANCEL || itr == g_pendingTransBuy.end())
        {
            g_pendingTransBuy.erase(playerGUID);
            ClearGossipMenuFor(player);
            CloseGossipMenuFor(player);
            return true;
        }

        PendingTransBuy pending = itr->second;
        g_pendingTransBuy.erase(itr);

        ClearGossipMenuFor(player);
        CloseGossipMenuFor(player);

        if (!sReq->Check(player, pending.reqId))
            return true;

        if (player->AddItem(pending.itemEntry, 1))
            sReq->Des(player, pending.reqId);
        else
            ChatHandler(player->GetSession()).SendNotification("背包已满");

        return true;
    }
};

// 仅负责清理待确认状态, 避免玩家离线后残留
class ZhItemsTransBuyPlayerScript : public PlayerScript
{
public:
    ZhItemsTransBuyPlayerScript() : PlayerScript("ZhItemsTransBuyPlayerScript", {
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerLogout(Player* player) override
    {
        g_pendingTransBuy.erase(player->GetGUID());
    }
};

void AddSC_zh_items_transmogitem()
{
    new ZhItemsTransBuyNpc();
    new ZhItemsTransBuyPlayerScript();
}
