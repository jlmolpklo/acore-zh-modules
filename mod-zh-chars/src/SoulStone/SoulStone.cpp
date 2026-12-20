#include "SoulStone.h"

#include <cstddef>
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
#include "SpellMgr.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 序位 34 SoulStone —— 数据层 + 业务层
//
// 与旧核心 Custom/SoulStone/SoulStone.cpp 逐函数对应。替换只有以下六类(其余逐字照抄):
//
//   [API] 旧核心 -> 新核心
//     WorldDatabase.PQuery(sql)                     -> WorldDatabase.Query(sql)
//     WorldDatabase.PExecute(sql, ...)              -> WorldDatabase.Execute(sql, ...)   ({} 占位)
//     fields[i].GetUInt32() / GetInt32()            -> fields[i].Get<uint32>() / Get<int32>()
//     fields[i].GetString()                         -> fields[i].Get<std::string>()
//     player->GetGUIDLow()                          -> player->GetGUID().GetCounter()
//     player->GetGUID()(赋给 uint32)                -> player->GetGUID().GetCounter()
//     sWorld->GetAllSessions()                      -> sWorldSessionMgr->GetAllSessions()
//     sLog->outString("...%u...", n)                -> LOG_INFO/LOG_DEBUG("...{}...", n)
//     player->ADD_GOSSIP_ITEM_EXTENDED(...)         -> AddGossipItemFor(player, ...)  (6 参重载)
//     player->SEND_GOSSIP_MENU(text, guid)          -> SendGossipMenuFor(player, text, guid)
//     player->PlayerTalkClass->ClearMenus()         -> 不变(新核心同名同形)
//
//   [侵入] GCAddon.cpp:375-425 的 5 个 SSC_* if-else 分支 -> RegisterToGCAddon() 里的
//          sGCAddon->RegisterHandler(...)。**返回值照抄旧核心**: 旧代码这 5 个分支
//          **都没有 `return true`**, 一律落到函数末尾的 `return false`
//          ⇒ 旧行为是"消息不被拦截清除"(详见 RegisterToGCAddon 的注释)。
//
//   [侵入] Player.cpp:20650 的 `sSoulStone->SavePlayerAllDate(this)` -> PLAYERHOOK_ON_SAVE,
//          见 SoulStoneHooks.cpp。注意新旧**位置不同**(旧在 SaveToDB 末尾, 新在开头),
//          但二者写的是**世界库**、而 SaveToDB 的事务是角色库, 互不影响 ⇒ 语义等价。
//          另外新核心多了 `if (!create)` 守卫; 建号时 map 里还没有该 guid 的行,
//          SavePlayerAllDate 的循环本就空转 ⇒ 等价(见 SoulStoneHooks.cpp 注释)。
//
//   [状态] 旧核心的 4 个 map 是文件级全局 -> 类内私有成员 + std::recursive_mutex
//          (理由见 SoulStone.h 文件头"线程安全")。
//
//   [日志] 逐条对照见 features.txt 的"日志变更"表: 4 条 Load 汇总保留为 LOG_INFO;
//          有诊断价值的降为 LOG_DEBUG; 纯刷屏的删除(例如 GetPlayerMaxPage 循环内的
//          "读取玩家页面数据 %d" —— 它在**每次**调用里按行打印)。
//
//   [死代码] OnPlayerChatAddon / ReLoad / SavePlayerSlotToBase / AgainAddLoseBuff /
//          GetExActiId —— 见 SoulStone.h 文件头的清单, 本文件只保留实现不调用。
// ==================================================================================================

namespace
{
    // 旧核心 `SoulStone::split` 的算法(逐字照抄, 含"末尾空段"语义)。
    // 注意它与 mod-zh-base 的全局 `SplitStr` **不等价**: 后者用 `if (pos > start)` 丢弃空段。
    // 本函数的输入("page#slot#item")不含空段, 二者结果相同, 但既然旧核心用的是这一份,
    // 就继续用这一份, 免得将来某处输入带空段时行为悄悄变了。
    std::vector<std::string> SplitByPattern(std::string const& str, std::string const& pattern)
    {
        std::vector<std::string> result;
        std::string::size_type pos;
        std::string buff = str + pattern;
        int size = int(buff.size());

        for (int i = 0; i < size; i++)
        {
            pos = buff.find(pattern, size_t(i));
            if (pos < size_t(size))
            {
                result.push_back(buff.substr(size_t(i), pos - size_t(i)));
                i = int(pos + pattern.size() - 1);
            }
        }
        return result;
    }

    // 旧核心 `setPlayerDataForPage` 里 7 段完全重复的代码(itemid1..itemid7 各一遍):
    //     if (itemid) if (ItemTemplate const* p = sObjectMgr->GetItemTemplate(itemid))
    //         for (i < MAX_ITEM_PROTO_SPELLS) if (SpellInfo const* info = sSpellMgr->GetSpellInfo(...))
    //             { if (player->HasAura(info->Id)) continue; player->CastSpell(player, info->Id); }
    // 提成局部函数后按 itemid1..itemid7 的**原顺序**依次调用, 副作用与顺序完全一致。
    void ApplyPageSlotBuff(Player* player, uint32 itemid)
    {
        if (!itemid)
            return;

        ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(itemid);
        if (!pProto)
            return;

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(pProto->Spells[i].SpellId);
            if (!info)
                continue;

            if (player->HasAura(info->Id))
                continue;

            player->CastSpell(player, info->Id);
        }
    }

    // 旧核心 `AddOrRemovePlayerBuff` 的"按物品模板前 3 个法术位施放"片段(SS_XQ / SS_FG 共用)。
    // 比旧核心多一句空指针守卫: 旧写法在 itemid == 0 且 t == SS_XQ 时会解引用空模板(崩服),
    // 虽然现有的两条调用路径都先校验过模板存在、走不到那个分支, 但守卫对正常路径零影响,
    // 故保留为纯防御(这是本序位**唯一**一处刻意偏离旧核心的地方, 见 features.txt)。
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

void SoulStone::Load()
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    _SoulStonePlayerDataMap.clear();

    QueryResult result = WorldDatabase.Query(
        "SELECT 玩家GUID,页面,插槽1物品ID,插槽2物品ID,插槽3物品ID,插槽4物品ID,插槽5物品ID,插槽6物品ID,"
        "是否激活页面属性 FROM 玩家魂玉记录表");

    if (result)
    {
        uint32 count = 0;
        do
        {
            Field* fields = result->Fetch();

            SoulStonePlayerData td;

            td.guid = fields[0].Get<uint32>();
            td.page = fields[1].Get<uint32>();
            td.itemid1 = fields[2].Get<uint32>();
            td.itemid2 = fields[3].Get<uint32>();
            td.itemid3 = fields[4].Get<uint32>();
            td.itemid4 = fields[5].Get<uint32>();
            td.itemid5 = fields[6].Get<uint32>();
            td.itemid6 = fields[7].Get<uint32>();
            td.itemid7 = fields[8].Get<uint32>();

            _SoulStonePlayerDataMap.insert({ td.guid, td });
            ++count;

        } while (result->NextRow());

        LOG_INFO("server.loading", "======加载玩家魂玉记录表 {} 条数据======", count);
    }

    _SoulStoneBuyReqDataMap.clear();

    QueryResult results = WorldDatabase.Query(
        "SELECT 页面,需求物品1,数量1,需求物品2,数量2,需求物品3,数量3,需求物品4,数量4,需求物品5,数量5,"
        "VIP,军衔,转生,斗气值,金币,激活给予BUFF的物品ID FROM 魂玉页面购买需求激活表");

    if (results)
    {
        uint32 count = 0;
        do
        {
            Field* fields = results->Fetch();

            SoulStoneBuyReqData td;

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

            _SoulStoneBuyReqDataMap.insert({ td.page, td });

            ++count;

        } while (results->NextRow());

        LOG_INFO("server.loading", "======加载魂玉页面购买需求激活表 {} 条数据======", count);
    }

    _SoulStoneItemTypeMap.clear();

    QueryResult resultss = WorldDatabase.Query("SELECT 物品ID,物品类型ID,页数 FROM 魂玉类型表");

    if (resultss)
    {
        uint32 count = 0;
        do
        {
            Field* fields = resultss->Fetch();

            SoulStoneItemType td;

            uint32 itemid = fields[0].Get<uint32>();
            td.type = uint32(fields[1].Get<int32>());
            td.page = uint32(fields[2].Get<int32>());

            _SoulStoneItemTypeMap.insert({ itemid, td });

            ++count;

        } while (resultss->NextRow());

        LOG_INFO("server.loading", "======加载魂玉类型表 {} 条数据======", count);
    }

    // `__通用配置` 是 mod-zh-base 建的**框架级**表(ID = 100 = ST_SS「魂玉开关」)。
    // 这里刻意继续用旧核心的**裸 SQL**而不是 sSwitch->GetParam(ST_SS), 原因:
    //   mod-zh-base 的 Switch 只在 WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE 装载一次,
    //   而本函数的钩子是 WORLDHOOK_ON_AFTER_CONFIG_LOAD(启动 + `.reload config` 都会跑)
    //   ⇒ 用 sSwitch 会在 `.reload config` 时读到**上一次**的旧值。裸 SQL 每次都拿最新的。
    // (本表不由本模块建, 已在 sql/base/verify_exempt.txt 登记。)
    QueryResult resultssss = WorldDatabase.Query("SELECT 参数 FROM __通用配置 WHERE ID = 100");

    if (resultssss)
    {
        Field* fields = resultssss->Fetch();
        limitpageval = uint32(atoi(fields[0].Get<std::string>().c_str()));

        LOG_INFO("server.loading", "=======魂玉（固定激活版本）初始化页面数量为：{}", limitpageval);
    }
}

// 重载
void SoulStone::ReLoad()
{
    // ⚠️ 死代码: 旧核心全仓没有 `sSoulStone->ReLoad()` 的调用点。保留实现(将来 GM 命令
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

void SoulStone::SendMutualData(Player* player)
{
    if (!player)
        return;

    // 这里刻意只把 limitpageval 的读取放进锁里, 后面整段(取 maxpage + 逐页下发)都在锁外 ——
    // 被调用的 GetPlayerMaxPage / SendPlayerDataForPage 自己会加锁, 且它们各自只需很短的临界区。
    uint32 p;
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        p = limitpageval;
    }

    if (!p)
    {
        sGCAddon->SendPacketTo(player, "SSS_LIMIT_VAL", std::to_string(p));
        return;
    }

    uint32 const num = GetPlayerMaxPage(player);

    std::string const val = std::to_string(num);
    LOG_DEBUG("modules.mod-zh-chars", "SoulStone::SendMutualData num = {} val = {}", num, val);
    sGCAddon->SendPacketTo(player, "SSS_LIMIT_VAL", val);

    // ★ 已修复的旧核心缺陷 (c): 旧核心的循环变量是 `uint8 i`, 而上界是 `num + 1` —— 当该玩家
    //   的行数达到 255 时 `++i` 会回绕成 0, 形成**死循环**(卡死跑这张地图的线程)。
    //   触发条件是"某玩家拥有 >= 255 页", 而每页都要在 `魂玉页面购买需求激活表` 里配好需求
    //   才买得到 ⇒ 现实几乎不可达; 但代价是**挂服**, 不值得赌, 改用 uint32 后上界不再回绕。
    for (uint32 i = 1; i < num + 1; ++i)
        SendPlayerDataForPage(player, i);
}

void SoulStone::SendPlayerDataForPage(Player* player, uint32 page)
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
        for (auto const& itr : _SoulStonePlayerDataMap)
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
            sGCAddon->SendPacketTo(player, "SSS_XQ_FG", ss.str());
        }
    }
}

void SoulStone::SendAllActiData(Player* player)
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

void SoulStone::SendActiDataToClient(Player* player, uint32 page)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    std::ostringstream ss;

    uint32 itemid = GetPageActi(page);

    std::string itemlink = sCF->GetItemLink(itemid);

    ss << page << "#" << itemid << "#" << itemlink;

    sGCAddon->SendPacketTo(player, "SSS_ACTI_VAL", ss.str());
}

void SoulStone::SendUnActiDataToClient(Player* player, uint32 page)
{
    // 不触碰任何 map ⇒ 无需加锁
    sGCAddon->SendPacketTo(player, "SSS_ACTI_UN", std::to_string(page));
}

void SoulStone::SendBuyIsOkPage(Player* player, uint32 page)
{
    // 不触碰任何 map ⇒ 无需加锁
    std::string const p = std::to_string(page);

    sGCAddon->SendPacketTo(player, "SSS_BUY_PAGE", p);
}

// ==================================================================================================
// 存档
// ==================================================================================================

void SoulStone::SavePlayerAllDate(Player* player)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStonePlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page == 0)
            continue;

        WorldDatabase.Execute(
            "REPLACE INTO 玩家魂玉记录表(玩家GUID,页面,插槽1物品ID,插槽2物品ID,插槽3物品ID,插槽4物品ID,"
            "插槽5物品ID,插槽6物品ID,是否激活页面属性)VALUES({},{},{},{},{},{},{},{},{})",
            itr.second.guid, itr.second.page, itr.second.itemid1, itr.second.itemid2, itr.second.itemid3,
            itr.second.itemid4, itr.second.itemid5, itr.second.itemid6, itr.second.itemid7);
    }
}

void SoulStone::CreatePlayerDate(Player* player)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (uint32 i = 1; i < limitpageval + 1; ++i)
    {
        SoulStonePlayerData td;
        td.guid = guid;
        td.page = i;
        td.itemid1 = 0;
        td.itemid2 = 0;
        td.itemid3 = 0;
        td.itemid4 = 0;
        td.itemid5 = 0;
        td.itemid6 = 0;
        td.itemid7 = 0;

        _SoulStonePlayerDataMap.insert({ td.guid, td });
    }

    SavePlayerAllDate(player);
}

void SoulStone::UpdatePlayerDate(Player* player)
{
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 count = 0;

    for (auto const& itr : _SoulStonePlayerDataMap)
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
        SoulStonePlayerData td;
        td.guid = guid;
        td.page = i;
        td.itemid1 = 0;
        td.itemid2 = 0;
        td.itemid3 = 0;
        td.itemid4 = 0;
        td.itemid5 = 0;
        td.itemid6 = 0;
        td.itemid7 = 0;

        _SoulStonePlayerDataMap.insert({ td.guid, td });
    }

    SavePlayerAllDate(player);
}

void SoulStone::SavePlayerSlotToSTL(Player* player, uint32 page, uint32 slot, uint32 itemid)
{
    if (!player)
        return;

    if (slot > 6)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto& itr : _SoulStonePlayerDataMap)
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
}

void SoulStone::SavePlayerSlotToBase(Player* player, uint32 page, uint32 slot, uint32 itemid)
{
    // ⚠️ 死代码: 唯一调用点(旧 :284)被注释掉。保留实现, 不调用。
    //    那 6 条 REPLACE 只列 3 列 ⇒ 会把同行其它列重置为默认值, 这大概率正是旧作者
    //    注释掉它的原因; 这里照抄列清单, 不做"补全"。
    if (!player)
        return;

    if (slot > 6)
        return;

    if (page == 0)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStonePlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        switch (slot)
        {
            case 1:
                WorldDatabase.Execute("REPLACE INTO 玩家魂玉记录表(玩家GUID,页面,插槽1物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 2:
                WorldDatabase.Execute("REPLACE INTO 玩家魂玉记录表(玩家GUID,页面,插槽2物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 3:
                WorldDatabase.Execute("REPLACE INTO 玩家魂玉记录表(玩家GUID,页面,插槽3物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 4:
                WorldDatabase.Execute("REPLACE INTO 玩家魂玉记录表(玩家GUID,页面,插槽4物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 5:
                WorldDatabase.Execute("REPLACE INTO 玩家魂玉记录表(玩家GUID,页面,插槽5物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            case 6:
                WorldDatabase.Execute("REPLACE INTO 玩家魂玉记录表(玩家GUID,页面,插槽6物品ID)VALUES({},{},{})",
                    guid, page, itemid);
                return;
            default:
                break;
        }
    }
}

// ==================================================================================================
// BUFF 增删
// ==================================================================================================

void SoulStone::AddOrRemovePlayerBuff(Player* player, uint32 itemid, uint32 olditemid, SoulStoneSlotType t)
{
    // 本函数不触碰任何 map ⇒ 无需加锁。但它会 player->CastSpell / RemoveAura,
    // 从而触发 ScriptMgr 钩子(其它模块的钩子可能绕回本类) —— 这正是本类用
    // recursive_mutex 的原因之一, 见 SoulStone.h 文件头。
    ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(itemid);
    ItemTemplate const* pProts = sObjectMgr->GetItemTemplate(olditemid);

    if (itemid != 0 && !pProto)
        return;

    if (olditemid != 0 && !pProts)
        return;

    // 覆盖: 先摘掉"旧物品"的法术光环, 再施放"新物品"的法术。
    if (t == SS_FG)
    {
        if (olditemid == 0)
            return;

        // ★ 已修复的旧核心缺陷 (f): 旧核心直接解引用 pProto / pProts。`olditemid != 0` 时
        //   pProts 必非空(上面第二道守卫保证了), 但 **pProto 在 `itemid == 0` 时是空指针**
        //   (第一道守卫 `if (itemid != 0 && !pProto)` 只在非 0 时才要求查得到)⇒ 解引用崩服。
        //   序位 35 的同名分支早就补了这句守卫, 基础版一直漏着 ⇒ 本次补齐, 两版对称。
        //   对正常路径零影响(itemid/olditemid 都非 0 且都查得到时, 两个指针本来就非空)。
        if (!pProto || !pProts)
            return;

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            _Spell const& spellData = pProto->Spells[i];
            _Spell const& spellDatas = pProts->Spells[i];

            // no spell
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
    if (t == SS_XQ)
    {
        CastItemSpells(player, pProto);
    }

    // 拆卸: 只摘掉"旧物品"的法术光环。
    if (t == SS_CX)
    {
        // ★ 已修复的旧核心缺陷 (f): 与上面 (SS_FG) 分支同一个洞 —— 本函数开头的守卫明确
        //   **放行 olditemid == 0**, 此时 pProts 是空指针, 走进循环即崩服。
        //   可达路径(**不是纯理论**): 核心 MiscHandler.cpp:100 要求 gossipListId 必须仍在
        //   **服务端存储的菜单**里, 而本模块的 +3 分支点击后**没有清菜单** ⇒ 玩家可以**重放
        //   同一个 CMSG_GOSSIP_SELECT_OPTION 包**; 此时插槽已被第一次点击清空,
        //   GetOldItemId 返回 0 ⇒ olditemid == 0 走到这里。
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

// ==================================================================================================
// 页面购买 / 激活
// ==================================================================================================

void SoulStone::PlayerBuyPage(Player* player, uint32 page)
{
    // 这个好像不能放到这里 要放到判定是否有购买需求那里 首位  然后这里最底下 或许要放个 发送激活操作码到客户端

    // ★ 已修复的旧核心缺陷 (e): 旧核心的守卫是 `page > GetPlayerMaxPage(player) + 1`, 而紧挨着
    //   它上面那句注释写的是"要按顺序购买页面" —— 即作者意图是"只能买下一页"。但这个条件只挡住了
    //   **跳号**(page > maxpage + 1), **没挡住"重复购买已拥有的页"**(page <= maxpage)。
    //   而 page 是**客户端可控**的(见 SoulStoneHooks.cpp: `page = action - GOSSIP_ACTION_SS_BUY`,
    //   服务端无二次校验)⇒ 玩家可以直接发 page = 1 把已经拥有的页再买一次, 后果是
    //   **再扣一次需求 + 插入同页的第二行**, 等于花钱买一个已有的空页。
    //   修复: 条件改成"只允许买下一个尚未拥有的页", 与那句注释的意图一致。
    //   附带: 这也守住了 (b) 修复所依赖的不变量 —— "页号从 1 连续分配、count 即当前最大页号",
    //   而 PlayerBuyPage 正是维持该不变量的另一个入口(另一个是 CreatePlayerDate)。
    if (page != GetPlayerMaxPage(player) + 1)
    {
        // 提示要按顺序购买页面
        return;
    }

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    RemoveReq(player, page);

    uint32 const guid = player->GetGUID().GetCounter();

    SoulStonePlayerData td;
    td.guid = guid;
    td.page = page;
    td.itemid1 = 0;
    td.itemid2 = 0;
    td.itemid3 = 0;
    td.itemid4 = 0;
    td.itemid5 = 0;
    td.itemid6 = 0;
    td.itemid7 = 0;

    _SoulStonePlayerDataMap.insert({ td.guid, td });

    SendBuyIsOkPage(player, page);
}

void SoulStone::SetActi(Player* player, uint32 page)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 Actiid = GetPageActi(page);

    if (Actiid != 0)
    {
        ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(Actiid);

        if (!pProto)
        {
            // 可以写提示语句
            return;
        }

        CastItemSpells(player, pProto);

        uint32 itemid7 = GetPageActi(page);

        SetActiId(player, page, itemid7);

        SendActiDataToClient(player, page);
    }
}

void SoulStone::RemoveActi(Player* player, uint32 page)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 Actiid = GetPageActi(page);

    if (Actiid != 0)
    {
        ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(Actiid);

        if (!pProto)
        {
            // 可以写提示语句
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

void SoulStone::SetActiId(Player* player, uint32 page, uint32 itemid)
{
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    // 旧核心不 break: 同一 guid+page 的**所有**行都会被写入。
    for (auto& itr : _SoulStonePlayerDataMap)
    {
        if (itr.first != guid)
            continue;

        if (itr.second.page != page)
            continue;

        itr.second.itemid7 = itemid;
    }
}

void SoulStone::RemoveReq(Player* player, uint32 page)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneBuyReqDataMap.find(page);
    if (itr == _SoulStoneBuyReqDataMap.end())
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

    player->SetMoney(player->GetMoney() - (itr->second.money));
}

bool SoulStone::CanSetActi(Player* player, uint32 page)
{
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStonePlayerDataMap)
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

bool SoulStone::IsActi(Player* player, uint32 page)
{
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStonePlayerDataMap)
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

// ==================================================================================================
// gossip 菜单构建
// ==================================================================================================

void SoulStone::CanInSetToSlot(Player* player, uint32 page, uint32 slot, uint32 itemid, std::string msg)
{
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

    uint32 newitemtype = GetItemType(itemid);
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
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS_ERR, GOSSIP_ACTION_SS_ERR,
            sstr.str(), 0, false);
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
        return;
    }

    uint32 olditemid = 0;

    std::ostringstream ss;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        for (auto const& itr : _SoulStonePlayerDataMap)
        {
            if (itr.first != guid)
                continue;

            bool send = false;

            if (itr.second.page == page)
            {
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
                AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS_ERR, GOSSIP_ACTION_SS_ERR,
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
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS, GOSSIP_ACTION_SS + 1,
            ss.str(), 0, false);
        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
    }
    else
    {
        if (ItemTemplate const* pProt = sObjectMgr->GetItemTemplate(olditemid))
        {
            ss << sCF->GetItemLink(itemid) << pProto->Name1.c_str() << "是否替换插槽内的"
               << sCF->GetItemLink(olditemid) << pProt->Name1.c_str();
            AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS, GOSSIP_ACTION_SS + 2,
                ss.str(), 0, false);
            SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());
        }
    }

    std::ostringstream str;

    str << msg << "#" << sCF->GetItemLink(itemid);

    SetPlayerMsg(player, str.str());
}

void SoulStone::CanRemoveSlot(Player* player, uint32 page, uint32 slot, std::string msg)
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

        for (auto const& itr : _SoulStonePlayerDataMap)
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

    if (!pProt)
        return;

    ss << "是否拆卸此插槽中的" << sCF->GetItemLink(olditemid) << pProt->Name1.c_str();

    AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS, GOSSIP_ACTION_SS + 3,
        ss.str(), 0, false);

    SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());

    std::ostringstream str;

    str << msg << "#" << std::to_string(olditemid);

    SetPlayerMsg(player, str.str());
}

// ==================================================================================================
// 查询
// ==================================================================================================

uint32 SoulStone::GetPlayerMaxPage(Player* player)
{
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 count = 0;

    // 旧核心在循环体内还有一句 sLog->outString("读取玩家页面数据 %d", ...) —— 按行打印,
    // 每次调用都会刷屏, 这里删除(见 features.txt 的"日志变更"表)。
    for (auto const& itr : _SoulStonePlayerDataMap)
    {
        if (itr.first == guid)
            ++count;
    }

    return count;
}

uint32 SoulStone::GetItemType(uint32 itemid)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneItemTypeMap.find(itemid);

    if (itr != _SoulStoneItemTypeMap.end())
        return itr->second.type;

    return 0;
}

int32 SoulStone::GetItemPage(uint32 itemid)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneItemTypeMap.find(itemid);

    if (itr != _SoulStoneItemTypeMap.end())
        return int32(itr->second.page);

    return -1;
}

uint32 SoulStone::GetPageActi(uint32 page)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneBuyReqDataMap.find(page);

    if (itr != _SoulStoneBuyReqDataMap.end())
        return itr->second.jihuoshuxingid;

    return 0;
}

uint32 SoulStone::GetOldItemId(Player* player, uint32 page, uint32 slot)
{
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStonePlayerDataMap)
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

bool SoulStone::IfSoulStoneItem(uint32 item)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneItemTypeMap.find(item);
    return itr != _SoulStoneItemTypeMap.end();
}

bool SoulStone::IsData(Player* player)
{
    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    uint32 count = 0;

    for (auto const& itr : _SoulStonePlayerDataMap)
    {
        if (itr.second.guid == guid)
            ++count;
    }

    return count != 0;
}

bool SoulStone::IsBuyPageReq(Player* player, uint32 page)
{
    if (!player)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto itr = _SoulStoneBuyReqDataMap.find(page);
    if (itr == _SoulStoneBuyReqDataMap.end())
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

    if (send)
    {
        // 旧核心: ChatHandler(player->GetSession()).PSendSysMessage(oss.str().c_str());
        //   旧 PSendSysMessage 是 printf 风格, 把文本当格式串; 新核心有 string_view 重载
        //   (不做格式化), 直接传 std::string 更安全 —— 文本里若出现 '{' 也不会被解析。
        ChatHandler(player->GetSession()).PSendSysMessage(oss.str());
        return false;
    }

    player->PlayerTalkClass->ClearMenus();

    AddGossipItemFor(player, GOSSIP_ICON_VENDOR, "", GOSSIP_SENDER_SEC_SS_BUY, GOSSIP_ACTION_SS_BUY + page,
        "是否需要购买第" + std::to_string(page) + "页", 0, false);

    SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, player->GetGUID());

    return true;
}

// ==================================================================================================
// 玩家侧提示文本(旧核心是头文件里的 inline 实现)
// ==================================================================================================

void SoulStone::SetPlayerMsg(Player* player, std::string msg)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    _SoulStonePlayerMsgMap[guid] = msg;
}

std::string SoulStone::GetPlayerMsg(Player* player)
{
    if (!player)
        return "";

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    // 注意: 这里用 operator[] 会**插入**一个空串条目(旧核心同此行为 —— 每来一个 guid
    // 就多一行, 且从不清理)。为保持逐字等价, 不改用 find。
    return _SoulStonePlayerMsgMap[guid];
}

std::vector<std::string> SoulStone::split(std::string str, std::string pattern)
{
    return SplitByPattern(str, pattern);
}

// ==================================================================================================
// 登录补 BUFF
// ==================================================================================================

void SoulStone::setPlayerDataForPage(Player* player)
{
    if (!player)
        return;

    uint32 const guid = player->GetGUID().GetCounter();

    // 锁内把该玩家的 7 个物品 ID 取出来, 锁外再施法 —— 施法会触发 ScriptMgr 钩子,
    // 尽量别让它发生在临界区里。
    std::vector<uint32> itemids;
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        for (auto const& itr : _SoulStonePlayerDataMap)
        {
            if (itr.first != guid)
                continue;

            itemids.push_back(itr.second.itemid1);
            itemids.push_back(itr.second.itemid2);
            itemids.push_back(itr.second.itemid3);
            itemids.push_back(itr.second.itemid4);
            itemids.push_back(itr.second.itemid5);
            itemids.push_back(itr.second.itemid6);
            itemids.push_back(itr.second.itemid7);
        }
    }

    for (uint32 const itemid : itemids)
        ApplyPageSlotBuff(player, itemid);
}

void SoulStone::AgainAddLoseBuff(Player* player)
{
    // ⚠️ 死代码: 旧核心全仓没有调用点。保留实现。
    //    旧核心此处取了 maxpage 却从未使用 —— 保留这次调用以维持与旧核心相同的执行轨迹,
    //    [[maybe_unused]] 仅为抑制 CI 的 -Wunused-variable(-Werror)。
    [[maybe_unused]] uint32 const maxpage = GetPlayerMaxPage(player);

    uint32 const guid = player->GetGUID().GetCounter();

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    for (auto const& itr : _SoulStonePlayerDataMap)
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
        // (那是 setPlayerDataForPage 才有的) —— 不要混淆, 照抄。
        ItemTemplate const* protos[7] = { p1, p2, p3, p4, p5, p6, p7 };

        for (ItemTemplate const* proto : protos)
        {
            if (!proto)
                continue;

            CastItemSpells(player, proto);
        }
    }
}

// ==================================================================================================
// GCAddon 接线
// ==================================================================================================

void SoulStone::RegisterToGCAddon()
{
    // 旧核心 GCAddon.cpp:375-425 的 5 个分支。
    //
    // ⚠️ 返回值: 旧代码这 5 个分支**都没有 `return true`**, 一律落到 `OnRecv` 末尾的
    //    `return false`(只有 SSC_BUY_PAGE 的失败分支显式写了 `return false`, 与末尾同值)。
    //    而旧 ChatHandler.cpp:366 是 `if (lang == LANG_ADDON && sGCAddon->OnRecv(sender, msg)) return;`
    //    ⇒ 返回 false 时消息**不被拦截**, 会继续按普通聊天消息走一遍。
    //    本模块**如实保留**这个既有行为(疑似旧作者漏写 return true), 不擅自改成 true ——
    //    改成 true 会让这些 addon 消息不再被转发给公会/小队成员, 属于可观测的行为变化。
    //    影响面: LANG_ADDON 消息客户端不显示, 仅是"多转发一次", 无安全影响。
    //    详见 features.txt。
    sGCAddon->RegisterHandler("SSC_ITEM_TO_SLOT", [](Player* player, std::string const& msg) -> bool
    {
        LOG_DEBUG("modules.mod-zh-chars", "收到魂玉操作码5: {}", msg);
        std::string const str = sGCAddon->SplitStr(msg, 1);
        std::vector<std::string> const vec = sSoulStone->split(str, "#");

        // ⚠️ 必须走 SoulStoneSplitUInt: 旧核心写 `vec[2]` 时, 一条不带 '#' 的消息就能越界读
        //    (见 SoulStone.h 里该函数的注释)。
        uint32 const page = SoulStoneSplitUInt(vec, 0);
        uint32 const slot = SoulStoneSplitUInt(vec, 1);
        uint32 const item = SoulStoneSplitUInt(vec, 2);

        sSoulStone->CanInSetToSlot(player, page, slot, item, str);
        return false;
    }, "魂玉-镶嵌");

    sGCAddon->RegisterHandler("SSC_REMOVE_SLOT_ITEM", [](Player* player, std::string const& msg) -> bool
    {
        LOG_DEBUG("modules.mod-zh-chars", "收到魂玉操作码4: {}", msg);
        std::string const str = sGCAddon->SplitStr(msg, 1);
        std::vector<std::string> const vec = sSoulStone->split(str, "#");

        uint32 const page = SoulStoneSplitUInt(vec, 0);
        uint32 const slot = SoulStoneSplitUInt(vec, 1);

        sSoulStone->CanRemoveSlot(player, page, slot, str);
        return false;
    }, "魂玉-拆卸");

    sGCAddon->RegisterHandler("SSC_LIMIT", [](Player* player, std::string const& msg) -> bool
    {
        if (sGCAddon->SplitStr(msg, 1) == "VAL")
        {
            LOG_DEBUG("modules.mod-zh-chars", "收到魂玉操作码1");
            sSoulStone->SendMutualData(player);
        }
        return false;
    }, "魂玉-页数上限");

    sGCAddon->RegisterHandler("SSC_ACTI", [](Player* player, std::string const& msg) -> bool
    {
        if (sGCAddon->SplitStr(msg, 1) == "ISOK")
        {
            LOG_DEBUG("modules.mod-zh-chars", "收到魂玉操作码2");
            sSoulStone->SendAllActiData(player);
        }
        return false;
    }, "魂玉-已激活页");

    sGCAddon->RegisterHandler("SSC_BUY_PAGE", [](Player* player, std::string const& msg) -> bool
    {
        LOG_DEBUG("modules.mod-zh-chars", "收到魂玉操作码3");
        std::string const str = sGCAddon->SplitStr(msg, 1);
        uint32 const page = uint32(atoi(str.c_str()));

        if (!sSoulStone->IsBuyPageReq(player, page))
        {
            // 旧核心在这里显式写了一句 `return false`, 与函数末尾的 `return false` 同值
            // (疑似作者本意是 `return true` 却漏了) —— 照抄结构, 不擅自改动, 详见本节开头。
            return false;
        }
        return false;
    }, "魂玉-购买页");

    // 本序位**不注册数据段**: 旧 GCAddon::SendAllData / SendDBData 里没有 SoulStone 数据
    // (魂玉数据由客户端主动发 SSC_LIMIT 索取), 见 SoulStone.h 文件头。
}

// ==================================================================================================
// 数据表决策(与 sql/base/mod_zh_chars_world.sql 的"序位 34"节一一对应)
//
// A) 三张自管表 —— 全部**沿用中文表名、零迁移、不 DROP**
//      `玩家魂玉记录表` / `魂玉页面购买需求激活表` / `魂玉类型表`
//    依据: 旧 SoulStone.cpp 的 4 条 SELECT 与 7 条 REPLACE 直接写中文表名与中文列名,
//    源码里**没有 CONFIG_ZHCN_DB 双分支** ⇒ 中文名就是线上真实表名(线上跑在 ZHCN_DB = true)。
//    仓库里也搜不到这三张表的任何 DDL/INSERT ⇒ 纯线上运维手工维护的存量表。
//    ⚠️ 特别注意: `玩家魂玉记录表` 存的是**玩家数据**, 但它住在**世界库**里
//       (旧核心用的是 WorldDatabase) —— 这是旧核心的设计选择, 不要"顺手"挪到角色库,
//       挪了就要写跨库搬迁块, 且与线上现状不符。
//
// B) `__通用配置` —— **不建表**
//    它是 mod-zh-base 建的框架级表(mod_zh_base_world_switch.sql), 本模块只读 ID = 100
//    (= ST_SS「魂玉开关」)那一行的 `参数`。已在 sql/base/verify_exempt.txt 登记。
//    为什么不改用 sSwitch->GetParam(ST_SS): 见 Load() 里的注释(重载时机不一致)。
//
// C) 为什么这里不做中文化改名
//    改名 = 必须写"从 `玩家魂玉记录表` 搬进新中文名"的迁移块 + 同步改 11 条 SQL,
//    而收益只是命名美观。旧核心用得好好的, 不值得引入运维搬迁风险。
// ==================================================================================================
