#include "ResetInstance.h"

#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Chat.h"
#include "DBCEnums.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GossipDef.h"
#include "InstanceSaveMgr.h"
#include "Log.h"
#include "MainFunc.h"
#include "Object.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "ScriptedGossip.h"
#include "WorldSession.h"

// ==================================================================================================
// 小工具: 取 DBC 本地化名字
// --------------------------------------------------------------------------------------------------
// 旧核心直接写 `text = mapEntry->name[4];`(第 4 号槽位 = zhCN)。DBCStorage 只填充**当前
// 客户端语言**那一号槽位, 其余为 nullptr ⇒ 若哪天在 enUS 数据上开服, `std::string(nullptr)`
// 是 UB(必崩)。这里退化成 name[0] 再退化成空串, 与"取不到名字就当没有这个副本"的旧行为一致
// (调用方本来就用 `text.empty()` 跳过)。
// ==================================================================================================
static char const* LocaleName(MapEntry const* entry)
{
    if (!entry)
        return "";

    if (entry->name[4])
        return entry->name[4];

    return entry->name[0] ? entry->name[0] : "";
}

uint8 ResetIns::GetDiff(uint32 action)
{
    return uint8(action >> 24);
}

uint32 ResetIns::GetMapId(uint32 action)
{
    return uint32(action & 0xFFFFFF);
}

uint32 ResetIns::ActionValue(uint8 diff, uint32 mapid)
{
    return uint32((uint32(diff) << 24) | (mapid & 0xFFFFFF));
}

void ResetIns::Load()
{
    // 旧 ResetInstance.cpp:24-25 的双分支:
    //     中文 `SELECT 地图ID,难度,需求模板ID from _副本_重置需求`
    //     英文 `SELECT mapid,diff,reqId from _instance_reset`
    // 线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 只读中文表, 列序与 .sql 建表逐字一致
    // (apps/verify_module.py 第 [6] 项双向核对)。英文表 `_instance_reset` 不迁移。
    std::vector<ResetInsTemplate> data;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `地图ID`, `难度`, `需求模板ID` FROM `_副本_重置需求`"))
    {
        do
        {
            Field* fields = result->Fetch();

            ResetInsTemplate temp;
            temp.mapid = fields[0].Get<uint32>();
            temp.diff  = fields[1].Get<uint8>();
            temp.reqId = fields[2].Get<uint32>();
            data.push_back(temp);
        } while (result->NextRow());
    }

    std::size_t loaded = 0;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);
        _vec = std::move(data);
        loaded = _vec.size();
    }

    LOG_INFO("server.loading", ">> 已装载副本重置需求(ResetInstance): {} 条。", loaded);
}

uint32 ResetIns::GetReqId(uint32 mapid, uint8 diff)
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    for (ResetInsTemplate const& itr : _vec)
        if (itr.mapid == mapid && itr.diff == diff)
            return itr.reqId;

    return 0;
}

std::string ResetIns::GetGossipText(uint32 mapid, uint8 diff)
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    for (ResetInsTemplate const& itr : _vec)
        if (itr.mapid == mapid && itr.diff == diff)
        {
            if (MapEntry const* mapEntry = sMapStore.LookupEntry(mapid))
            {
                std::string text = LocaleName(mapEntry);

                switch (diff)
                {
                    case 0:
                        // 旧核心此处有被注释掉的 `text += "[普通]";` —— 原样保留"普通不加后缀"。
                        break;
                    case 1:
                        text += mapEntry->IsRaid() ? "[25]" : "[5H]";
                        break;
                    case 2:
                        text += "[10H]";
                        break;
                    case 3:
                        text += "[25H]";
                        break;
                    default:
                        break;
                }

                return text;
            }
        }

    return "";
}

void ResetIns::AddGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    uint32 count = 0;

    for (uint8 i = 0; i < MAX_DIFFICULTY; ++i)
    {
        // 旧核心传 `player->GetGUIDLow()`(uint32); 新签名收 ObjectGuid。
        BoundInstancesMap const& m_boundInstances =
            sInstanceSaveMgr->PlayerGetBoundInstances(player->GetGUID(), Difficulty(i));

        for (BoundInstancesMap::const_iterator itr = m_boundInstances.begin();
             itr != m_boundInstances.end(); ++itr)
        {
            if (MapEntry const* mapEntry = sMapStore.LookupEntry(itr->first))
            {
                std::string text = GetGossipText(mapEntry->MapID, i);
                uint32 reqId = GetReqId(mapEntry->MapID, i);

                if (!text.empty())
                {
                    // ⚠️ 旧核心的 `if (count > 25) continue;` 写在 `count++` **之前**
                    // ⇒ 实际最多显示 26 条(0..25 通过, 第 27 条起才 continue)。逐字保留。
                    if (count > 25)
                        continue;

                    count++;

                    // 旧 `ADD_GOSSIP_ITEM_EXTENDED(icon, text, sender, action, boxText, moneyCost, coded)`
                    // 与新 7 参版 `AddGossipItemFor(player, icon, text, sender, action, ...)` 逐位对应。
                    AddGossipItemFor(player, GOSSIP_ICON_CHAT, text, SENDER_RESET_INS,
                                     ActionValue(i, mapEntry->MapID),
                                     sReq->Notice(player, reqId, "重置", text), sReq->Golds(reqId), false);
                }
            }
        }
    }

    // 旧核心的收尾(ResetInstance.cpp:112-115):
    //   `if (obj->ToCreature()) SEND_GOSSIP_MENU(obj->GetEntry(), guid);`
    //   `else                  SEND_GOSSIP_MENU(DEFAULT_GOSSIP_MESSAGE, guid);`
    SendGossipMenuFor(player, obj->IsCreature() ? obj->GetEntry() : uint32(DEFAULT_GOSSIP_MESSAGE),
                      obj->GetGUID());

    // 旧核心此处还有一行被注释掉的 `if (count == 1) player->PlayerTalkClass->ClearMenus();`
    // —— 原样不实现(注释掉的死代码不迁移)。
}

void ResetIns::Action(Player* player, uint32 action)
{
    if (!player)
        return;

    uint8  diff  = GetDiff(action);
    uint32 mapid = GetMapId(action);
    uint32 reqId = GetReqId(mapid, diff);

    if (player->GetMapId() == mapid)
    {
        // 旧 ResetInstance.cpp:131 `player->GetSession()->SendNotification("请先离开副本！")`
        // ⇒ 新核心 WorldSession 上已无 SendNotification, 等价物在 ChatHandler 上。
        ChatHandler(player->GetSession()).SendNotification("{}", "请先离开副本！");
        return;
    }

    if (sReq->Check(player, reqId))
    {
        sReq->Des(player, reqId);
        ResetInstance(player, int32(diff), mapid);
    }
}

void ResetIns::ResetInstance(Player* player, int32 diff, uint32 mapId)
{
    if (!player)
        return;

    for (uint8 i = 0; i < MAX_DIFFICULTY; ++i)
    {
        BoundInstancesMap const& m_boundInstances =
            sInstanceSaveMgr->PlayerGetBoundInstances(player->GetGUID(), Difficulty(i));

        for (BoundInstancesMap::const_iterator itr = m_boundInstances.begin();
             itr != m_boundInstances.end();)
        {
            InstanceSave* save = itr->second.save;
            MapEntry const* mapEntry = sMapStore.LookupEntry(itr->first);

            // ★ 已修复的旧核心缺陷 (a): `save` 可能是空指针
            //   旧行为: 条件里直接 `save->GetDifficulty()`, 一旦某条绑定没有 save 就空指针崩服。
            //   修复: 条件里加 `save &&`(取不到 save 就跳过该条, 与"没有可重置的绑定"同义)。
            //   影响面: 仅在数据异常(绑定存在但 save 为空)时生效; 正常数据下结果逐字不变。
            //   回退: 去掉 `save &&` 即回到旧行为。
            if (mapEntry && save && itr->first != player->GetMapId() && (!mapId || mapId == itr->first) &&
                (diff < 0 || diff == int32(save->GetDifficulty())))
            {
                std::ostringstream oss;
                oss << GetGossipText(mapEntry->MapID, i) << "已重置";
                ChatHandler(player->GetSession()).PSendSysMessage(oss.str());

                // ★ 已修复的旧核心缺陷 (b): 解绑难度传错, `-1` 时索引越界
                //   旧行为(ResetInstance.cpp:157): `PlayerUnbindInstance(guidLow, mapid, diff, true, player)`
                //     —— 传的是**入参 diff**, 而外层循环用的是容器下标 i。当 diff != -1 时两者
                //     相等(条件里有 `diff == save->GetDifficulty()`)所以看不出问题;
                //     但一旦走 `diff == -1`(全难度)分支, 旧写法把 Difficulty(255) 传进
                //     `playerBindStorage[guid]->m[255]` ⇒ 越界写, 必崩。
                //   修复: 传容器下标 `Difficulty(i)`, 与"从哪个 map 里删"严格一致。
                //   影响面: 可达路径(diff = 0..3)行为逐字不变; 全难度分支从"崩服"变成"逐个解绑"。
                //   回退: 改回 `Difficulty(uint8(diff))`。
                sInstanceSaveMgr->PlayerUnbindInstance(player->GetGUID(), itr->first, Difficulty(i), true,
                                                       player);

                // 旧核心删除后**从头重扫**(unordered_map 迭代器失效, 旧写法靠重置 begin() 兜住)。
                itr = m_boundInstances.begin();
            }
            else
                ++itr;
        }
    }
}

void ResetIns::RegisterToMainFunc()
{
    // 旧 MainFunc.cpp:528-530
    //   `case MF_RESET_INSTANCE: sResetIns->AddGossip(pl, obj); break;`
    // framework 在 default 分支分发未内建的功能类型(MainFunc.cpp:536-541), 这里只接回调。
    sMF->RegisterHandler(MF_RESET_INSTANCE, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sResetIns->AddGossip(pl, obj);
    }, "副本重置");

    // 旧 MainFunc.cpp:331-334
    //   `case SENDER_RESET_INS: sResetIns->Action(pl, action); CloseMenu(pl); return;`
    // ⚠️ 旧 `MainFunc::DoAction` 开头就 `ClearMenu(pl)`, 而新架构把"已注册的 sender"提到
    //    **最前面**分发(MainFunc.cpp:417-422, 还没清菜单) ⇒ 这里补一次 ClearMenu,
    //    否则旧菜单项会残留在面板上(与序位 39/40/41 同款处理)。
    sMF->RegisterSender(SENDER_RESET_INS, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 action)
    {
        sMF->ClearMenu(pl);
        sResetIns->Action(pl, action);
        sMF->CloseMenu(pl);
    }, "副本重置");
}
