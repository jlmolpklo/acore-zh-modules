#include "TalentReq.h"

#include "Chat.h"
#include "DatabaseEnv.h"
#include "DBCStructure.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"

// ==================================================================================================
// 序位 30 TalentReq —— 数据层 + 业务层
//
// 与旧核心 Custom/TalentReq/TalentReq.cpp 的对应关系:
//   旧 TalentReq::Load()                      -> TalentReq::Load()
//   旧 TalentReqScript::OnLogin(载 BuyTalentVec) -> TalentReq::OnLogin()
//   旧 TalentReq::SendAcceptOrCancel()         -> TalentReq::CanLearnTalent()
//   旧 TalentReq::DoAction()                   -> TalentReq::OnLearnedTalent()
//
// 表名在 SQL 字符串里**直接写全**(不用 {} 占位), 便于静态校验脚本按列序核对 —— 与 B2/B3 同风格。
//
// [已知差异] 两步确认折叠为一次即时校验(与 B2 序位 20 ItemMod 的 [已知差异 C] 同一手法):
//   旧核心: 点天赋 -> SendAcceptOrCancel 弹确认框 -> 玩家确认 -> DoAction 里 LearnTalentCustom + Des。
//           该框靠 CommonFunc::SendAcceptOrCancel 的 menuId 分派实现, 需要改核心 MiscHandler 接回执,
//           属迁移铁律 4 明令不复用的机制。
//   新核心: 点天赋 -> OnPlayerCanLearnTalent 里直接 Check(不满足则拦下并给出提示)
//                   -> 学会后由 OnPlayerLearnTalents 扣需求 + 落库。
//   ⇒ 需求只在"确实学会"之后才扣(比旧核心更严格: 旧核心 DoAction 里
//     LearnTalentCustom 若提前 return, 后面的 sReq->Des 仍会执行);
//     玩家可感知差异仅有"不再弹确认框", 聊天提示替代之。
// ==================================================================================================

bool TalentReq::GetReqId(uint32 spellId, uint32& reqId) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _map.find(spellId);

    if (itr == _map.end())
        return false;

    reqId = itr->second;
    return true;
}

bool TalentReq::IsBought(Player* player, uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(_mutex);

    auto const itr = _bought.find(player->GetGUID());

    if (itr == _bought.end())
        return false;

    return itr->second.find(spellId) != itr->second.end();
}

// 旧 TalentReq::Load() —— 世界库表 `_技能_天赋加点需求`(中文分支即线上真实表名)
void TalentReq::Load()
{
    std::unordered_map<uint32, uint32> loaded;

    // 旧核心: SELECT 天赋技能ID,需求模板ID from _技能_天赋加点需求
    if (QueryResult result = WorldDatabase.Query("SELECT `天赋技能ID`,`需求模板ID` FROM `_技能_天赋加点需求`"))
    {
        do
        {
            Field* fields = result->Fetch();
            loaded.insert(std::make_pair(fields[0].Get<uint32>(), fields[1].Get<uint32>()));
        } while (result->NextRow());
    }

    uint32 count = 0;
    {
        std::lock_guard<std::mutex> guard(_mutex);
        _map = std::move(loaded);
        count = uint32(_map.size());
    }

    LOG_INFO("server.loading", ">> 已装载 {} 条天赋加点需求。", count);
}

// 旧 TalentReqScript::OnLogin
void TalentReq::OnLogin(Player* player)
{
    if (!player)
        return;

    std::unordered_set<uint32> bought;

    // 旧核心: SELECT spellid FROM characters_talent_req WHERE guid = '%u'
    if (QueryResult result = CharacterDatabase.Query("SELECT `技能ID` FROM `_天赋_天赋加点记录` WHERE `角色GUID` = {}",
                                                     player->GetGUID().GetCounter()))
    {
        do
        {
            bought.insert(result->Fetch()[0].Get<uint32>());
        } while (result->NextRow());
    }

    std::lock_guard<std::mutex> guard(_mutex);
    _bought[player->GetGUID()] = std::move(bought);
    _pending.erase(player->GetGUID());
}

void TalentReq::OnLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _bought.erase(player->GetGUID());
    _pending.erase(player->GetGUID());
}

// 旧 TalentReq::SendAcceptOrCancel(Player*, uint32 spellid) 的等价物。
// 返回 false = 拦下这次学习(旧核心是"弹确认框并 return", 效果同为不学习)。
bool TalentReq::CanLearnTalent(Player* player, TalentEntry const* talent, uint32 rank)
{
    if (!player || !talent)
        return true;

    uint32 const spellId = talent->RankID[rank];

    // 旧核心的插入点在 `if (spellId == 0) return;` **之后**, 因此这里交回核心自行 return
    if (spellId == 0)
        return true;

    uint32 reqId = 0;

    // 未配置需求 ⇒ 完全走原生路径(旧 SendAcceptOrCancel 返回 false)
    if (!GetReqId(spellId, reqId))
        return true;

    // 已付费解锁过 ⇒ 走原生路径(旧核心 BuyTalentVec 命中时 SendAcceptOrCancel 返回 false)
    if (IsBought(player, spellId))
        return true;

    // 旧核心弹框前不做校验, 校验发生在玩家确认后的 DoAction 里。
    // 新核心没有确认框, 因此在这里前置校验: 不满足直接拦下, 并给出与旧弹框等价的说明。
    if (!sReq->Check(player, reqId))
    {
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);

        if (spellInfo)
        {
            // 旧核心弹框文本: sReq->Notice(player, reqId, "学习", "[法术名]")
            // 注意 SpellName 下标 4 是旧核心写死的 LOCALE_zhCN, 逐字保留。
            ChatHandler(player->GetSession()).PSendSysMessage("{}", sReq->Notice(
                player, reqId, "学习", Acore::StringFormat("[{}]", spellInfo->SpellName[4])));
        }

        return false;
    }

    // 条件已满足: 记住"待扣的需求", 等天赋真正学会后(OnPlayerLearnTalents)再扣。
    {
        std::lock_guard<std::mutex> guard(_mutex);
        _pending[player->GetGUID()] = PendingBuy{ spellId, reqId };
    }

    return true;
}

// 旧 TalentReq::DoAction(Player*) 的等价物 —— 由 PlayerScript::OnPlayerLearnTalents 调用
// (核心调用点 Player.cpp:14390, 天赋真正学会之后)
void TalentReq::OnLearnedTalent(Player* player, uint32 talentId, uint32 talentRank, uint32 spellId)
{
    (void)talentId;
    (void)talentRank;

    if (!player)
        return;

    PendingBuy pending;

    {
        std::lock_guard<std::mutex> guard(_mutex);

        auto const itr = _pending.find(player->GetGUID());

        // 本次学习不是"被 TalentReq 拦过的那一次"(例如连锁学会的额外法术) ⇒ 不扣需求
        if (itr == _pending.end())
            return;

        pending = itr->second;
        _pending.erase(itr);
    }

    if (pending.spellId != spellId)
        return;

    sReq->Des(player, pending.reqId);

    {
        std::lock_guard<std::mutex> guard(_mutex);
        _bought[player->GetGUID()].insert(spellId);
    }

    // 旧核心: REPLACE INTO characters_talent_req (guid, spellid) VALUES (%u, %u)
    // 新表带主键(角色GUID, 技能ID), REPLACE 的语义与旧核心意图一致(幂等 upsert)。
    CharacterDatabase.Execute("REPLACE INTO `_天赋_天赋加点记录` (`角色GUID`, `技能ID`) VALUES ({}, {})",
                              player->GetGUID().GetCounter(), spellId);
}
