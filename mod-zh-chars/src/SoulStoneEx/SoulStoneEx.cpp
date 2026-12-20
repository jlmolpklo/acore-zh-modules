#include "SoulStoneEx.h"

#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "GossipDef.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Object.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 序位 35 SoulStoneEx —— 实现
//
//   [API] 旧核心 -> 新核心
//     WorldDatabase.PQuery(sql)                     -> WorldDatabase.Query(sql)
//     WorldDatabase.PExecute(sql, ...)              -> WorldDatabase.Execute(sql, ...)   ({} 占位)
//     fields[i].GetUInt32() / GetInt32()            -> fields[i].Get<uint32>() / Get<int32>()
//     fields[i].GetString()                         -> fields[i].Get<std::string>()
//     player->GetGUIDLow()                          -> player->GetGUID().GetCounter()
//     player->GetGUID()(赋给 uint32)                -> player->GetGUID().GetCounter()
//         (旧 GetOldItemId 写的是 `uint32 guid = player->GetGUID();` —— 依赖 ObjectGuid 到
//          uint64 的隐式转换再截断取低 32 位, 对玩家 GUID 而言就等于 GetGUIDLow(); 新核心
//          改为显式 GetCounter(), 语义等价且不依赖隐式转换是否存在)
//     sWorld->GetAllSessions()                      -> sWorldSessionMgr->GetAllSessions()
//     sLog->outString("...%u...", n)                -> LOG_INFO/LOG_DEBUG("...{}...", n)
//     player->ADD_GOSSIP_ITEM_EXTENDED(...)         -> AddGossipItemFor(player, ...)  (6 参重载)
//     player->SEND_GOSSIP_MENU(text, guid)          -> SendGossipMenuFor(player, text, guid)
//     player->PlayerTalkClass->ClearMenus()         -> 不变(新核心同名同形)
//
//   [侵入] GCAddon.cpp:426-476 的 5 个 SSCEX_* if-else 分支 -> RegisterToGCAddon() 里的
//          sGCAddon->RegisterHandler(...)。**返回值照抄旧核心**: 旧代码这 5 个分支
//          **都没有 `return true`**(只有 SSCEX_BUY_PAGE 的失败分支显式写了一句 `return false`,
//          与函数末尾同值) ⇒ 旧行为是"消息不被拦截清除, 继续按普通聊天走一遍"。
//          详见 RegisterToGCAddon 的注释。
//   [侵入] Player.cpp:20651 的 `sSoulStoneEx->SavePlayerAllDate(this)` -> PLAYERHOOK_ON_SAVE,
//          见 SoulStoneExHooks.cpp。
//   [状态] 旧核心的 5 个 map 是文件级全局 -> 类内私有成员 + std::recursive_mutex
//          (理由见 SoulStoneEx.h 文件头"线程安全")。
//   [日志] 逐条对照见 features.txt 的"日志变更"表: 5 条 Load 汇总保留为 LOG_INFO;
//          有诊断价值的降为 LOG_DEBUG; 纯刷屏的删除。
//   [死代码] OnPlayerChatAddon / ReLoad / SavePlayerSlotToBase / AgainAddLoseBuff /
//          GetPageActi —— 见 SoulStoneEx.h 文件头的清单, 本文件只保留实现不调用。
//   [加固] 5 处客户端可控下标 -> SoulStoneSplitUInt; AddOrRemovePlayerBuff 补空指针守卫。
//          见 SoulStoneEx.h 文件头的"刻意偏离旧核心"。
// ==================================================================================================

namespace
{
    // 旧核心 `AddOrRemovePlayerBuff` 里"按物品模板的法术位施放"片段(SSEX_XQ / SSEX_FG 共用)。
    // 比旧核心多一句空指针守卫: 旧写法在模板为空时会解引用空指针(崩服), 守卫对正常路径零影响。
    void CastItemSpells(Player* player, ItemTemplate const* proto)
    {
        if (!proto)
            return;

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            _Spell const& spellData = proto->Spells[i];

            // no spell
            if (!spellData.SpellId)
                continue;

            player->CastSpell(player, spellData.SpellId);
        }
    }
}

// ==================================================================================================
// 数据装载
// ==================================================================================================

void SoulStoneEx::Load()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    _SoulStoneExPlayerDataMap.clear();

    QueryResult result = WorldDatabase.Query(
        "SELECT 玩家GUID,页面,插槽1物品ID,插槽2物品ID,插槽3物品ID,插槽4物品ID,插槽5物品ID,插槽6物品ID,"
        "是否激活页面属性 FROM 玩家魂玉扩展记录表");

    if (result)
    {
        uint32 count = 0;
        do
        {
            Field* fields = result->Fetch();

            SoulStoneExPlayerData td;

            td.guid = fields[0].Get<uint32>();
            td.page = fields[1].Get<uint32>();
            td.itemid1 = fields[2].Get<uint32>();
            td.itemid2 = fields[3].Get<uint32>();
            td.itemid3 = fields[4].Get<uint32>();
            td.itemid4 = fields[5].Get<uint32>();
            td.itemid5 = fields[6].Get<uint32>();
            td.itemid6 = fields[7].Get<uint32>();
            td.itemid7 = fields[8].Get<uint32>();

            _SoulStoneExPlayerDataMap.insert({ td.guid, td });
            ++count;

        } while (result->NextRow());

        LOG_INFO("server.loading", "======加载玩家魂玉扩展记录表 {} 条数据======", count);
    }

    _SoulStoneExBuyReqDataMap.clear();

    // ⚠️ 与序位 34 **读的是同一张表、同样的 17 列、同样的列序**。两处必须同步修改。
    QueryResult results = WorldDatabase.Query(
        "SELECT 页面,需求物品1,数量1,需求物品2,数量2,需求物品3,数量3,需求物品4,数量4,需求物品5,数量5,"
        "VIP,军衔,转生,斗气值,金币,激活给予BUFF的物品ID FROM 魂玉页面购买需求激活表");

    if (results)
    {
        uint32 count = 0;
        do
        {
            Field* fields = results->Fetch();

            SoulStoneExBuyReqData td;

            td.page = fields[0].Get<uint32>();
            td.itemid1 = fields[1].Get<uint32>();
            td.val1 = fields[2].Get<uint32>();
            td.itemid2 = fields[3].Get<uint32>();
            td.val2 = fields[4].Get<uint32>();
            td.itemid3 = fields[5].Get<uint32>();
            td.val3 = fields[6].Get<uint32>();
            td.itemid4 = fields[7].Get<uint32>();
            td.val4 = fields[8].Get<uint32>();
            td.itemid5 = fields[9].Get<uint32>();
            td.val5 = fields[10].Get<uint32>();
            td.vip = fields[11].Get<uint32>();
            td.junxian = fields[12].Get<uint32>();
            td.zhuansheng = fields[13].Get<uint32>();
            td.douqival = fields[14].Get<uint32>();
            td.money = fields[15].Get<uint32>() * GOLD;
            td.jihuoshuxingid = fields[16].Get<uint32>();

            _SoulStoneExBuyReqDataMap.insert({ td.page, td });

            ++count;

        } while (results->NextRow());

        LOG_INFO("server.loading", "======加载魂玉页面购买需求激活表 {} 条数据======", count);
    }

    _SoulStoneExItemTypeMap.clear();

    QueryResult resultss = WorldDatabase.Query("SELECT 物品ID,物品类型ID,页数 FROM 魂玉扩展类型表");

    if (resultss)
    {
        uint32 count = 0;
        do
        {
            Field* fields = resultss->Fetch();

            SoulStoneExItemType td;

            uint32 itemid = fields[0].Get<uint32>();
            // 旧核心用 GetInt32() 读、赋给 uint32 成员 —— 负数会按位重解释。照抄。
            td.type = uint32(fields[1].Get<int32>());
            td.page = uint32(fields[2].Get<int32>());

            _SoulStoneExItemTypeMap.insert({ itemid, td });

            ++count;

        } while (resultss->NextRow());

        LOG_INFO("server.loading", "======加载魂玉扩展类型表 {} 条数据======", count);
    }

    // `__通用配置` 是 mod-zh-base 建的**框架级**表(ID = 101 = ST_SSEX「魂玉扩展(组合激活)开关」)。
    // 这里刻意继续用旧核心的**裸 SQL** 而不是 sSwitch->GetParam(ST_SSEX), 原因:
    //   mod-zh-base 的 Switch 只在 WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE 装载一次,
    //   而本函数的钩子是 WORLDHOOK_ON_AFTER_CONFIG_LOAD(启动 + `.reload config` 都会跑)
    //   ⇒ 用 sSwitch 会在 `.reload config` 时读到**上一次**的旧值。裸 SQL 每次都拿最新的。
    // (本表不由本模块建, 已在 sql/base/verify_exempt.txt 登记。)
    QueryResult resultssss = WorldDatabase.Query("SELECT 参数 FROM __通用配置 WHERE ID = 101");

    if (resultssss)
    {
        Field* fields = resultssss->Fetch();
        limitpageval = uint32(atoi(fields[0].Get<std::string>().c_str()));

        LOG_INFO("server.loading", "=======魂玉（组合激活版）初始化页面数量为：{}", limitpageval);
    }

    _SoulStoneExExDateMap.clear();

    QueryResult resultsss = WorldDatabase.Query(
        "SELECT 页面,插槽1物品ID,插槽2物品ID,插槽3物品ID,插槽4物品ID,插槽5物品ID,插槽6物品ID,激活物品ID "
        "FROM 魂玉组合配置表");

    if (resultsss)
    {
        uint32 count = 0;
        do
        {
            Field* fields = resultsss->Fetch();

            SoulStoneExDate td;

            td.page = fields[0].Get<uint32>();
            td.itemid1 = fields[1].Get<uint32>();
            td.itemid2 = fields[2].Get<uint32>();
            td.itemid3 = fields[3].Get<uint32>();
            td.itemid4 = fields[4].Get<uint32>();
            td.itemid5 = fields[5].Get<uint32>();
            td.itemid6 = fields[6].Get<uint32>();
            td.itemid7 = fields[7].Get<uint32>();

            _SoulStoneExExDateMap.insert({ td.page, td });

            ++count;

        } while (resultsss->NextRow());

        LOG_INFO("server.loading", "======加载魂玉组合配置表 {} 条数据======", count);
    }
}

void SoulStoneEx::ReLoad()
{
    // ⚠️ 死代码: 旧核心全仓没有 `sSoulStoneEx->ReLoad()` 的调用点。保留实现(将来 GM 命令
    //    或 `.reload` 可以接上), 但本序位不注册任何钩子/命令去调它。
    Load();

    // 新核心: 会话表已从 World 迁到 WorldSessionMgr(旧核心为 sWorld->GetAllSessions())
    WorldSessionMgr::SessionMap const& sessions = sWorldSessionMgr->GetAllSessions();
    for (WorldSessionMgr::SessionMap::const_iterator it = sessions.begin(); it != sessions.end(); ++it)
    {
        if (Player* player = it->second->GetPlayer())
            SendMutualData(player);
    }
}

// ==================================================================================================
// 下发
// ==================================================================================================

void SoulStoneEx::SendMutualData(Player* player)
{
    if (!player)
        return;

    uint32 limit = 0;
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        limit = limitpageval;
    }

    // 旧核心在 limitpageval == 0 时下发 "SSSEX_LIMIT_VAL" + "0" 后**直接返回**,
    // 既不补发页数据也不提示。照抄。
    if (!limit)
    {
        sGCAddon->SendPacketTo(player, "SSSEX_LIMIT_VAL", std::to_string(limit));
        return;
    }

    // 旧核心在这里调了**两次** GetPlayerMaxPage(第一次存进 num 当循环上界, 第二次拼成 val)。
    // 两次之间没有任何写入, 返回值必然相同 ⇒ 合并为一次(纯等价简化)。
    uint32 const num = GetPlayerMaxPage(player);

    sGCAddon->SendPacketTo(player, "SSSEX_LIMIT_VAL", std::to_string(num));

    // ★ 已修复的旧核心缺陷 (c): 旧核心的循环变量是 `uint8 i`, 而上界是 `num + 1` —— 当该玩家
    //   的行数达到 255 时 `++i` 会回绕成 0, 形成**死循环**(卡死跑这张地图的线程)。
    //   触发条件是"某玩家拥有 >= 255 页", 而每页都要在 `魂玉页面购买需求激活表` 里配好需求
    //   才买得到 ⇒ 现实几乎不可达; 但代价是**挂服**, 不值得赌, 改用 uint32 后上界不再回绕。
    for (uint32 i = 1; i < num + 1; ++i)
    {
        SendPlayerDataForPage(player, i);
    }
}

void SoulStoneEx::SendPlayerDataForPage(Player* player, uint32 page)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    // 旧核心对**每一个**匹配行都发 6 个包(不是"找到第一行就停")—— multimap 里同一
    // guid+page 出现多行时会依次下发。这里保持同样语义: 锁内只把匹配行拍平成一维数组,
    // 锁外再拼串 + 发包, 缩短临界区(拼串要调 sCF->GetItemLink)。
    std::vector<uint32> slots;
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        for (auto const& itr : _SoulStoneExPlayerDataMap)
        {
            if (itr.first != guid || itr.second.page != page)
                continue;

            slots.push_back(itr.second.itemid1);
            slots.push_back(itr.second.itemid2);
            slots.push_back(itr.second.itemid3);
            slots.push_back(itr.second.itemid4);
            slots.push_back(itr.second.itemid5);
            slots.push_back(itr.second.itemid6);
        }
    }

    for (size_t row = 0; row + 6 <= slots.size(); row += 6)
    {
        for (uint32 slot = 1; slot <= 6; ++slot)
        {
            uint32 const itemid = slots[row + slot - 1];
            std::ostringstream ss;
            ss << page << "#" << slot << "#" << itemid << "#" << sCF->GetItemLink(itemid);
            sGCAddon->SendPacketTo(player, "SSSEX_XQ_FG", ss.str());
        }
    }
}

void SoulStoneEx::SendAllActiData(Player* player)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 maxpage = GetPlayerMaxPage(player);

    if (maxpage < limitpageval)
        maxpage = limitpageval;

    for (uint32 i = 1; i < maxpage + 1; ++i)
    {
        if (IsActi(player, i))
            SendActiDataToClient(player, i);
    }
}

void SoulStoneEx::SendActiDataToClient(Player* player, uint32 page)
{
    std::ostringstream ss;

    // 旧核心这里原本是 `uint32 itemid = GetPageActi(page);`, 已被注释掉, 实际走组合表。
    uint32 const itemid = GetExActiId(player, page);

    std::string const itemlink = sCF->GetItemLink(itemid);

    ss << page << "#" << itemid << "#" << itemlink;

    sGCAddon->SendPacketTo(player, "SSSEX_ACTI_VAL", ss.str());
}

void SoulStoneEx::SendUnActiDataToClient(Player* player, uint32 page)
{
    sGCAddon->SendPacketTo(player, "SSSEX_ACTI_UN", std::to_string(page));
}

void SoulStoneEx::SendBuyIsOkPage(Player* player, uint32 page)
{
    std::string const p = std::to_string(page);

    sGCAddon->SendPacketTo(player, "SSSEX_BUY_PAGE", p);
}

// ==================================================================================================
// 存档
// ==================================================================================================

void SoulStoneEx::SavePlayerAllDate(Player* player)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page == 0)
            continue;

        WorldDatabase.Execute(
            "REPLACE INTO 玩家魂玉扩展记录表(玩家GUID,页面,插槽1物品ID,插槽2物品ID,插槽3物品ID,"
            "插槽4物品ID,插槽5物品ID,插槽6物品ID,是否激活页面属性)"
            "VALUES({},{},{},{},{},{},{},{},{})",
            itr.second.guid, itr.second.page, itr.second.itemid1, itr.second.itemid2, itr.second.itemid3,
            itr.second.itemid4, itr.second.itemid5, itr.second.itemid6, itr.second.itemid7);
    }
}

void SoulStoneEx::CreatePlayerDate(Player* player)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (uint32 i = 1; i < limitpageval + 1; ++i)
    {
        SoulStoneExPlayerData td;
        td.guid = guid;
        td.page = i;
        td.itemid1 = 0;
        td.itemid2 = 0;
        td.itemid3 = 0;
        td.itemid4 = 0;
        td.itemid5 = 0;
        td.itemid6 = 0;
        td.itemid7 = 0;

        _SoulStoneExPlayerDataMap.insert({ td.guid, td });
    }

    SavePlayerAllDate(player);
}

void SoulStoneEx::SavePlayerSlotToSTL(Player* player, uint32 page, uint32 slot, uint32 itemid)
{
    if (!player)
        return;

    if (slot > 6)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        switch (slot)
        {
            case 1:
                itr.second.itemid1 = itemid;
                return;
            case 2:
                itr.second.itemid2 = itemid;
                return;
            case 3:
                itr.second.itemid3 = itemid;
                return;
            case 4:
                itr.second.itemid4 = itemid;
                return;
            case 5:
                itr.second.itemid5 = itemid;
                return;
            case 6:
                itr.second.itemid6 = itemid;
                return;
            default:
                return;
        }
    }

    // 旧核心在此处有两行被注释掉的调用(旧 :313-314):
    //     //SavePlayerSlotToBase(player, page, slot, itemid);
    //     //SavePlayerAllDate(player);
    // ⇒ 本函数**只改内存**, 落库靠 PLAYERHOOK_ON_SAVE 里的 SavePlayerAllDate。照抄。
}

void SoulStoneEx::SavePlayerSlotToBase(Player* player, uint32 page, uint32 slot, uint32 itemid)
{
    // ⚠️ 死代码: 旧核心唯一的调用点(旧 :313)被注释。保留实现(它是 6 条"按插槽 REPLACE"的
    //    唯一出处), 但不调用。注意那 6 条 REPLACE **只列 3 列**, 会把同行其它列重置为默认值
    //    —— 大概率正是旧作者注释掉它的原因。照抄其列清单, 不做"补全"。
    if (!player)
        return;

    if (slot > 6)
        return;

    if (page == 0)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        switch (slot)
        {
            case 1:
                WorldDatabase.Execute(
                    "REPLACE INTO 玩家魂玉扩展记录表(玩家GUID,页面,插槽1物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 2:
                WorldDatabase.Execute(
                    "REPLACE INTO 玩家魂玉扩展记录表(玩家GUID,页面,插槽2物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 3:
                WorldDatabase.Execute(
                    "REPLACE INTO 玩家魂玉扩展记录表(玩家GUID,页面,插槽3物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 4:
                WorldDatabase.Execute(
                    "REPLACE INTO 玩家魂玉扩展记录表(玩家GUID,页面,插槽4物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 5:
                WorldDatabase.Execute(
                    "REPLACE INTO 玩家魂玉扩展记录表(玩家GUID,页面,插槽5物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 6:
                WorldDatabase.Execute(
                    "REPLACE INTO 玩家魂玉扩展记录表(玩家GUID,页面,插槽6物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            default:
                break;
        }
    }
}

// ==================================================================================================
// 业务
// ==================================================================================================

void SoulStoneEx::AddOrRemovePlayerBuff(Player* player, uint32 itemid, uint32 olditemid, SoulStoneExSlotType t)
{
    if (!player)
        return;

    // 旧核心这里是 `sLog->outString("olditemid = %u", olditemid);` —— 每次镶嵌/拆卸都打一行,
    // 降为 LOG_DEBUG(见 features.txt 的"日志变更"表)。
    LOG_DEBUG("modules.mod-zh-chars", "SoulStoneEx olditemid = {}", olditemid);

    // 本函数不触碰任何 map ⇒ 无需加锁。但它会 player->CastSpell / RemoveAura,
    // 从而触发 ScriptMgr 钩子(其它模块的钩子可能绕回本类) —— 这正是本类用
    // recursive_mutex 的原因之一, 见 SoulStoneEx.h 文件头。
    ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(itemid);
    ItemTemplate const* pProts = sObjectMgr->GetItemTemplate(olditemid);

    if (itemid != 0 && !pProto)
        return;

    if (olditemid != 0 && !pProts)
        return;

    // 覆盖: 先摘掉"旧物品"的法术光环, 再施放"新物品"的法术。
    if (t == SSEX_FG)
    {
        if (olditemid == 0)
            return;

        // 加固(见 SoulStoneEx.h "刻意偏离旧核心 [2]"): 旧核心在此直接解引用 pProto / pProts,
        // 二者为空时会崩。走到这里时 pProts 必非空(olditemid != 0 且查得到), pProto 则
        // 只在 itemid == 0 时为空 —— 纯防御, 对正常路径零影响。
        if (!pProto || !pProts)
            return;

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            _Spell const& spellData = pProto->Spells[i];
            _Spell const& spellDatas = pProts->Spells[i];

            // no spell
            // ⚠️ 这个 `continue` 同时跳过了"摘旧光环"那一步 —— 即"新物品第 i 位没有法术时,
            //    旧物品第 i 位的光环也不会被摘掉"。这是旧核心的**不对称写法**, 照抄不改。
            if (!spellData.SpellId)
                continue;

            if (Aura* aura = player->GetAura(spellDatas.SpellId))
            {
                player->RemoveAura(aura);
            }

            player->CastSpell(player, spellData.SpellId);
        }
    }

    // 镶嵌: 只施放"新物品"的法术。
    if (t == SSEX_XQ)
    {
        CastItemSpells(player, pProto);
    }

    // 拆卸: 只摘掉"旧物品"的法术光环。
    if (t == SSEX_CX)
    {
        // ★ 已修复的旧核心缺陷 (f): 旧核心在**三个**分支里都直接解引用模板指针, 而本函数开头的
        //   两道守卫明确**放行 olditemid == 0**(`if (olditemid != 0 && !pProts) return;` 只在
        //   非 0 时才要求查得到)—— 此时 pProts 就是空指针, 走进下面这个循环即解引用空指针崩服。
        //   上面的 (SSEX_FG) 分支有 `if (!pProto || !pProts) return;`, (SSEX_XQ) 分支靠
        //   CastItemSpells 内部的守卫, **唯独本分支原先漏了** ⇒ 加固不完整(见 SoulStoneEx.h [2])。
        //   可达路径(**不是纯理论**): 核心 MiscHandler.cpp:100 要求 gossipListId 必须仍在
        //   **服务端存储的菜单**里, 而本模块的 +3 分支点击后**没有清菜单**(既不 ClearMenus 也
        //   不重发)⇒ 玩家可以**重放同一个 CMSG_GOSSIP_SELECT_OPTION 包**; 此时插槽已被第一次
        //   点击清空, GetOldItemId 返回 0 ⇒ olditemid == 0 走到这里。
        //   旧行为: 崩服(任何装了插件/能发包的玩家可触发, 等于 DoS)。现在: 什么都不做。
        if (!pProts)
            return;

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            _Spell const& spellDatas = pProts->Spells[i];

            if (Aura* aura = player->GetAura(spellDatas.SpellId))
            {
                player->RemoveAura(aura);
            }
        }
    }
}

void SoulStoneEx::PlayerBuyPage(Player* player, uint32 page)
{
    // 旧核心这里留了一行作者自己的备注, 照抄以保留上下文:
    //   这个好像不能放到这里 要放到判定是否有购买需求那里 首位  然后这里最底下 或许要放个
    //   发送激活操作码到客户端

    // ★ 已修复的旧核心缺陷 (e): 旧核心的守卫是 `page > GetPlayerMaxPage(player) + 1`, 而紧挨着
    //   它上面那句注释写的是"要按顺序购买页面" —— 即作者意图是"只能买下一页"。但这个条件只挡住了
    //   **跳号**(page > maxpage + 1), **没挡住"重复购买已拥有的页"**(page <= maxpage)。
    //   而 page 是**客户端可控**的(见 SoulStoneExHooks.cpp: `page = action - GOSSIP_ACTION_SSEX_BUY`,
    //   服务端无二次校验)⇒ 玩家可以直接发 page = 1 把已经拥有的页再买一次, 后果是
    //   **再扣一次需求 + 插入同页的第二行**, 等于花钱买一个已有的空页。
    //   修复: 条件改成"只允许买下一个尚未拥有的页", 与那句注释的意图一致。
    //   附带: 这也守住了 (b) 修复所依赖的不变量 —— "页号从 1 连续分配、count 即当前最大页号",
    //   而 PlayerBuyPage 正是维持该不变量的另一个入口(另一个是 CreatePlayerDate)。
    if (page != GetPlayerMaxPage(player) + 1)
    {
        // 提示要按顺序购买页面(旧核心这里没有实现提示, 只有注释)
        return;
    }

    // RemoveReq 与"插入新页"必须在**同一个临界区**内完成: 否则别的线程可能在
    // "已扣需求"与"已加页"之间插进来(例如同一玩家在另一线程上再买一次)。RemoveReq 自己
    // 也加锁, 靠 recursive_mutex 才不至于死锁。
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        RemoveReq(player, page);

        SoulStoneExPlayerData td;
        td.guid = player->GetGUID().GetCounter();
        td.page = page;
        td.itemid1 = 0;
        td.itemid2 = 0;
        td.itemid3 = 0;
        td.itemid4 = 0;
        td.itemid5 = 0;
        td.itemid6 = 0;
        td.itemid7 = 0;

        _SoulStoneExPlayerDataMap.insert({ td.guid, td });
    }

    // 旧核心此行被注释: //SavePlayerAllDate(player);
    // ⇒ 新页只存在于内存, 落库靠 PLAYERHOOK_ON_SAVE。照抄。

    SendBuyIsOkPage(player, page);
}

void SoulStoneEx::SetActi(Player* player, uint32 page)
{
    if (!player)
        return;

    // 旧核心原本是 `uint32 Actiid = GetPageActi(page);`, 已被注释掉, 实际走组合表。
    uint32 const Actiid = GetExActiId(player, page);

    if (Actiid != 0)
    {
        ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(Actiid);

        if (!pProto)
        {
            // 可以写提示语句(旧核心的注释, 未实现)
            return;
        }

        CastItemSpells(player, pProto);

        uint32 const itemid7 = GetExActiId(player, page);

        SetActiId(player, page, itemid7);

        SendActiDataToClient(player, page);
    }
}

void SoulStoneEx::RemoveActi(Player* player, uint32 page)
{
    if (!player)
        return;

    // 旧核心原本是 `uint32 Actiid = GetPageActi(page);`, 已被注释掉, 实际走组合表。
    uint32 const Actiid = GetExActiId(player, page);

    if (Actiid != 0)
    {
        ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(Actiid);

        if (!pProto)
        {
            // 可以写提示语句(旧核心的注释, 未实现)
            return;
        }

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            _Spell const& spellData = pProto->Spells[i];

            // no spell
            if (!spellData.SpellId)
                continue;

            if (Aura* aura = player->GetAura(spellData.SpellId))
            {
                player->RemoveAura(aura);
            }
        }

        SetActiId(player, page, 0);

        SendUnActiDataToClient(player, page);
    }
}

void SoulStoneEx::SetActiId(Player* player, uint32 page, uint32 itemid)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    // 旧核心不 break: 同一 guid+page 的**所有**行都会被写入。
    for (auto& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        itr.second.itemid7 = itemid;
    }
}

void SoulStoneEx::RemoveReq(Player* player, uint32 page)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneExBuyReqDataMap.find(page);
    if (itr == _SoulStoneExBuyReqDataMap.end())
        return;

    // ★ 已修复的旧核心缺陷 (d): 旧核心是"先销毁 5 组物品、**最后**才 `SetMoney(GetMoney() -
    //   money)`", 两个问题:
    //     1) 两边类型都是 uint32 ⇒ `money > GetMoney()` 时相减**回绕**成约 43 亿铜币(巨额收益);
    //     2) 顺序上"物品已扣、钱不足" ⇒ 玩家白亏一组需求物品。
    //   旧路径上 IsBuyPageReq 会先校验一次钱, 但"看菜单时够钱、点确认时钱已被花掉"这个窗口
    //   是真实存在的(菜单展示与点击之间可以相隔任意久)⇒ 不能只依赖那一次校验。
    //   现在把校验前移到**任何扣除之前**: 钱不够就一件物品都不扣、直接返回。
    //   注: 物品侧的 `HasItemCount` 校验仍在 IsBuyPageReq(它决定菜单是否展示), 本函数不重复。
    if (player->GetMoney() < itr->second.money)
        return;

    player->DestroyItemCount(itr->second.itemid1, itr->second.val1, true);

    player->DestroyItemCount(itr->second.itemid2, itr->second.val2, true);

    player->DestroyItemCount(itr->second.itemid3, itr->second.val3, true);

    player->DestroyItemCount(itr->second.itemid4, itr->second.val4, true);

    player->DestroyItemCount(itr->second.itemid5, itr->second.val5, true);

    player->SetMoney(player->GetMoney() - itr->second.money);
}

void SoulStoneEx::CanInSetToSlot(Player* player, uint32 page, uint32 slot, uint32 itemid, std::string msg)
{
    // ⚠️ 旧核心的顺序就是如此: 先调 GetPlayerMaxPage / ClearMenus, **之后**才判 !player。
    //    即那个 `!player` 分支实际不可达(player 为空时上面已经崩了)。照抄顺序不改。
    if (page > GetPlayerMaxPage(player))
        return;

    player->PlayerTalkClass->ClearMenus();

    ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(itemid);

    if (!player || !pProto || !IfSoulStoneItem(itemid))
    {
        // 提示未知问题
        return;
    }

    uint32 maxpage = GetPlayerMaxPage(player);

    if (page > maxpage)
    {
        // 提示请勿非法使用插件,不能使用未购买的魂玉页面
        return;
    }

    uint32 const guid = player->GetGUID().GetCounter();

    uint32 const newitemtype = GetItemType(itemid);
    int32 const newitempageRaw = GetItemPage(itemid);

    // 旧核心把 int32 的返回值直接赋给 uint32 再与 -1 比较: -1 提升为 0xFFFFFFFF,
    // 因此"没查到"依然能被判出来。这里显式保留同样的语义, 不做"优化"。
    if (newitempageRaw == -1 || newitemtype == 0)
        return;

    uint32 const newitempage = uint32(newitempageRaw);

    if (newitempage != page && newitempage != 0)
    {
        std::ostringstream sstr;
        sstr << sCF->GetItemLink(itemid) << "此魂玉只能镶嵌在第" << newitempage << "页";
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SSEX_ERR, GOSSIP_ACTION_SSEX_ERR,
            sstr.str(), 0, false);
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
        return;
    }

    uint32 olditemid = 0;

    std::ostringstream ss;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        for (auto const& itr : _SoulStoneExPlayerDataMap)
        {
            if (itr.first != guid)
                continue;

            bool send = false;

            if (itr.second.page == page)
            {
                // 同页内"每种类型只能镶嵌一个"的互斥判定: 把"待镶嵌物品的类型"与
                // **除目标插槽之外**的其余 5 个插槽逐一比较。旧核心是 6 段手写展开, 照抄结构
                // (不改成循环)以便与旧核心逐行对照。
                if (slot == 1)
                {
                    if (newitemtype == GetItemType(itr.second.itemid2) ||
                        newitemtype == GetItemType(itr.second.itemid3) ||
                        newitemtype == GetItemType(itr.second.itemid4) ||
                        newitemtype == GetItemType(itr.second.itemid5) ||
                        newitemtype == GetItemType(itr.second.itemid6))
                    {
                        send = true;
                    }
                }

                if (slot == 2)
                {
                    if (newitemtype == GetItemType(itr.second.itemid1) ||
                        newitemtype == GetItemType(itr.second.itemid3) ||
                        newitemtype == GetItemType(itr.second.itemid4) ||
                        newitemtype == GetItemType(itr.second.itemid5) ||
                        newitemtype == GetItemType(itr.second.itemid6))
                    {
                        send = true;
                    }
                }

                if (slot == 3)
                {
                    if (newitemtype == GetItemType(itr.second.itemid2) ||
                        newitemtype == GetItemType(itr.second.itemid1) ||
                        newitemtype == GetItemType(itr.second.itemid4) ||
                        newitemtype == GetItemType(itr.second.itemid5) ||
                        newitemtype == GetItemType(itr.second.itemid6))
                    {
                        send = true;
                    }
                }

                if (slot == 4)
                {
                    if (newitemtype == GetItemType(itr.second.itemid2) ||
                        newitemtype == GetItemType(itr.second.itemid3) ||
                        newitemtype == GetItemType(itr.second.itemid1) ||
                        newitemtype == GetItemType(itr.second.itemid5) ||
                        newitemtype == GetItemType(itr.second.itemid6))
                    {
                        send = true;
                    }
                }

                if (slot == 5)
                {
                    if (newitemtype == GetItemType(itr.second.itemid2) ||
                        newitemtype == GetItemType(itr.second.itemid3) ||
                        newitemtype == GetItemType(itr.second.itemid4) ||
                        newitemtype == GetItemType(itr.second.itemid1) ||
                        newitemtype == GetItemType(itr.second.itemid6))
                    {
                        send = true;
                    }
                }

                if (slot == 6)
                {
                    if (newitemtype == GetItemType(itr.second.itemid2) ||
                        newitemtype == GetItemType(itr.second.itemid3) ||
                        newitemtype == GetItemType(itr.second.itemid4) ||
                        newitemtype == GetItemType(itr.second.itemid5) ||
                        newitemtype == GetItemType(itr.second.itemid1))
                    {
                        send = true;
                    }
                }
            }

            if (send)
            {
                AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SSEX_ERR, GOSSIP_ACTION_SSEX_ERR,
                    "当前页面只能镶嵌一个此类型魂玉", 0, false);
                SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
                return;
            }

            switch (slot)
            {
                case 1:
                    olditemid = itr.second.itemid1;
                    break;
                case 2:
                    olditemid = itr.second.itemid2;
                    break;
                case 3:
                    olditemid = itr.second.itemid3;
                    break;
                case 4:
                    olditemid = itr.second.itemid4;
                    break;
                case 5:
                    olditemid = itr.second.itemid5;
                    break;
                case 6:
                    olditemid = itr.second.itemid6;
                    break;
                default:
                    break;
            }
        }
    }

    if (olditemid == 0)
    {
        ss << sCF->GetItemLink(itemid) << pProto->Name1.c_str() << "是否镶嵌到此插槽?";
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS, GOSSIP_ACTION_SSEX + 1,
            ss.str(), 0, false);
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
    }
    else
    {
        if (ItemTemplate const* pProt = sObjectMgr->GetItemTemplate(olditemid))
        {
            ss << sCF->GetItemLink(itemid) << pProto->Name1.c_str() << "是否替换插槽内的"
               << sCF->GetItemLink(olditemid) << pProt->Name1.c_str();
            AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS, GOSSIP_ACTION_SSEX + 2,
                ss.str(), 0, false);
            SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
        }
    }

    std::ostringstream str;

    // 旧核心把**客户端发来的原文**(msg)原样存起来, 后面从 gossip 回调里再 split 一次。
    // 这条路径同样要加固 —— 见 SoulStoneExHooks.cpp 的说明。
    str << msg << "#" << sCF->GetItemLink(itemid);

    SetPlayerMsg(player, str.str());
}

void SoulStoneEx::CanRemoveSlot(Player* player, uint32 page, uint32 slot, std::string msg)
{
    if (!player)
        return;

    uint32 maxpage = GetPlayerMaxPage(player);

    if (page > maxpage)
    {
        // 提示请勿非法使用插件,不能使用未购买的魂玉页面
        return;
    }

    player->PlayerTalkClass->ClearMenus();

    uint32 const guid = player->GetGUID().GetCounter();

    uint32 olditemid = 0;

    std::ostringstream ss;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        for (auto const& itr : _SoulStoneExPlayerDataMap)
        {
            if (itr.first != guid)
                continue;

            if (itr.second.page != page)
                continue;

            switch (slot)
            {
                case 1:
                    olditemid = itr.second.itemid1;
                    break;
                case 2:
                    olditemid = itr.second.itemid2;
                    break;
                case 3:
                    olditemid = itr.second.itemid3;
                    break;
                case 4:
                    olditemid = itr.second.itemid4;
                    break;
                case 5:
                    olditemid = itr.second.itemid5;
                    break;
                case 6:
                    olditemid = itr.second.itemid6;
                    break;
                default:
                    break;
            }
        }
    }

    ItemTemplate const* pProt = sObjectMgr->GetItemTemplate(olditemid);

    // 空槽(或物品模板已不存在)时不给菜单。旧核心即如此 ⇒ 拆卸菜单只在插槽有物品时出现。
    if (!pProt)
        return;

    ss << "是否拆卸此插槽中的" << sCF->GetItemLink(olditemid) << pProt->Name1.c_str();

    AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS, GOSSIP_ACTION_SSEX + 3,
        ss.str(), 0, false);

    SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());

    std::ostringstream str;

    // 旧核心这里存的是 `msg + "#" + std::to_string(olditemid)`(注意与 CanInSetToSlot 不同:
    // 那边拼的是物品链接)。照抄。
    str << msg << "#" << std::to_string(olditemid);

    SetPlayerMsg(player, str.str());
}

void SoulStoneEx::AgainAddLoseBuff(Player* player)
{
    // ⚠️ 死代码: 旧核心全仓没有调用点。保留实现。
    //    旧核心此处取了 maxpage 却从未使用 —— 保留这次调用以维持与旧核心相同的执行轨迹,
    //    [[maybe_unused]] 仅为抑制 CI 的 -Wunused-variable(-Werror)。
    [[maybe_unused]] uint32 const maxpage = GetPlayerMaxPage(player);

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        ItemTemplate const* p1 = sObjectMgr->GetItemTemplate(itr.second.itemid1);
        ItemTemplate const* p2 = sObjectMgr->GetItemTemplate(itr.second.itemid2);
        ItemTemplate const* p3 = sObjectMgr->GetItemTemplate(itr.second.itemid3);
        ItemTemplate const* p4 = sObjectMgr->GetItemTemplate(itr.second.itemid4);
        ItemTemplate const* p5 = sObjectMgr->GetItemTemplate(itr.second.itemid5);
        ItemTemplate const* p6 = sObjectMgr->GetItemTemplate(itr.second.itemid6);
        ItemTemplate const* p7 = sObjectMgr->GetItemTemplate(itr.second.itemid7);

        // 旧核心是 7 段完全相同的 `if (pN) { for (...) { ... CastSpell ... } }`。
        // 注意这里**没有** `if (player->HasAura(...)) continue;` 那层判断
        // (那是序位 34 的 setPlayerDataForPage 才有的) —— 不要混淆, 照抄。
        ItemTemplate const* protos[7] = { p1, p2, p3, p4, p5, p6, p7 };

        for (ItemTemplate const* proto : protos)
        {
            if (!proto)
                continue;

            CastItemSpells(player, proto);
        }
    }
}

void SoulStoneEx::UpdatePlayerDate(Player* player)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 count = 0;

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.second.guid == guid)
            ++count;
    }

    if (limitpageval <= count)
        return;

    // ★ 已修复的旧核心缺陷 (b): 旧核心的补页起点是 `i = limitpageval - count`, 会把**已有的
    //   页号重复插入**(例: limitpageval=5 / count=3 ⇒ 补 2,3,4,5, 而不是 4,5)。
    //   旧实现之所以"看起来没出事", 是因为线上表主键 `(玩家GUID, 页面)` + SavePlayerAllDate
    //   的 REPLACE 把**库里的**重复行去重了 —— 但**内存 map 里会留下同一页的多行**, 而
    //   CanInSetToSlot / CanRemoveSlot 是"遍历同一 guid+page 的所有行、后者覆盖前者",
    //   行数一旦翻倍, 这些函数的行为就跟着漂移。
    //   正确起点是 `count + 1`: 页号由 CreatePlayerDate(1..limitpageval)与 PlayerBuyPage
    //   (maxpage + 1)保证从 1 连续分配, 因此 count 恰好等于当前最大页号。
    uint32 i = count + 1;

    for (; i < limitpageval + 1; ++i)
    {
        SoulStoneExPlayerData td;
        td.guid = guid;
        td.page = i;
        td.itemid1 = 0;
        td.itemid2 = 0;
        td.itemid3 = 0;
        td.itemid4 = 0;
        td.itemid5 = 0;
        td.itemid6 = 0;
        td.itemid7 = 0;

        _SoulStoneExPlayerDataMap.insert({ td.guid, td });
    }

    SavePlayerAllDate(player);
}

uint32 SoulStoneEx::GetExActiId(Player* player, uint32 page)
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 const guid = player->GetGUID().GetCounter();

    uint32 itemid[6] = { 0, 0, 0, 0, 0, 0 };

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        // ★ 已修复的旧核心缺陷 (a): 旧核心**只按 page 过滤、不按 guid 过滤** —— 函数开头算了
        //   `uint32 guid = player->GetGUIDLow();` 却从未使用它。后果: 只要**别的玩家**也有
        //   同一页且 6 个插槽全满, 本玩家就会拿到那个人的组合激活物品(遍历中后者覆盖前者,
        //   跨玩家数据串味)。修复就是下面这两行 guid 过滤; 本玩家自己的行行为完全不变。
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        if (itr.second.itemid1 > 0 && itr.second.itemid2 > 0 && itr.second.itemid3 > 0 &&
            itr.second.itemid4 > 0 && itr.second.itemid5 > 0 && itr.second.itemid6 > 0)
        {
            itemid[0] = itr.second.itemid1;
            itemid[1] = itr.second.itemid2;
            itemid[2] = itr.second.itemid3;
            itemid[3] = itr.second.itemid4;
            itemid[4] = itr.second.itemid5;
            itemid[5] = itr.second.itemid6;
        }
    }

    for (uint8 i = 0; i < 6; ++i)
    {
        if (itemid[i] == 0)
            return 0;
    }

    // 6 个插槽齐备 ⇒ 去组合配置表里按**逐位相等**找配方, 命中就返回其激活物品 ID。
    for (auto const& its : _SoulStoneExExDateMap)
    {
        if (its.second.page != page)
            continue;

        if (itemid[0] == its.second.itemid1 && itemid[1] == its.second.itemid2 &&
            itemid[2] == its.second.itemid3 && itemid[3] == its.second.itemid4 &&
            itemid[4] == its.second.itemid5 && itemid[5] == its.second.itemid6)
        {
            return its.second.itemid7;
        }
    }

    return 0;
}

// ==================================================================================================
// 查询
// ==================================================================================================

uint32 SoulStoneEx::GetPlayerMaxPage(Player* player)
{
    if (!player)
        return 0;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 count = 0;

    // ⚠️ 注意语义: 旧核心这个函数返回的是**该玩家在表里的行数**, 却被当成"最大页号"使用
    //    (例如 PlayerBuyPage 里 `page != GetPlayerMaxPage(player) + 1` —— 旧核心原为 `>`,
    //    见"★ 已修复的旧核心缺陷 (e)"。因为每页恰好一行, 且页号从 1 连续分配,
    //    两者在正常数据下相等 ⇒ 照抄不改。)
    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first == guid)
            ++count;
    }

    return count;
}

uint32 SoulStoneEx::GetItemType(uint32 itemid)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneExItemTypeMap.find(itemid);

    if (itr != _SoulStoneExItemTypeMap.end())
        return itr->second.type;

    return 0;
}

int32 SoulStoneEx::GetItemPage(uint32 itemid)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneExItemTypeMap.find(itemid);

    if (itr != _SoulStoneExItemTypeMap.end())
        return int32(itr->second.page);

    return -1;
}

uint32 SoulStoneEx::GetPageActi(uint32 page)
{
    // ⚠️ 死代码: 旧核心全仓 4 处调用点**全在注释里**(旧 :571 / :595 / :620 / :634),
    //    实际生效的是 GetExActiId()。保留实现 —— 它是"按购买表取激活物品"的唯一出处,
    //    与 GetExActiId 的"按组合表取"互为对照。本模块不调用它。
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneExBuyReqDataMap.find(page);

    if (itr != _SoulStoneExBuyReqDataMap.end())
        return itr->second.jihuoshuxingid;

    return 0;
}

uint32 SoulStoneEx::GetOldItemId(Player* player, uint32 page, uint32 slot)
{
    if (!player)
        return 0;

    // 旧核心写的是 `uint32 guid = player->GetGUID();`(依赖隐式转换 + 截断),
    // 对玩家 GUID 等价于 GetGUIDLow(); 这里显式写成 GetCounter()。
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        switch (slot)
        {
            case 1:
                return itr.second.itemid1;
            case 2:
                return itr.second.itemid2;
            case 3:
                return itr.second.itemid3;
            case 4:
                return itr.second.itemid4;
            case 5:
                return itr.second.itemid5;
            case 6:
                return itr.second.itemid6;
            default:
                break;
        }
    }

    return 0;
}

bool SoulStoneEx::IfSoulStoneItem(uint32 item)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    return _SoulStoneExItemTypeMap.find(item) != _SoulStoneExItemTypeMap.end();
}

bool SoulStoneEx::CanSetActi(Player* player, uint32 page)
{
    if (!player)
        return false;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        if (itr.second.itemid1 > 0 && itr.second.itemid2 > 0 && itr.second.itemid3 > 0 &&
            itr.second.itemid4 > 0 && itr.second.itemid5 > 0 && itr.second.itemid6 > 0)
        {
            return true;
        }
    }

    return false;
}

bool SoulStoneEx::IsActi(Player* player, uint32 page)
{
    if (!player)
        return false;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        if (itr.second.itemid7 == 0)
        {
            return false;
        }
    }

    // 旧核心语义: 一行都没匹配上时返回 true(与"已激活"同值)。照抄, 不"修正"。
    return true;
}

bool SoulStoneEx::IsData(Player* player)
{
    if (!player)
        return false;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 count = 0;

    // 旧核心这里用的是 `itr->second.guid`(而不是 `itr->first`)—— 两者在 Load/CreatePlayerDate
    // 下始终相等, 照抄。
    for (auto const& itr : _SoulStoneExPlayerDataMap)
    {
        if (itr.second.guid == guid)
            ++count;
    }

    return count != 0;
}

bool SoulStoneEx::IsBuyPageReq(Player* player, uint32 page)
{
    if (!player)
        return false;

    // ⚠️ 这里原先有一行 `uint32 const guid = player->GetGUID().GetCounter();` —— 是**迁移时
    //    多写的**(旧核心的 IsBuyPageReq 根本没有这一行), 而且本函数从头到尾用不到 guid
    //    (它只查 _SoulStoneExBuyReqDataMap 与 player 自己的物品/金币)。已删除:
    //    未使用的局部变量会触发 -Wunused-variable, 而本项目 CI 带 -Werror ⇒ **直接编译失败**。
    //    (同类但**保留**的是 AgainAddLoseBuff 里的 maxpage: 那是旧核心本来就有的死变量,
    //     为保留旧执行轨迹而留着, 并显式标了 [[maybe_unused]]。两者性质不同, 不要照搬。)

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneExBuyReqDataMap.find(page);
    if (itr == _SoulStoneExBuyReqDataMap.end())
        return false;

    bool send = false;

    std::ostringstream oss;

    oss << "购买魂玉第" << page << "页：\n";

    if (itr->second.itemid1 > 0 && itr->second.val1 > 0)
    {
        if (!player->HasItemCount(itr->second.itemid1, itr->second.val1))
        {
            oss << "需要物品：" << sCF->GetItemLink(itr->second.itemid1) << " * " << itr->second.val1 << "个\n";
            send = true;
        }
    }

    if (itr->second.itemid2 > 0 && itr->second.val2 > 0)
    {
        if (!player->HasItemCount(itr->second.itemid2, itr->second.val2))
        {
            oss << "需要物品：" << sCF->GetItemLink(itr->second.itemid2) << " * " << itr->second.val2 << "个\n";
            send = true;
        }
    }

    if (itr->second.itemid3 > 0 && itr->second.val3 > 0)
    {
        if (!player->HasItemCount(itr->second.itemid3, itr->second.val3))
        {
            oss << "需要物品：" << sCF->GetItemLink(itr->second.itemid3) << " * " << itr->second.val3 << "个\n";
            send = true;
        }
    }

    if (itr->second.itemid4 > 0 && itr->second.val4 > 0)
    {
        if (!player->HasItemCount(itr->second.itemid4, itr->second.val4))
        {
            oss << "需要物品：" << sCF->GetItemLink(itr->second.itemid4) << " * " << itr->second.val4 << "个\n";
            send = true;
        }
    }

    if (itr->second.itemid5 > 0 && itr->second.val5 > 0)
    {
        if (!player->HasItemCount(itr->second.itemid5, itr->second.val5))
        {
            oss << "需要物品：" << sCF->GetItemLink(itr->second.itemid5) << " * " << itr->second.val5 << "个\n";
            send = true;
        }
    }

    if (player->GetMoney() < itr->second.money)
    {
        oss << "需要金币：" << uint32(itr->second.money / GOLD);
        send = true;
    }

    // ⚠️ 旧核心读进来的 VIP / 军衔 / 转生 / 斗气值这 4 列**从未参与判定** —— 照抄不改
    //    (与序位 34 完全一致的既有行为, 见 features.txt)。
    if (send)
    {
        // 旧核心: ChatHandler(player->GetSession()).PSendSysMessage(oss.str().c_str());
        //   旧 PSendSysMessage 是 printf 风格, 把文本当格式串; 新核心有 string_view 重载
        //   (不做格式化), 直接传 std::string 更安全 —— 文本里若出现 '{' 也不会被解析。
        ChatHandler(player->GetSession()).PSendSysMessage(oss.str());
        return false;
    }

    player->PlayerTalkClass->ClearMenus();

    AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS_BUY, GOSSIP_ACTION_SSEX_BUY + page,
        "是否需要购买第" + std::to_string(page) + "页", 0, false);

    SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());

    return true;
}

// ==================================================================================================
// 玩家侧提示文本(旧核心是头文件里的 inline 实现)
// ==================================================================================================

void SoulStoneEx::SetPlayerMsg(Player* player, std::string msg)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    _SoulStoneExPlayerMsgMap[guid] = msg;
}

std::string SoulStoneEx::GetPlayerMsg(Player* player)
{
    if (!player)
        return "";

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    // 注意: 这里用 operator[] 会**插入**一个空串条目(旧核心同此行为 —— 每来一个 guid
    // 就多一行, 且从不清理)。为保持逐字等价, 不改用 find。
    return _SoulStoneExPlayerMsgMap[guid];
}

std::vector<std::string> SoulStoneEx::split(std::string str, std::string pattern)
{
    // 与序位 34 `SoulStone::split` 逐字相同的算法(已逐行比对确认), 这里直接复用其实现,
    // 避免同一算法在模块里存在两份、将来漂移。签名保持不变以便与旧核心逐行对照。
    return sSoulStone->split(std::move(str), std::move(pattern));
}

// ==================================================================================================
// GCAddon 注册(替代旧核心 GCAddon.cpp:426-476 的侵入式 if-else 链)
// ==================================================================================================

void SoulStoneEx::RegisterToGCAddon()
{
    // 旧核心 GCAddon.cpp:426-476 的 5 个分支。
    //
    // ⚠️ 返回值: 旧代码这 5 个分支**都没有 `return true`**, 一律落到 `OnRecv` 末尾的
    //    `return false`(只有 SSCEX_BUY_PAGE 的失败分支显式写了 `return false`, 与末尾同值)。
    //    而旧 ChatHandler.cpp:366 是 `if (lang == LANG_ADDON && sGCAddon->OnRecv(sender, msg)) return;`
    //    ⇒ 返回 false 时消息**不被拦截**, 会继续按普通聊天消息走一遍。
    //    本模块**如实保留**这个既有行为(疑似旧作者漏写 return true), 不擅自改成 true ——
    //    改成 true 会让这些 addon 消息不再被转发给公会/小队成员, 属于可观测的行为变化。
    //    影响面: LANG_ADDON 消息客户端不显示, 仅是"多转发一次", 无安全影响。
    //    详见 features.txt。
    sGCAddon->RegisterHandler("SSCEX_ITEM_TO_SLOT", [](Player* player, std::string const& msg) -> bool
    {
        LOG_DEBUG("modules.mod-zh-chars", "收到魂玉扩展操作码5: {}", msg);
        std::string const str = sGCAddon->SplitStr(msg, 1);
        std::vector<std::string> const vec = sSoulStoneEx->split(str, "#");

        // ⚠️ 必须走 SoulStoneSplitUInt: 旧核心写 `vec[2]` 时, 一条不带 '#' 的消息就能越界读
        //    (见 SoulStone.h 里该函数的注释与实证)。
        uint32 const page = SoulStoneSplitUInt(vec, 0);
        uint32 const slot = SoulStoneSplitUInt(vec, 1);
        uint32 const item = SoulStoneSplitUInt(vec, 2);

        LOG_DEBUG("modules.mod-zh-chars", "SoulStoneEx page = {}, slot = {}, item = {}", page, slot, item);

        sSoulStoneEx->CanInSetToSlot(player, page, slot, item, str);
        return false;
    }, "魂玉扩展-镶嵌");

    sGCAddon->RegisterHandler("SSCEX_REMOVE_SLOT_ITEM", [](Player* player, std::string const& msg) -> bool
    {
        LOG_DEBUG("modules.mod-zh-chars", "收到魂玉扩展操作码4: {}", msg);
        std::string const str = sGCAddon->SplitStr(msg, 1);
        std::vector<std::string> const vec = sSoulStoneEx->split(str, "#");

        uint32 const page = SoulStoneSplitUInt(vec, 0);
        uint32 const slot = SoulStoneSplitUInt(vec, 1);

        sSoulStoneEx->CanRemoveSlot(player, page, slot, str);
        return false;
    }, "魂玉扩展-拆卸");

    sGCAddon->RegisterHandler("SSCEX_LIMIT", [](Player* player, std::string const& msg) -> bool
    {
        if (sGCAddon->SplitStr(msg, 1) == "VAL")
        {
            LOG_DEBUG("modules.mod-zh-chars", "收到魂玉扩展操作码1");
            sSoulStoneEx->SendMutualData(player);
        }
        return false;
    }, "魂玉扩展-页数上限");

    sGCAddon->RegisterHandler("SSCEX_ACTI", [](Player* player, std::string const& msg) -> bool
    {
        if (sGCAddon->SplitStr(msg, 1) == "ISOK")
        {
            LOG_DEBUG("modules.mod-zh-chars", "收到魂玉扩展操作码2");
            sSoulStoneEx->SendAllActiData(player);
        }
        return false;
    }, "魂玉扩展-已激活页");

    sGCAddon->RegisterHandler("SSCEX_BUY_PAGE", [](Player* player, std::string const& msg) -> bool
    {
        LOG_DEBUG("modules.mod-zh-chars", "收到魂玉扩展操作码3");
        std::string const str = sGCAddon->SplitStr(msg, 1);
        uint32 const page = uint32(atoi(str.c_str()));

        if (!sSoulStoneEx->IsBuyPageReq(player, page))
        {
            // 旧核心在这里显式写了一句 `return false`, 与函数末尾的 `return false` 同值
            // (疑似作者本意是 `return true` 却漏了) —— 照抄结构, 不擅自改动, 详见本节开头。
            return false;
        }
        return false;
    }, "魂玉扩展-购买页");

    // 本序位**不注册数据段** —— 旧 GCAddon::SendAllData / SendDBData 里没有魂玉扩展数据
    // (客户端主动发 SSCEX_LIMIT 索取)。不要"顺手"加一个 RegisterDataSender。
}
