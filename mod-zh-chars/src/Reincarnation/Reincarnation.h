#ifndef MODZH_CHARS_REINCARNATION_H__
#define MODZH_CHARS_REINCARNATION_H__

#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Object;
class Player;

// ==================================================================================================
// 序位 29 Reincarnation —— 转生
//
// 旧核心的实现方式(2 处改核心 + 1 处改核心表):
//   1) Player.h:1539 加了 `uint32 reincarnationLv`(构造函数 Player.cpp:900 置 0);
//   2) characters 表加了 1 列 reincarnationLv(登录读、升级时写);
//   3) 菜单入口与动作分发被塞进 MainFunc::DoAction:
//        旧 MainFunc.cpp:526  case MF_REINCARNATION:  sReincarnation->AddGossip(pl, obj);
//        旧 MainFunc.cpp:335  case SENDER_REINCARNATION: sReincarnation->DoAction(pl, obj, action);
//      (SENDER_REINCARNATION = 4001, 定义在旧 FunctionCollection.h:1)
//
// 新核心(零核心改动)的替代:
//   - reincarnationLv 字段   -> 本模块自管 _levels(GUID -> 等级), 登出 erase;
//   - characters 的那 1 列   -> 模块自管角色库表 `_转生`;
//   - MainFunc 的两处 case   -> framework 已提供的注册表:
//                                sMF->RegisterHandler(MF_REINCARNATION, ...)
//                                sMF->RegisterSender(4001, ...)
//                              (新 MainFunc::DoAction 的 sender 表优先分发、FuncType 表兜底分发,
//                               与旧核心两个 switch 的先后顺序一致 —— (A) 级精确等价。)
//
// 世界库表 `__转生`(转生等级 / 需求模板ID / 奖励模板ID / 菜单文本)在旧核心**已有中文名**,
// 即线上库真实表名, 直接沿用, 零迁移。
// ==================================================================================================

// 旧 Reincarnation.h 的同名结构体(成员与旧核心一一对应)
struct ReincarnationTemplate
{
    uint32      reqId;
    uint32      rewId;
    std::string gossipText;
};

class Reincarnation
{
public:
    static Reincarnation* instance()
    {
        static Reincarnation instance;
        return &instance;
    }

    // 旧 FunctionCollection.h:1 的 SENDER_REINCARNATION
    static constexpr uint32 SENDER_REINCARNATION = 4001;

    // ---- 数据加载(旧 DataLoader.cpp:262 sReincarnation->Load()) ----
    void Load();

    // ---- 状态生命周期 ----
    void OnLogin(Player* player);   // 旧 ReincarnationPlayerScript::OnLogin -> Reincarnation::Load(player)
    void OnLogout(Player* player);  // 旧核心挂在 Player 字段上, 新核心需显式清理

    // ---- 旧核心接口逐字对应 ----
    uint32      GetMaxLevel() const;
    uint32      GetLevel(Player* player) const;
    void        SetLevel(Player* player, uint32 level);
    std::string GetGossipText(Player* player);
    void        GetParams(Player* player, uint32& rewId, uint32& reqId);
    void        AddGossip(Player* player, Object* obj);
    void        DoAction(Player* player, Object* obj, uint32 action);
    void        Save(Player* player);

    // 旧核心 World::SendScreenMessage(text)(旧 World.cpp:2451) —— 全服广播
    // (新核心 World 上没有该函数, 在模块内等价复刻)
    static void BroadcastScreenMessage(std::string const& text);

    // ---- 注册到 framework 的两个注册表 ----
    void RegisterToMainFunc();
    // 旧核心 Requirement.cpp:538-551 直接读 player->reincarnationLv
    void RegisterToRequirement();

private:
    Reincarnation() = default;
    ~Reincarnation() = default;
    Reincarnation(Reincarnation const&) = delete;
    Reincarnation& operator=(Reincarnation const&) = delete;

    // 旧核心的全局 `extern std::unordered_map<uint32, ReincarnationTemplate> ReincarnationMap`
    // 收进类内私有成员(避免在全局命名空间放名字过于通用的变量)。
    std::unordered_map<uint32, ReincarnationTemplate> _map;

    // 旧 player->reincarnationLv。PlayerScript 钩子与 gossip 分发可能跑在不同地图线程上
    // (MapUpdater 多线程), 共用一张表就是数据竞争, 必须加锁。
    std::unordered_map<ObjectGuid, uint32> _levels;
    mutable std::mutex                     _mutex;
};

#define sReincarnation Reincarnation::instance()

#endif // MODZH_CHARS_REINCARNATION_H__
