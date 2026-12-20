#ifndef MODZH_CHARS_TALENTREQ_H__
#define MODZH_CHARS_TALENTREQ_H__

#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "Define.h"
#include "ObjectGuid.h"

class Player;
struct TalentEntry;

// ==================================================================================================
// 序位 30 TalentReq —— 天赋加点需求
//
// 旧核心的实现方式(3 处):
//   1) Player.h:1371-1374 加了 `std::vector<uint32> BuyTalentVec` + buy_talentSpell / buy_talentId /
//      buy_talentRank 三个字段(用于"点了天赋 → 弹确认框 → 确认后学习"的两步交互);
//   2) 在 Player::LearnTalent 里插了一段(旧 Player.cpp:26761-26768):
//          if (sTalentReq->SendAcceptOrCancel(this, spellId))
//          { buy_talentSpell = spellId; buy_talentId = talentId; buy_talentRank = talentRank; return; }
//      即"这个天赋配了需求 ⇒ 先拦下来弹确认框, 确认后由 DoAction 真正学习";
//   3) 角色库表 characters_talent_req(guid, spellId) 记录"已付费解锁过的天赋技能"。
//
// 新核心(零核心改动)的替代:
//   - Player::LearnTalent 的插入点 -> **核心自带钩子**:
//       `PlayerScript::OnPlayerCanLearnTalent`(核心调用点 Player.cpp:14279, 就在
//       `Player::LearnTalent` 内部、`sSpellMgr->GetSpellInfo` 之前) —— (A) 级精确落点;
//   - "确认后学习"的第二步           -> `PlayerScript::OnPlayerLearnTalents`
//       (核心调用点 Player.cpp:14390, 天赋**真正学会之后**) ⇒ 需求在此刻扣除,
//       语义与旧核心"学习成功后 Des"一致, 且不会出现"扣了需求却没学到";
//   - BuyTalentVec 等 4 个字段        -> 本模块自管 _bought(GUID -> 已解锁技能集合);
//   - characters_talent_req 表        -> 模块自管角色库表 `_天赋_天赋加点记录`。
//
// ⚠️ 刻意不复用旧 CommonFunc::SendAcceptOrCancel 的 menuId 分派(见迁移铁律 4)。
//    旧核心靠一个假对话框 + MiscHandler 的一行核心改动接回执; 新核心改为
//    "前置校验 + 学会后扣需求"一次完成, 与 B2 序位 20 ItemMod 的 [已知差异 C] 同一处理手法。
//    玩家可感知差异: 不再弹"确认"框, 条件不满足时改为聊天提示。
// ==================================================================================================

class TalentReq
{
public:
    static TalentReq* instance()
    {
        static TalentReq instance;
        return &instance;
    }

    // ---- 数据加载(旧 DataLoader.cpp:263 sTalentReq->Load()) ----
    void Load();

    // ---- 状态生命周期 ----
    void OnLogin(Player* player);   // 旧 TalentReqScript::OnLogin(载入 BuyTalentVec)
    void OnLogout(Player* player);  // 旧核心挂在 Player 字段上, 新核心需显式清理

    // ---- 旧核心接口的落点 ----
    // 旧 TalentReq::SendAcceptOrCancel(Player*, uint32 spellid) 的等价物:
    // 返回 false 表示"拦下这次学习"(旧核心是弹框等待确认)。
    bool CanLearnTalent(Player* player, TalentEntry const* talent, uint32 rank);
    // 旧 TalentReq::DoAction(Player*) 的等价物: 天赋真正学会之后扣需求 + 落库。
    void OnLearnedTalent(Player* player, uint32 talentId, uint32 talentRank, uint32 spellId);

    // 旧 TalentReqMap
    bool GetReqId(uint32 spellId, uint32& reqId) const;

private:
    TalentReq() = default;
    ~TalentReq() = default;
    TalentReq(TalentReq const&) = delete;
    TalentReq& operator=(TalentReq const&) = delete;

    bool IsBought(Player* player, uint32 spellId) const;

    // 本次点击中"已通过需求校验、等待学习完成后扣费"的天赋(旧核心放在 Player 字段上)
    struct PendingBuy
    {
        uint32 spellId = 0;
        uint32 reqId   = 0;
    };

    // 旧全局 `extern std::unordered_map<uint32, uint32> TalentReqMap`
    std::unordered_map<uint32, uint32> _map;

    // 旧 player->BuyTalentVec
    std::unordered_map<ObjectGuid, std::unordered_set<uint32>> _bought;
    std::unordered_map<ObjectGuid, PendingBuy>                 _pending;

    // 天赋学习发生在玩家所在的地图线程上(MapUpdater 多线程), 共用一张表必须加锁。
    mutable std::mutex _mutex;
};

#define sTalentReq TalentReq::instance()

#endif // MODZH_CHARS_TALENTREQ_H__
