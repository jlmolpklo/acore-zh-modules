#include "Rune.h"

#include <cstdlib>
#include <sstream>
#include <utility>

#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"

// ==================================================================================================
// 序位 33 Rune(UI) —— 数据层 + 业务层
//
// 与旧核心 Custom/UI/Rune/Rune.cpp 逐函数对应, 只做三类替换:
//   1) 两个全局容器      -> 类内私有成员 _vec / _categories;
//   2) GCAddon 两处硬编码 -> sGCAddon 的两个注册表(见本文件尾 RegisterToGCAddon);
//   3) 旧核心 API        -> 新核心 API(PQuery->Query、GetUInt32->Get<uint32>、getClass->
//                           getClass 同名保留、learnSpell 同名保留)。
//
// 其它一律照抄 —— 包括 SendData 里"两轮遍历 RuneVec"这种看起来可以合并但属既有行为的写法,
// 以及 Update 里"两轮遍历、后一轮覆盖前一轮"的取值顺序。
//
// 钩子接入见 RuneHooks.cpp。
// ==================================================================================================

namespace
{
    // 旧 Rune.cpp:51-60 / :70-79 / :126-130 / :143-147 反复出现的同一个协议串拼装:
    //   "<page> <id> <spellid> <reqId>"(末项后**无**尾随空格)
    std::string MakeRuneMsg(RuneTemplate const& rune)
    {
        std::ostringstream oss;
        oss << rune.page << " " << rune.id << " " << rune.spellid << " " << rune.reqId;
        return oss.str();
    }

    // 旧 Rune.cpp:51-60 / :70-79 的"带已学标志"版本: "<page> <id> <spellid> <reqId> <0|1>"
    std::string MakeRuneDataMsg(RuneTemplate const& rune, bool learned)
    {
        std::ostringstream oss;
        oss << rune.page << " " << rune.id << " " << rune.spellid << " " << rune.reqId << " "
            << (learned ? 1 : 0);
        return oss.str();
    }
}

// 旧 Rune::Load() —— 世界库 `_ui_rune` / `_ui_rune_category`(英文名即线上真实表名)
void Rune::Load()
{
    std::vector<RuneTemplate> vec;

    // 旧核心: WorldDatabase.PQuery("SELECT page,id,spellid,reqId,classIndex FROM _ui_rune")
    if (QueryResult result = WorldDatabase.Query(
            "SELECT page,id,spellid,reqId,classIndex FROM `_ui_rune`"))
    {
        do
        {
            Field* fields = result->Fetch();

            RuneTemplate temp;
            temp.page       = fields[0].Get<uint32>();
            temp.id         = fields[1].Get<uint32>();
            temp.spellid    = fields[2].Get<uint32>();
            temp.reqId      = fields[3].Get<uint32>();
            temp.classIndex = fields[4].Get<uint32>();
            vec.push_back(temp);
        } while (result->NextRow());
    }

    std::unordered_map<uint32, RuneCategoryTemplate> categories;

    // 旧核心: WorldDatabase.PQuery("SELECT page, title,tip,icon FROM _ui_rune_category")
    // (旧核心的列名带空格, 列序为 page / title / tip / icon —— 照抄)
    if (QueryResult result = WorldDatabase.Query(
            "SELECT page, title,tip,icon FROM `_ui_rune_category`"))
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 const page = fields[0].Get<uint32>();

            RuneCategoryTemplate temp;
            temp.title = fields[1].Get<std::string>();
            temp.tip   = fields[2].Get<std::string>();
            temp.icon  = fields[3].Get<std::string>();

            categories.insert(std::make_pair(page, temp));
        } while (result->NextRow());
    }

    uint32 runeCount = 0;
    uint32 categoryCount = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        _vec = std::move(vec);
        _categories = std::move(categories);
        runeCount = uint32(_vec.size());
        categoryCount = uint32(_categories.size());
    }

    LOG_INFO("server.loading", ">> 已装载 {} 条符文配置, {} 条符文分类。", runeCount, categoryCount);
}

// 旧 Rune::SendData(Player*)
//
// 旧核心是**两轮独立遍历** RuneVec:
//   第一轮只发 classIndex == 0(全职业通用)的, 第二轮只发 classIndex == 玩家职业的。
// 两者互不排斥 —— 若某条配置的 classIndex 恰好为 0 且玩家职业也是 0(不可能, 但语义如此),
// 会发两次。照抄, 不合并。
void Rune::SendData(Player* player)
{
    if (!player)
        return;

    // 锁内只拼包, 锁外发封包 —— 避免在临界区里做 IO, 也避免与 GCAddon 内部状态交叉。
    std::vector<std::pair<std::string, std::string>> packets;
    {
        std::lock_guard<std::mutex> guard(_mutex);

        for (auto const& rune : _vec)
        {
            if (rune.classIndex != 0)
                continue;

            packets.emplace_back("GC_S_RUNE", MakeRuneDataMsg(rune, player->HasSpell(rune.spellid)));
        }

        for (auto const& rune : _vec)
        {
            if (rune.classIndex != player->getClass())
                continue;

            packets.emplace_back("GC_S_RUNE", MakeRuneDataMsg(rune, player->HasSpell(rune.spellid)));
        }

        for (auto const& [page, category] : _categories)
        {
            std::ostringstream oss;
            oss << page << " " << category.title << " " << category.tip << " " << category.icon;
            packets.emplace_back("GC_S_RUNE_CATEGORY", oss.str());
        }
    }

    for (auto const& [opcode, msg] : packets)
        sGCAddon->SendPacketTo(player, opcode, msg);
}

// 旧 Rune::Update(Player*, uint32 page, uint32 id)
void Rune::Update(Player* player, uint32 page, uint32 id)
{
    if (!player)
        return;

    uint32 reqid = 0;
    uint32 spell = 0;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        // 第一轮: classIndex == 0 的通用配置
        for (auto const& rune : _vec)
        {
            if (rune.page == page && rune.id == id && rune.classIndex == 0)
            {
                reqid = rune.reqId;
                spell = rune.spellid;
                break;
            }
        }

        // 第二轮: 玩家职业专属配置 —— **会覆盖**第一轮的结果(旧核心的取值顺序, 照抄)
        for (auto const& rune : _vec)
        {
            if (rune.page == page && rune.id == id && rune.classIndex == player->getClass())
            {
                reqid = rune.reqId;
                spell = rune.spellid;
                break;
            }
        }
    }

    // 旧核心: spell == 0 表示没找到配置(或配置的 spellid 就是 0), 直接返回 —— 照抄
    if (spell == 0)
        return;

    if (sReq->Check(player, reqid))
    {
        std::ostringstream oss;
        oss << page << " " << id << " " << spell << " " << reqid;
        sGCAddon->SendPacketTo(player, "GC_S_RUNE_UPDATE", oss.str());

        player->learnSpell(spell);
        sReq->Des(player, reqid);
    }
}

// 旧 Rune::Add(Player*, uint32 spellId) —— 由 GM 命令调用(旧 CustomCommand.cpp:1029)
void Rune::Add(Player* player, uint32 spellId)
{
    if (!player)
        return;

    std::vector<std::string> msgs;
    {
        std::lock_guard<std::mutex> guard(_mutex);

        for (auto const& rune : _vec)
        {
            if (rune.spellid != spellId)
                continue;

            msgs.push_back(MakeRuneMsg(rune));
        }
    }

    // 旧核心在循环体内对每个匹配项"先发包、再判断是否已学、未学则学"。
    // 因 learnSpell 幂等(第一个匹配项学完之后 HasSpell 即为 true), 行为等价于
    // "把所有匹配项的通知包发完, 最后学一次" —— 包内容与学习结果无关, 顺序差异不可观测。
    for (auto const& msg : msgs)
        sGCAddon->SendPacketTo(player, "GC_S_RUNE_UPDATE", msg);

    if (!player->HasSpell(spellId))
        player->learnSpell(spellId);
}

// 旧 GCAddon.cpp:170-176 (上行) 与 旧 GCAddon.cpp:714 (下行数据段)
void Rune::RegisterToGCAddon()
{
    sGCAddon->RegisterHandler("GC_C_BUY_RUNE", [](Player* player, std::string const& msg) -> bool
    {
        // 旧核心: uint32 page = atoi(SplitStr(msg, 1).c_str());
        //         uint32 id   = atoi(SplitStr(msg, 2).c_str());
        uint32 const page = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));
        uint32 const id   = uint32(atoi(sGCAddon->SplitStr(msg, 2).c_str()));

        sRune->Update(player, page, id);
        return true;
    }, "符文");

    // 旧 GCAddon::SendAllData 里顺序调用 sRune->SendData(player);
    // 新框架由 RegisterDataSender 收集, SendAllData 统一依次调用。
    sGCAddon->RegisterDataSender("RUNE", [](Player* player)
    {
        sRune->SendData(player);
    });
}
