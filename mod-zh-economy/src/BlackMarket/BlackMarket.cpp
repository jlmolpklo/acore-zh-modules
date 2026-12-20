#include "BlackMarket.h"

#include <string>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "StringFormat.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 黑市 (BlackMarket) —— B6 经济域, 序位 57
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/UI/BlackMarket/BlackMarket.cpp(106 行, 全部活着)
//
// 侵入面映射、线程模型(为什么**不**加锁)、已知差异见 BlackMarket.h 文件头;
// 三个外部入口 → 新核心落点见 BlackMarketHooks.cpp 文件头。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 装载 `_ui_blackmarket`。旧 `BlackMarket.cpp:8-27`。
//
// ⚠️ **列名拼写 `itmemId` 必须逐字保留** —— 线上真实列名就是少了一个 `e` 的错字
//    (旧核心 `BlackMarket.cpp:12` 的 SELECT 与 `:20` 的 `fields[1]` 都写 `itmemId`)。
//    按"可维护性"直觉改成 `itemId` 会直接 `Unknown column` ⇒ 装载静默变空表。
//
// ⚠️ 旧核心是 `do { ... } while (NextRow())` 遍历全表 + `push_back` ⇒ **保留重复行**;
//    `Update()` 匹配到第一个 `id` 就 `break` ⇒ 重复 id 的实际效果是"后面的行买不到"。
//    这里逐字保留(与序位 52 Gift / 54 MountVendor 同款 `push_back`, 与 51 的 `insert` 相反)。
//
// ⚠️ `enable` **不是**库里的列, 是装载时置 true 的内存态 ⇒ 每次 `Load()` 都会让全部条目
//    恢复可售(见 BlackMarket.h [已知差异] (c))。
// --------------------------------------------------------------------------------------------------
void BlackMarket::Load()
{
    m_entries.clear();

    QueryResult result = WorldDatabase.Query("SELECT id,itmemId,itemCount,reqId FROM _ui_blackmarket");
    if (!result)
    {
        LOG_WARN("modules.mod-zh-economy", "BlackMarket: `_ui_blackmarket` 为空或未导入 —— 黑市不可用");
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        BlackMarketTemplate temp;
        temp.id        = fields[0].Get<uint32>();
        temp.itemId    = fields[1].Get<uint32>();
        temp.itemCount = fields[2].Get<uint32>();
        temp.reqId     = fields[3].Get<uint32>();
        temp.enable    = true;

        m_entries.push_back(temp);
    } while (result->NextRow());
}

// --------------------------------------------------------------------------------------------------
// GM `._blackmarket on`。旧 `BlackMarket.cpp:29-39`。
//
// ⚠️ 旧核心**先 `Load()` 再广播** ⇒ 顺带把上一次 `off` 关掉的条目全部复活
//    (见 BlackMarket.h [已知差异] (c)), 这里逐字保留。
// --------------------------------------------------------------------------------------------------
void BlackMarket::Start()
{
    Load();

    SendDataToAll();

    // 旧 `sWorld->SendScreenMessage("[黑市]已经开放！")` —— 新核心没有该方法,
    // base 的 `CommonFunc::BroadcastScreenMessage` 是它的等价实现(同一句 BuildChatPacket
    // + 全服广播), 见 CommonFunc.h:262-273 的说明。
    sCF->BroadcastScreenMessage("[黑市]已经开放！");
}

// --------------------------------------------------------------------------------------------------
// GM `._blackmarket off`。旧 `BlackMarket.cpp:41-52`。
// 与 `Start()` 的差别: **不** `Load()`, 只把内存里的 `enable` 全部置 false。
// --------------------------------------------------------------------------------------------------
void BlackMarket::Stop()
{
    for (BlackMarketTemplate& entry : m_entries)
        entry.enable = false;

    SendDataToAll();

    sCF->BroadcastScreenMessage("[黑市]已经关闭！");
}

// --------------------------------------------------------------------------------------------------
// 上行 `GC_C_BUY_BLACKMARKET <id>`。旧 `BlackMarket.cpp:79-106`。
//
// 三个 `return` 分支与旧核心逐字一致(顺序也不能换):
//   ① 需求不满足 —— `sReq->Check` 失败时它自己已经提示过, 这里**静默 return**;
//   ② 条目已售罄 / 黑市已关闭 —— `ChatHandler::PSendSysMessage("你不能购买此物品！")`;
//   ③ 正常 —— `AddItem` 后 `enable = false` 并向全体补发该条。
// --------------------------------------------------------------------------------------------------
void BlackMarket::Update(Player* player, uint32 id)
{
    for (BlackMarketTemplate& entry : m_entries)
    {
        if (entry.id != id)
            continue;

        // 旧 `sReq->Check(player, iter->reqId)` —— 两个默认实参 `count = 1` / `notice = true`
        // 在旧新两版 `Req::Check` 上**完全一致**(旧 Requirement.h:55 / 新 Requirement.h:75)。
        if (!sReq->Check(player, entry.reqId))
            return;

        if (!entry.enable)
        {
            ChatHandler(player->GetSession()).PSendSysMessage("你不能购买此物品！");
            return;
        }

        // 旧 `player->AddItem(iter->itemId, iter->itemCount)` —— 返回值**不看**
        // (见 BlackMarket.h [已知差异] (b))。
        player->AddItem(entry.itemId, entry.itemCount);

        entry.enable = false;

        // 旧核心这里向全体在线玩家补发**这一条**的状态(`enable` 已变 false)。
        for (auto const& [accountId, session] : sWorldSessionMgr->GetAllSessions())
            if (Player* target = session->GetPlayer())
                SendData(target, entry.id, entry.itemId, entry.itemCount, entry.reqId, entry.enable);

        break;
    }
}

// --------------------------------------------------------------------------------------------------
// 下行 `GC_S_BLACKMARKET`。旧 `BlackMarket.cpp:54-77`。
// --------------------------------------------------------------------------------------------------

// 全量下发(登录补发 / `GC_C_RELOAD`)。旧 `BlackMarket.cpp:54-58`。
void BlackMarket::SendData(Player* player)
{
    for (BlackMarketTemplate const& entry : m_entries)
        SendData(player, entry.id, entry.itemId, entry.itemCount, entry.reqId, entry.enable);
}

// 单条下发。旧 `BlackMarket.cpp:60-77`。
//
// 报文格式逐字保留: 5 个数值以**单个空格**分隔, 末尾**没有**空格 ——
//     "<id> <itemId> <itemCount> <reqId> <0|1>"
// 客户端按空格切分 ⇒ 改动分隔符/尾空格会直接让客户端解析错位。
void BlackMarket::SendData(Player* player, uint32 id, uint32 itemId, uint32 itemCount, uint32 reqId, bool enable)
{
    // ⚠️ [死代码 · 不迁移] 旧核心这里还有一次:
    //        if (ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(itemId))
    //            player->GetSession()->SendPacket(&pProto->queryData);
    //    `ItemTemplate::queryData`(旧 `ItemTemplate.h:689`)在旧核心**从未被填充** ⇒ 发的是空包,
    //    客户端忽略; 新核心也没有该成员。与序位 51 LuckDraw 的 `SendData` 是同一处死代码,
    //    判据见 features.txt 序位 51 的"可复用判据 2"。
    sGCAddon->SendPacketTo(player, "GC_S_BLACKMARKET",
        Acore::StringFormat("{} {} {} {} {}", id, itemId, itemCount, reqId, enable ? 1 : 0));
}

// --------------------------------------------------------------------------------------------------
// 向全体在线玩家补发完整列表。
// 旧核心在 `Start()`(:33-36) / `Stop()`(:46-49) 里各写了一遍同样的 `SessionMap` 循环,
// 这里收敛成一个私有函数(三处语义完全一致: 只发给"已登录到角色"的会话)。
// --------------------------------------------------------------------------------------------------
void BlackMarket::SendDataToAll()
{
    for (auto const& [accountId, session] : sWorldSessionMgr->GetAllSessions())
        if (Player* target = session->GetPlayer())
            SendData(target);
}
