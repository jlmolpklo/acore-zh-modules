#include "SoulStoneEx.h"

#include <string>
#include <vector>

#include "Chat.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 35 SoulStoneEx —— 钩子接入
//
// 旧调用点 -> 新钩子 对照表(全部为"侵入核心"型, 见 SoulStoneEx.h 文件头):
//
//   旧位置                                     旧调用                            新落点
//   ----------------------------------------------------------------------------------------------
//   SoulStoneEx.cpp:1592 SoulStoneExWorldScript  OnAfterConfigLoad -> Load()      WorldScript
//                                                                               { WORLDHOOK_ON_AFTER_CONFIG_LOAD }
//   SoulStoneEx.cpp:1577 SoulStoneExPlayerScript OnLogin            -> 建/补数据   PlayerScript
//                                                                               { PLAYERHOOK_ON_LOGIN }
//   SoulStoneEx.cpp:1480 SoulStoneExPlayerScript OnGossipSelect     -> 镶嵌/拆卸/买页 PlayerScript
//                                                                               { PLAYERHOOK_ON_GOSSIP_SELECT }
//   Player.cpp:20651  (核心内联调用)              SavePlayerAllDate(this)         PlayerScript
//                                                                               { PLAYERHOOK_ON_SAVE }
//   GCAddon.cpp:426-476  (核心 if-else 链)        5 个 SSCEX_* 分支                sSoulStoneEx->RegisterToGCAddon()
//   ----------------------------------------------------------------------------------------------
//
// 不接的:
//   - `SoulStoneExPlayerScript::OnPlayerChatAddon`(旧 :1431) —— 死代码, 新核心也没有该钩子;
//   - `SoulStoneEx::ReLoad()`(旧 :150) —— 旧核心全仓无调用点, 不注册;
//   - GCAddon 数据段 —— 旧 SendAllData / SendDBData 里没有魂玉扩展(客户端主动发 SSCEX_LIMIT 索取);
//   - **没有** WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE —— 旧核心不像序位 34 那样在
//     DataLoader 里调 Load(), 只有 OnAfterConfigLoad 一处(见 SoulStoneEx.h 文件头)。
//
// ⚠️ 与序位 34 的 gossip 交叉: 基础版与扩展版**共用同一组 sender 值**
//   (GOSSIP_SENDER_SEC_SS = 107000 / GOSSIP_SENDER_SEC_SS_BUY = 108000), 而两个类都注册为
//   PlayerScript ⇒ 同一次 gossip 点击会**先后进入两个 handler**。逐个核对下来只有一处串扰:
//
//     扩展版的"买页"菜单用 sender=108000 / action=111000+page。基础版的 handler 判的是
//     `sender == 108000 && action > 108000`(基础版的 GOSSIP_ACTION_SS_BUY = 108000)
//     ⇒ 也会命中, 并以 `page = action - 108000 = 3000 + page` 调 `sSoulStone->PlayerBuyPage`。
//     而基础版的 PlayerBuyPage 第一句就是 `if (page != GetPlayerMaxPage(player) + 1) return;`
//     (旧核心原为 `>`, 2026-09-18 修 (e) 时改的 —— 两种写法在这里都是"必然不相等")
//     ⇒ 3000+page 必然越界, 直接返回, **无任何副作用**。
//
//   反向不成立: 基础版的 action 是 108000+page(< 111000), 扩展版判的是 `action > 111000`,
//   故扩展版的 handler 对基础版的买页菜单不会命中。
//
//   这是**旧核心就有的既有行为**(旧核心两个 PlayerScript 同时注册), 如实保留, 不"优化"。
// ==================================================================================================

// 旧 SoulStoneExWorldScript(旧 :1592-1601):
//     void OnAfterConfigLoad(bool /*reload*/) { sSoulStoneEx->Load(); }
class ZhCharsSoulStoneEx_WorldScript : public WorldScript
{
public:
    ZhCharsSoulStoneEx_WorldScript() : WorldScript("ZhCharsSoulStoneEx_WorldScript",
        { WORLDHOOK_ON_AFTER_CONFIG_LOAD }) { }

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        sSoulStoneEx->Load();
    }
};

// 旧 SoulStoneExPlayerScript(旧 :1577-1589 / :1480-1575)。
// ⚠️ 旧构造函数是 `PlayerScript("SoulStonePlayerScript")` —— 不仅没传钩子集合(⇒ 基类启用全部
//    钩子), 连脚本名都与序位 34 的基础版**重复**。这里显式列出用到的 3 个钩子并改用独立名
//    "ZhCharsSoulStoneEx_PlayerScript"; 显式列就必须列全, 漏一个会静默失效(见 features.txt)。
class ZhCharsSoulStoneEx_PlayerScript : public PlayerScript
{
public:
    ZhCharsSoulStoneEx_PlayerScript() : PlayerScript("ZhCharsSoulStoneEx_PlayerScript",
        { PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_GOSSIP_SELECT, PLAYERHOOK_ON_SAVE }) { }

    // 旧 :1577 OnLogin —— 初始化魂玉扩展信息。
    // 与序位 34 的 OnLogin 不同: 这里**没有** setPlayerDataForPage 那一步(扩展版不下发
    // "页面槽位"数据, 由客户端发 SSCEX_LIMIT 主动索取)。照抄。
    void OnPlayerLogin(Player* player) override
    {
        if (!sSoulStoneEx->IsData(player))
        {
            sSoulStoneEx->CreatePlayerDate(player);
        }
        else
        {
            sSoulStoneEx->UpdatePlayerDate(player);
        }
    }

    // 旧 Player.cpp:20651 `sSoulStoneEx->SavePlayerAllDate(this);`(Player::SaveToDB 末尾,
    // 紧跟在序位 34 的那句之后)。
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
        sSoulStoneEx->SavePlayerAllDate(player);
    }

    // 旧 :1480 OnGossipSelect(Player*, uint32 menu_id, uint32 sender, uint32 action)
    // —— 新核心签名逐字相同, 只多了 `override`。
    void OnPlayerGossipSelect(Player* player, uint32 /*menu_id*/, uint32 sender, uint32 action) override
    {
        if (sender == GOSSIP_SENDER_SEC_SS)
        {
            if (action == GOSSIP_ACTION_SSEX + 1)
            {
                std::string msg = sSoulStoneEx->GetPlayerMsg(player);
                LOG_DEBUG("modules.mod-zh-chars", "SoulStoneEx gossip msg = {}", msg);

                sGCAddon->SendPacketTo(player, "SSSEX_XQ_FG", msg);

                std::vector<std::string> vec = sSoulStoneEx->split(msg, "#");

                // 旧核心写 `vec[0] / vec[1] / vec[2]`; msg 可能是上一次交互留下的
                // (甚至为空), 直接下标会越界 —— 统一走 SoulStoneSplitUInt, 详见 SoulStone.h。
                uint32 const page = SoulStoneSplitUInt(vec, 0);
                uint32 const slot = SoulStoneSplitUInt(vec, 1);
                uint32 const itemid = SoulStoneSplitUInt(vec, 2);

                sSoulStoneEx->SavePlayerSlotToSTL(player, page, slot, itemid);

                sSoulStoneEx->AddOrRemovePlayerBuff(player, itemid);

                player->DestroyItemCount(itemid, 1, true);

                if (sSoulStoneEx->CanSetActi(player, page))
                {
                    sSoulStoneEx->SetActi(player, page);
                }
            }

            if (action == GOSSIP_ACTION_SSEX + 2)
            {
                std::string msg = sSoulStoneEx->GetPlayerMsg(player);

                sGCAddon->SendPacketTo(player, "SSSEX_XQ_FG", msg);

                std::vector<std::string> vec = sSoulStoneEx->split(msg, "#");

                uint32 const page = SoulStoneSplitUInt(vec, 0);
                uint32 const slot = SoulStoneSplitUInt(vec, 1);
                uint32 const itemid = SoulStoneSplitUInt(vec, 2);

                uint32 const olditemid = sSoulStoneEx->GetOldItemId(player, page, slot);

                sSoulStoneEx->SavePlayerSlotToSTL(player, page, slot, itemid);

                sSoulStoneEx->AddOrRemovePlayerBuff(player, itemid, olditemid, SSEX_FG);

                player->DestroyItemCount(itemid, 1, true);

                if (sSoulStoneEx->CanSetActi(player, page))
                {
                    sSoulStoneEx->SetActi(player, page);
                }
            }

            if (action == GOSSIP_ACTION_SSEX + 3)
            {
                std::string msg = sSoulStoneEx->GetPlayerMsg(player);

                sGCAddon->SendPacketTo(player, "SSSEX_CX", msg);

                std::vector<std::string> vec = sSoulStoneEx->split(msg, "#");

                uint32 const page = SoulStoneSplitUInt(vec, 0);
                uint32 const slot = SoulStoneSplitUInt(vec, 1);

                uint32 const olditemid = sSoulStoneEx->GetOldItemId(player, page, slot);

                sSoulStoneEx->SavePlayerSlotToSTL(player, page, slot, 0);

                sSoulStoneEx->AddOrRemovePlayerBuff(player, 0, olditemid, SSEX_CX);

                player->AddItem(olditemid, 1);

                if (sSoulStoneEx->IsActi(player, page))
                {
                    sSoulStoneEx->RemoveActi(player, page);
                }
            }
        }

        if (sender == GOSSIP_SENDER_SEC_SS_BUY)
        {
            // 旧核心判的是 `action > GOSSIP_ACTION_SSEX_BUY`(不是 >=)。而菜单里的 action 恰好
            // 等于 111000 + page ⇒ page >= 1 时必成立。照抄。
            if (action > GOSSIP_ACTION_SSEX_BUY)
            {
                uint32 const page = action - GOSSIP_ACTION_SSEX_BUY;

                sSoulStoneEx->PlayerBuyPage(player, page);
            }
        }
    }
};

void AddSC_zh_chars_soulstoneex()
{
    new ZhCharsSoulStoneEx_WorldScript();
    new ZhCharsSoulStoneEx_PlayerScript();

    // 旧 GCAddon.cpp:426-476 的 5 个 SSCEX_* 分支(替代旧核心的侵入式 if-else 链)
    sSoulStoneEx->RegisterToGCAddon();
}
