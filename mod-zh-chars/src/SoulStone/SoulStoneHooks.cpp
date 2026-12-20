#include "SoulStone.h"

#include <string>
#include <vector>

#include "Chat.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 34 SoulStone —— 钩子接入
//
// 旧调用点 -> 新钩子 对照表(全部为"侵入核心"型, 见 SoulStone.h 文件头):
//
//   旧位置                                    旧调用                          新落点
//   ----------------------------------------------------------------------------------------------
//   SoulStone.cpp:1655 SoulStoneWorldScript   OnAfterConfigLoad -> Load()     WorldScript
//                                                                             { WORLDHOOK_ON_AFTER_CONFIG_LOAD }
//   SoulStone.cpp:1361 SoulStonePlayerScript  OnLogin             -> 建/补数据  PlayerScript
//                                                                             { PLAYERHOOK_ON_LOGIN }
//   SoulStone.cpp:1415 SoulStonePlayerScript  OnGossipSelect      -> 镶嵌/拆卸  PlayerScript
//                                                                             { PLAYERHOOK_ON_GOSSIP_SELECT }
//   Player.cpp:20650  (核心内联调用)           SavePlayerAllDate(this)          PlayerScript
//                                                                             { PLAYERHOOK_ON_SAVE }
//   GCAddon.cpp:375-425  (核心 if-else 链)     5 个 SSC_* 分支                  sSoulStone->RegisterToGCAddon()
//   ----------------------------------------------------------------------------------------------
//
// 不接的:
//   - `SoulStonePlayerScript::OnPlayerChatAddon`(旧 :1366) —— 死代码, 新核心也没有该钩子;
//   - `SoulStone::ReLoad()`(旧 :121) —— 旧核心全仓无调用点, 不注册;
//   - GCAddon 数据段 —— 旧 SendAllData / SendDBData 里没有 SoulStone(客户端主动发 SSC_LIMIT 索取)。
// ==================================================================================================

// 旧 SoulStoneWorldScript(旧 :1655-1664):
//     void OnAfterConfigLoad(bool /*reload*/) { sSoulStone->Load(); }
class ZhCharsSoulStone_WorldScript : public WorldScript
{
public:
    ZhCharsSoulStone_WorldScript() : WorldScript("ZhCharsSoulStone_WorldScript",
        { WORLDHOOK_ON_AFTER_CONFIG_LOAD }) { }

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        sSoulStone->Load();
    }
};

// 旧 SoulStonePlayerScript(旧 :1361-1525)。
// ⚠️ 旧构造函数是 `PlayerScript("SoulStonePlayerScript")`(没传钩子集合 ⇒ 基类启用全部钩子)。
//    这里**显式列出**用到的 3 个 —— 显式列就必须列全, 漏一个会静默失效(见 features.txt)。
class ZhCharsSoulStone_PlayerScript : public PlayerScript
{
public:
    ZhCharsSoulStone_PlayerScript() : PlayerScript("ZhCharsSoulStone_PlayerScript",
        { PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_GOSSIP_SELECT, PLAYERHOOK_ON_SAVE }) { }

    // 旧 :1512 OnLogin —— 初始化魂玉信息。
    void OnPlayerLogin(Player* player) override
    {
        if (!sSoulStone->IsData(player))
        {
            sSoulStone->CreatePlayerDate(player);
        }
        else
        {
            sSoulStone->UpdatePlayerDate(player);
        }

        sSoulStone->setPlayerDataForPage(player);
    }

    // 旧 Player.cpp:20650 `sSoulStone->SavePlayerAllDate(this);`(Player::SaveToDB 末尾)。
    //
    // 两处差异, 都不影响结果:
    //   1) 位置: 新核心在 SaveToDB **开头**(PlayerStorage.cpp:7207), 旧核心在**末尾**。
    //      但 SavePlayerAllDate 写的是**世界库**(WorldDatabase), 而 SaveToDB 那个事务是
    //      **角色库**(CharacterDatabase) —— 两者互不参与对方的事务, 先后无关紧要。
    //   2) 守卫: 新核心是 `if (!create) sScriptMgr->OnPlayerSave(this);`。建号(create = true)
    //      时 map 里还没有该 guid 的任何行, SavePlayerAllDate 的循环本就空转
    //      ⇒ 有守卫与无守卫结果一致。
    void OnPlayerSave(Player* player) override
    {
        sSoulStone->SavePlayerAllDate(player);
    }

    // 旧 :1415 OnGossipSelect(Player*, uint32 menu_id, uint32 sender, uint32 action)
    // —— 新核心签名逐字相同, 只多了 `override`。
    void OnPlayerGossipSelect(Player* player, uint32 /*menu_id*/, uint32 sender, uint32 action) override
    {
        if (sender == GOSSIP_SENDER_SEC_SS)
        {
            if (action == GOSSIP_ACTION_SS + 1)
            {
                std::string msg = sSoulStone->GetPlayerMsg(player);
                LOG_DEBUG("modules.mod-zh-chars", "SoulStone gossip msg = {}", msg);

                sGCAddon->SendPacketTo(player, "SSS_XQ_FG", msg);

                std::vector<std::string> vec = sSoulStone->split(msg, "#");

                // 旧核心写 `vec[0] / vec[1] / vec[2]`; msg 可能是上一次交互留下的
                // (甚至为空), 直接下标会越界 —— 统一走 SoulStoneSplitUInt, 详见 SoulStone.h。
                uint32 page = SoulStoneSplitUInt(vec, 0);
                uint32 slot = SoulStoneSplitUInt(vec, 1);
                uint32 itemid = SoulStoneSplitUInt(vec, 2);

                sSoulStone->SavePlayerSlotToSTL(player, page, slot, itemid);

                sSoulStone->AddOrRemovePlayerBuff(player, itemid);

                player->DestroyItemCount(itemid, 1, true);

                if (sSoulStone->CanSetActi(player, page))
                {
                    sSoulStone->SetActi(player, page);
                }
            }

            if (action == GOSSIP_ACTION_SS + 2)
            {
                std::string msg = sSoulStone->GetPlayerMsg(player);

                sGCAddon->SendPacketTo(player, "SSS_XQ_FG", msg);

                std::vector<std::string> vec = sSoulStone->split(msg, "#");

                uint32 page = SoulStoneSplitUInt(vec, 0);
                uint32 slot = SoulStoneSplitUInt(vec, 1);
                uint32 itemid = SoulStoneSplitUInt(vec, 2);

                uint32 olditemid = sSoulStone->GetOldItemId(player, page, slot);

                sSoulStone->SavePlayerSlotToSTL(player, page, slot, itemid);

                sSoulStone->AddOrRemovePlayerBuff(player, itemid, olditemid, SS_FG);

                player->DestroyItemCount(itemid, 1, true);

                if (sSoulStone->CanSetActi(player, page))
                {
                    sSoulStone->SetActi(player, page);
                }
            }

            if (action == GOSSIP_ACTION_SS + 3)
            {
                std::string msg = sSoulStone->GetPlayerMsg(player);

                sGCAddon->SendPacketTo(player, "SSS_CX", msg);

                std::vector<std::string> vec = sSoulStone->split(msg, "#");

                uint32 page = SoulStoneSplitUInt(vec, 0);
                uint32 slot = SoulStoneSplitUInt(vec, 1);

                uint32 olditemid = sSoulStone->GetOldItemId(player, page, slot);

                sSoulStone->SavePlayerSlotToSTL(player, page, slot, 0);

                sSoulStone->AddOrRemovePlayerBuff(player, 0, olditemid, SS_CX);

                player->AddItem(olditemid, 1);

                if (sSoulStone->IsActi(player, page))
                {
                    sSoulStone->RemoveActi(player, page);
                }
            }
        }

        if (sender == GOSSIP_SENDER_SEC_SS_BUY)
        {
            if (action > GOSSIP_ACTION_SS_BUY)
            {
                uint32 page = action - GOSSIP_ACTION_SS_BUY;

                sSoulStone->PlayerBuyPage(player, page);
            }
        }
    }
};

void AddSC_zh_chars_soulstone()
{
    new ZhCharsSoulStone_WorldScript();
    new ZhCharsSoulStone_PlayerScript();

    // 旧 GCAddon.cpp:375-425 的 5 个 SSC_* 分支(替代旧核心的侵入式 if-else 链)
    sSoulStone->RegisterToGCAddon();
}
