#include "TalentReq.h"

#include "DBCStructure.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 30 TalentReq —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                            | 新核心落点                          | 级别
//   ------------------------------------------------------|-------------------------------------|------
//   DataLoader.cpp:263  sTalentReq->Load()                 | WorldScript::OnLoadCustomDatabaseTable | (A)
//   TalentReq.cpp:75  TalentReqScript::OnLogin             | PlayerScript::OnPlayerLogin          | (A)
//   Player.cpp:26761  LearnTalent 内 if (SendAcceptOrCancel)| PlayerScript::OnPlayerCanLearnTalent | (A)
//     -> 拦下学习并弹确认框                                  |   (核心调用点 Player.cpp:14279)     |
//   TalentReq.cpp:49  TalentReq::DoAction(确认后学习)       | PlayerScript::OnPlayerLearnTalents   | (A)
//                                                          |   (核心调用点 Player.cpp:14390)     |
//
// 四处 (A) 级落点。唯一的行为差异是"不再弹确认框", 见 TalentReq.cpp 文件头的 [已知差异]。
//
// ⚠️ `PLAYERHOOK_ON_PLAYER_LEARN_TALENTS` 是天赋**学会之后**的回调, 因此需求只在真正学会后
//    才被扣除 —— 比旧核心(DoAction 里 LearnTalentCustom 失败也照扣)更严格, 属修正而非回归。
// ==================================================================================================

class ZhCharsTalentReq_WorldScript : public WorldScript
{
public:
    ZhCharsTalentReq_WorldScript() : WorldScript("ZhCharsTalentReq_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sTalentReq->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sTalentReq->Load();
    }
};

class ZhCharsTalentReq_PlayerScript : public PlayerScript
{
public:
    ZhCharsTalentReq_PlayerScript() : PlayerScript("ZhCharsTalentReq_PlayerScript", {
        PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_CAN_LEARN_TALENT, PLAYERHOOK_ON_PLAYER_LEARN_TALENTS
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sTalentReq->OnLogin(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sTalentReq->OnLogout(player);
    }

    // 旧 Player.cpp:26761 的插入点 —— 返回 false 即拦下这次天赋学习
    bool OnPlayerCanLearnTalent(Player* player, TalentEntry const* talent, uint32 rank) override
    {
        return sTalentReq->CanLearnTalent(player, talent, rank);
    }

    void OnPlayerLearnTalents(Player* player, uint32 talentId, uint32 talentRank, uint32 spellId) override
    {
        sTalentReq->OnLearnedTalent(player, talentId, talentRank, spellId);
    }
};

void AddSC_zh_chars_talentreq()
{
    new ZhCharsTalentReq_WorldScript();
    new ZhCharsTalentReq_PlayerScript();
}
