#include "Skill.h"

#include <algorithm>
#include <utility>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GossipDef.h"
#include "Log.h"
#include "MainFunc.h"
#include "Object.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"

// ==================================================================================================
// 序位 32 Skill —— 数据层 + 业务层
//
// 与旧核心 Custom/Skill/Skill.cpp 逐函数对应, 只做四类替换:
//   1) player->PCustomSkillVec      -> 本模块自管 _skills(见 Skill.h 文件头);
//   2) 两个全局 vector              -> 类内私有成员 _vec / _categories;
//   3) MainFunc 里硬编码的两个 case -> sMF->RegisterHandler / RegisterSender(见本文件尾);
//   4) 旧核心 API                   -> 新核心 API(PQuery->Query/Execute、GetGUIDLow->
//                                      GetGUID().GetCounter()、ADD_GOSSIP_ITEM->AddGossipItemFor…)。
//
// 其它一律照抄 —— 包括"Load() 的两段查询体整段注释掉"这种**半停用态**, 以及
// `Action` 里 250/251/252 三个分支的完整逻辑(因菜单恒空, 后两个分支实际不可达)。
//
// 钩子接入见 SkillHooks.cpp。
// ==================================================================================================

// 旧 CustomSkill::Load() —— ⚠️ 停用态: 与旧核心一样只清空两个 vector, **不查表**。
// 旧核心的两段查询体(含 sort)在源码里就是注释掉的, 此处原样保留注释以便将来启用。
void CustomSkill::Load()
{
    std::lock_guard<std::mutex> guard(_mutex);

    _categories.clear();

    // 旧 Skill.cpp:17-28 —— 停用, 原样保留:
    //     QueryResult result1 = WorldDatabase.PQuery(
    //         "SELECT categoryId,categoryName,categoryIcon FROM _skill_category");
    //     if (!result1)
    //         return;
    //     do
    //     {
    //         Field* fields = result1->Fetch();
    //         CustomSkillCategoryTemplate Temp;
    //         Temp.categoryId    = fields[0].GetUInt32();
    //         Temp.categoryName  = fields[1].GetString();
    //         Temp.icategoryIcon = fields[2].GetString();
    //         CustomSkillCategoryVec.push_back(Temp);
    //     } while (result1->NextRow());

    _vec.clear();

    // 旧 Skill.cpp:31-45 —— 停用, 原样保留:
    //     QueryResult result = WorldDatabase.PQuery(
    //         "SELECT skillId,skillName,categoryId,reqId,rewId,skillIcon FROM _skill");
    //     if (!result)
    //         return;
    //     do
    //     {
    //         Field* fields = result->Fetch();
    //         CustomSkillTemplate Temp;
    //         Temp.skillId    = fields[0].GetUInt32();
    //         Temp.skillName  = fields[1].GetString();
    //         Temp.categoryId = fields[2].GetUInt32();
    //         Temp.reqId      = fields[3].GetUInt32();
    //         Temp.rewId      = fields[4].GetUInt32();
    //         Temp.skillIcon  = fields[5].GetString();
    //         CustomSkillVec.push_back(Temp);
    //     } while (result->NextRow());
    //
    //     sort(CustomSkillCategoryVec.begin(), CustomSkillCategoryVec.end(), CategorySort);  // 升序排列
    //     sort(CustomSkillVec.begin(), CustomSkillVec.end(), SkillSort);                      // 升序排列

    LOG_INFO("server.loading", ">> 已装载 0 条自定义商业技能配置(本序位在旧核心里即停用态)。");
}

// 旧 CustomSkill::GetSkillName(uint32)
std::string CustomSkill::GetSkillName(uint32 skillId)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (auto const& itr : _vec)
        if (skillId == itr.skillId)
            return itr.skillName;

    return "";
}

// 旧 CustomSkill::GetReqId(uint32)
uint32 CustomSkill::GetReqId(uint32 skillId)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (auto const& itr : _vec)
        if (skillId == itr.skillId)
            return itr.reqId;

    return 0;
}

// 旧 CustomSkill::GetRewId(uint32)
uint32 CustomSkill::GetRewId(uint32 skillId)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (auto const& itr : _vec)
        if (skillId == itr.skillId)
            return itr.rewId;

    return 0;
}

// 旧 CustomSkill::GetSkillIcon(uint32)
std::string CustomSkill::GetSkillIcon(uint32 skillId)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (auto const& itr : _vec)
        if (skillId == itr.skillId)
            return itr.skillIcon;

    return "";
}

// 旧 CustomSkill::GetCategoryName(uint32) —— 两层循环: 先按 skillId 找分类, 再按分类找名字
std::string CustomSkill::GetCategoryName(uint32 skillId)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (auto const& itr : _vec)
        if (skillId == itr.skillId)
            for (auto const& i : _categories)
                if (i.categoryId == itr.categoryId)
                    return i.categoryName;

    return "";
}

// 旧 CustomSkill::GetCategoryId(uint32)
uint32 CustomSkill::GetCategoryId(uint32 skillId)
{
    std::lock_guard<std::mutex> guard(_mutex);

    for (auto const& itr : _vec)
        if (skillId == itr.skillId)
            for (auto const& i : _categories)
                if (i.categoryId == itr.categoryId)
                    return i.categoryId;

    return 0;
}

// 旧 CustomSkill::LearnSkill(Player*, uint32, bool)
void CustomSkill::LearnSkill(Player* player, uint32 skillId, bool learn)
{
    if (!player)
        return;

    if (!learn)
    {
        {
            std::lock_guard<std::mutex> guard(_mutex);

            auto& vec = _skills[player->GetGUID()];
            for (auto it = vec.begin(); it != vec.end();)
            {
                if (*it == skillId)
                    it = vec.erase(it);
                else
                    ++it;
            }
        }

        // 旧核心: ChatHandler(...).PSendSysMessage("忘记%s", GetSkillName(skillId).c_str())
        ChatHandler(player->GetSession()).PSendSysMessage("忘记{}", GetSkillName(skillId));

        // 旧核心: CharacterDatabase.PQuery("DELETE FROM character_custom_skill WHERE guid = %u AND skill = %u", ...)
        CharacterDatabase.Execute("DELETE FROM character_custom_skill WHERE guid = {} AND skill = {}",
                                  player->GetGUID().GetCounter(), skillId);
    }
    else
    {
        {
            std::lock_guard<std::mutex> guard(_mutex);

            auto const itr = _skills.find(player->GetGUID());
            if (itr != _skills.end() &&
                std::find(itr->second.begin(), itr->second.end(), skillId) != itr->second.end())
            {
                ChatHandler(player->GetSession()).PSendSysMessage("你已经学会{}", GetSkillName(skillId));
                return;
            }
        }

        // 旧核心遍历 CustomSkillVec 找 skillId, 找不到就提示 "Id%u不存在"
        bool exists = false;
        {
            std::lock_guard<std::mutex> guard(_mutex);

            for (auto const& itr : _vec)
            {
                if (skillId == itr.skillId)
                {
                    exists = true;
                    break;
                }
            }
        }

        if (exists)
        {
            // 旧核心: CharacterDatabase.GetPreparedStatement(CHAR_UPD_CUSTOM_SKILL)
            //         (旧核心 CharacterDatabase.cpp:603 的 "REPLACE INTO character_custom_skill
            //          (guid, skill) VALUES (?, ?)")。新核心核心侧没有该枚举 ⇒ 直接写 SQL。
            CharacterDatabase.Execute("REPLACE INTO character_custom_skill (guid, skill) VALUES ({}, {})",
                                      player->GetGUID().GetCounter(), skillId);

            {
                std::lock_guard<std::mutex> guard(_mutex);
                _skills[player->GetGUID()].push_back(skillId);
            }

            ChatHandler(player->GetSession()).PSendSysMessage("学会{}", GetSkillName(skillId));
            return;
        }

        ChatHandler(player->GetSession()).PSendSysMessage("Id{}不存在", skillId);
    }
}

// 旧 CustomSkill::CharLoadSkill(Player*) —— 登录时载入已学技能
//
// ⚠️ 本函数保留旧核心的完整行为(含那次 SELECT), 原因是:
//   1) 旧核心每次登录都会发这条查询(旧 Skill.cpp:159), 去掉它属可观测之外的差异, 但没必要;
//   2) 将来运维解除 Load() 的停用注释后, 本函数**无需改动**即可生效。
//   在当前停用态下, _vec 恒空 ⇒ 第 167-169 行的匹配永远不命中 ⇒ 结果被全部丢弃,
//   与旧核心行为一致(_skills 恒为空列表)。
void CustomSkill::CharLoadSkill(Player* player)
{
    if (!player)
        return;

    std::vector<uint32> loaded;

    // 旧核心: CharacterDatabase.PQuery("SELECT skill FROM character_custom_skill WHERE guid = '%u'", ...)
    // ⚠️ 表名 `character_custom_skill` 是旧核心遗留的**存量表**(线上真实存在), 模块沿用英文原名 ——
    //    DDL 由 `mod_zh_chars_characters.sql` 提供; 详见本文件尾的"数据表决策"。
    if (QueryResult result = CharacterDatabase.Query(
            "SELECT skill FROM character_custom_skill WHERE guid = {}", player->GetGUID().GetCounter()))
    {
        std::lock_guard<std::mutex> guard(_mutex);

        do
        {
            uint32 skillId = result->Fetch()[0].Get<uint32>();

            for (auto const& itr : _vec)
                if (skillId == itr.skillId)
                    loaded.push_back(skillId);
        } while (result->NextRow());
    }

    // 旧核心是"先 clear 再逐条 push_back", 这里改为整体替换, 效果一致
    std::lock_guard<std::mutex> guard(_mutex);
    _skills[player->GetGUID()] = std::move(loaded);
}

// 新增(旧核心把状态挂在 Player 字段上, 登出即随对象销毁, 新核心需显式清理)
void CustomSkill::OnLogout(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::mutex> guard(_mutex);
    _skills.erase(player->GetGUID());
}

// 旧 CustomSkill::AddGossip(Player*, Object*)
void CustomSkill::AddGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    // 旧核心此处是 `for (CustomSkillCategoryVec...)` 的循环 —— 停用态下该 vector 恒空,
    // 循环体不执行, 等价于只发一个空菜单。逻辑照抄, 将来启用 Load() 后自然生效。
    // (锁内只做数据拷贝, 封包发送放在锁外)
    std::vector<std::pair<std::string, uint32>> items;
    {
        std::lock_guard<std::mutex> guard(_mutex);

        for (auto const& i : _categories)
            items.emplace_back("|TInterface/ICONS/" + i.icategoryIcon + ":28:28:0:0|t" + i.categoryName,
                               sCF->joinXY(250, i.categoryId));
    }

    for (auto const& [text, action] : items)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, text, SENDER_CUSTOM_SKILL, action);

    SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
}

// 旧 CustomSkill::Action(Player*, uint32, Object*)
void CustomSkill::Action(Player* player, uint32 action, Object* obj)
{
    if (!player || !obj)
        return;

    // 添加类别下的 skill 菜单
    if (sCF->getX(action) == 250)
    {
        uint32 categoryId = sCF->getY(action);

        // 先在锁内挑出"该类别下且玩家已学"的技能ID, 锁外再取文案 ——
        // GetSkillIcon / GetSkillName / GetCategoryName 自己也会加 _mutex, std::mutex 不可重入,
        // 若在临界区内调用它们会直接死锁。
        std::vector<uint32> skillIds;
        {
            std::lock_guard<std::mutex> guard(_mutex);

            auto const skItr = _skills.find(player->GetGUID());

            for (auto const& itr : _vec)
            {
                if (categoryId != itr.categoryId)
                    continue;

                if (skItr == _skills.end() ||
                    std::find(skItr->second.begin(), skItr->second.end(), itr.skillId) == skItr->second.end())
                    continue;

                skillIds.push_back(itr.skillId);
            }
        }

        bool flag = false;

        for (uint32 skillId : skillIds)
        {
            std::string gossipText =
                "|TInterface/ICONS/" + GetSkillIcon(skillId) + ":25:25:0:0|t" + GetSkillName(skillId);

            uint32      reqId = GetReqId(skillId);
            std::string generalText = "|cFFFFCC00" + GetCategoryName(skillId) + "|r\n\n";
            std::string text = "|TInterface/ICONS/" + GetSkillIcon(skillId) + ":20:20:0:-17|t|cFFFFCC00" +
                               GetSkillName(skillId) + "|r\n";

            // 旧核心: ADD_GOSSIP_ITEM_EXTENDED(..., oss.str().c_str(), sReq->Golds(reqId), 0)
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, gossipText,
                             SENDER_CUSTOM_SKILL, sCF->joinXY(250 + 1, skillId),
                             sReq->Notice(player, reqId, generalText, text), sReq->Golds(reqId), false);
            flag = true;
        }

        if (flag)
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, "\n                 <<返回>>\n  ",
                             SENDER_CUSTOM_SKILL, sCF->joinXY(250 + 2, 1));
        else
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, "\n             <<未开启相关内容>>\n  ",
                             SENDER_CUSTOM_SKILL, sCF->joinXY(250 + 2, 1));

        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
    }

    // 点击菜单动作
    if (sCF->getX(action) == 250 + 1)
    {
        uint32 skillId = sCF->getY(action);
        uint32 reqId = GetReqId(skillId);
        uint32 rewId = GetRewId(skillId);

        if (sReq->Check(player, reqId))
        {
            player->CastSpell(player, 61456, true, nullptr, nullptr, player->GetGUID());
            sReq->Des(player, reqId);
            sRew->Rew(player, rewId);
        }

        // 旧核心此处 CLOSE_GOSSIP_MENU 被注释掉, 直接重开菜单 —— 原样保留
        AddGossip(player, obj);
    }

    // 返回主菜单
    if (sCF->getX(action) == 250 + 2)
    {
        std::vector<std::pair<std::string, uint32>> items;
        {
            std::lock_guard<std::mutex> guard(_mutex);

            for (auto const& i : _categories)
                items.emplace_back("|TInterface/ICONS/" + i.icategoryIcon + ":28:28:0:0|t" + i.categoryName,
                                   sCF->joinXY(250, i.categoryId));
        }

        for (auto const& [text, itemAction] : items)
            AddGossipItemFor(player, GOSSIP_ICON_CHAT, text, SENDER_CUSTOM_SKILL, itemAction);

        SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
    }
}

// 旧 MainFunc.cpp:531 (case MF_CUSTOM_SKILL) 与 MainFunc.cpp:345 (case SENDER_CUSTOM_SKILL)
void CustomSkill::RegisterToMainFunc()
{
    sMF->RegisterHandler(MF_CUSTOM_SKILL, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sCustomSkill->AddGossip(pl, obj);
    }, "自定义商业技能");

    sMF->RegisterSender(SENDER_CUSTOM_SKILL, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 action)
    {
        sCustomSkill->Action(pl, action, obj);
    }, "自定义商业技能");
}

// ==================================================================================================
// 数据表决策(为什么本序位不建表、也不写迁移块)
//
//   A) 世界库 `_skill` / `_skill_category`:
//      这两个表名只出现在旧 Skill.cpp **被注释掉的**查询里(旧 :17 / :31), 且 CustomSkill::Load()
//      从不加载它们 ⇒ 线上大概率根本不存在。凭空 CREATE 等于**发明数据**(违反 B3 已确立的
//      "不猜表名"约定, 见 features.txt 序位 31 的同类处理)。
//
//   B) 角色库 `character_custom_skill`:
//      这是旧核心遗留的**存量表**, 线上真实存在 —— 依据是旧核心有三处活代码在用它:
//        - CharacterDatabase.cpp:603  "REPLACE INTO character_custom_skill (guid, skill) VALUES (?, ?)"
//        - CustomCommand.cpp:711      删角色时清理该表
//        - Skill.cpp:159              每次登录 SELECT 该表
//      ⇒ 模块**不改名**(沿用线上真实表名), DDL 由本模块 SQL `mod_zh_chars_characters.sql` 提供
//        —— 2026-09-21 由"登记 verify_exempt 不建表"改判为**建表**(原因: 全新安装必报 [1146];
//        本表只在登录时被查, 所以表现为"每次登录刷一条"而不是开服就炸)。
//      ⚠️ 若将来决定按约定中文化表名(建议 `_技能_已学技能`), 改动点只有 3 处:
//         Skill.cpp 的 SELECT / DELETE / REPLACE 三条 SQL —— 另需补一段"从 character_custom_skill
//         搬数据进来"的迁移块(守卫 = 源存在 + 目标表为空 ⇒ 放在 CREATE 之后)。
//
//   C) 本序位**无任何迁移块**: 旧核心没有为自定义商业技能给 `characters` 加过列(状态放在
//      独立的 character_custom_skill 表里), 所以没有"从 characters 列搬数据"的需求。
// ==================================================================================================
