#ifndef MODZH_FRAMEWORK_REWARD_H__
#define MODZH_FRAMEWORK_REWARD_H__

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"

class Player;

// 奖励模板:某个行为发放给玩家的奖励内容 (对应世界库表 `_模板_奖励`)
struct RewCommandTemplate
{
    std::string command;
    std::string des;
    std::string icon;
};

struct RewItemTemplate
{
    uint32 itemId;
    uint32 itemCount;
};

#define REW_ITEM_MAX 10

struct RewTemplate
{
    uint32 xp;
    uint32 goldCount;       // 铜
    uint32 tokenCount;       // 积分
    uint32 hrPoints;         // 荣誉
    uint32 arenaPoints;      // 竞技场点数
    uint32 statPoints;       // 斗气点
    std::vector<RewItemTemplate> ItemDataVec;
    std::vector<int32> SpellDataVec;   // 正=学习技能, 负=施放光环
    std::vector<RewCommandTemplate> CommandDataVec;
};

// ★ 热重载: `RewMap` 已从模块级全局改为 `Reward.cpp` 内的"原子指针 + 墓地"双缓冲, **不再导出**。
//   `Reward.cpp` 内的读者用局部名 `RewMap` 遮蔽访问(见 .cpp 的 `RewTableRef()`);
//   **跨文件**读者走 `Reward::GetTable()` —— 同模块 `GCAddon.cpp` 的 `SendRewData()` /
//   `GetRewString()` 是唯一消费方。
//   ⚠️ 曾经的"实测全项目无本模块之外的读者"是**错的**: 漏了同模块的 `GCAddon.cpp`(2026-09-28 编译失败
//      后订正)。教训: 查"残留旧全局"时必须把 `ReqMap` / `RewMap` 也列入扫描清单。

// --- 依赖注入:各外部模块迁移后注册, 未注册项自动降级(不发放并给出提示/仅记日志) ---
// 积分(Token): 在线直接走增减; 离线(邮件奖励)时旧核心写 account.tokenAmount, 新架构由积分模块自管表, 走离线回调
using RewardTokenFn         = std::function<void(Player*, int32 amount, bool add, std::string const& action)>;              // 在线增减积分
using RewardTokenOfflineFn  = std::function<void(uint32 accountId, int32 amount, std::string const& action)>;              // 离线增减积分(按账号)
using RewardStatPointsFn    = std::function<void(Player*, int32 amount)>;                                                 // 在线增加斗气点
using RewardStatPointsOfflineFn = std::function<void(uint32 guidLow, int32 amount)>;                                      // 离线增加斗气点(按角色)
using RewCmdRunner          = std::function<void(Player*, std::string const&)>;                                           // 执行 GM 命令组

// 击杀奖励的"数值型"条目(法宝值 / 自定义等级值)。
// 旧核心是 `UnitMod/CreatureMod.cpp` **直调** `sTalisman->AddTalismanValue` / `sRank->Update`,
// 属"领域直调领域"; 本项目禁止领域模块互相 #include ⇒ 由持有该状态的模块注册回调,
// CreatureMod 侧只负责"遍历队伍成员 + 判定距离 + 判定 IsDungeonBoss", 数值与落库交给回调。
//   value   : 已取绝对值的增量(正负分支由 CreatureMod 决定给谁, 见其调用点)
//   saveNow : 是否立刻落库(旧核心: `killed->IsDungeonBoss()` 时为真)
using RewardKillValueFn     = std::function<void(Player*, int32 value, bool saveNow)>;

class Reward
{
public:
    static Reward* instance()
    {
        static Reward instance;
        return &instance;
    }

    void Load();

    // ---- ★ 热重载: 当前表的只读出口 (2026-09-28) ----
    //   给**跨文件**读者用(同模块的 `GCAddon::SendRewData()` / `GetRewString()`); .cpp 内的读者仍走局部名遮蔽。
    //   ⚠️ 调用方必须**每个函数只取一次**引用 —— 否则 `find()` 与 `end()` 可能来自不同表
    //      (swap 恰好发生在两次取值之间)。旧表进墓地永不释放 ⇒ 引用跨越 `.reload config` 依然有效。
    static std::unordered_map<uint32, RewTemplate> const& GetTable();

    // 直接给玩家发奖励 (rewId 奖励模板, mult=倍数)
    void     Rew(Player* player, uint32 rewId, uint32 muilt = 1);
    // 发放单个物品, 背包满则补发邮件
    void     RewItem(Player* player, uint32 itemId, uint32 itemCount);
    // 通过邮件发放奖励给指定角色(可在线/离线)
    void     MailRew(Player* senderPlayer, uint32 receiverGuidLow, uint32 rewId, std::string titleText, std::string content);

    std::string GetDescription(uint32 rewId, bool quest = false);
    bool        IsExist(uint32 rewId);
    std::string GetAnounceText(uint32 rewId);

    // 依赖注入: 各功能模块迁移后注册
    void RegisterTokenRewarder(RewardTokenFn fn);
    void RegisterTokenRewarderOffline(RewardTokenOfflineFn fn);
    void RegisterStatPointsRewarder(RewardStatPointsFn fn);
    void RegisterStatPointsRewarderOffline(RewardStatPointsOfflineFn fn);
    void RegisterCmdRunner(RewCmdRunner fn);

    // 击杀奖励注册(法宝值由序位 36 Talisman 注册; 自定义等级值由序位 40 Rank 注册)
    void RegisterKillTalismanValueFn(RewardKillValueFn fn);
    void RegisterKillRankValueFn(RewardKillValueFn fn);

    // 击杀奖励调用入口(供 mod-zh-combat 的 CreatureMod 使用)。
    // 未注册(对应模块尚未落地/被禁用)时**静默跳过** —— 与旧核心"模块编译期就存在"不同,
    // 这里必须容忍回调为空, 否则会在未迁移的构建里崩服。
    void AddKillTalismanValue(Player* player, int32 value, bool saveNow);
    void AddKillRankValue(Player* player, int32 value, bool saveNow);

private:
    Reward() = default;
    ~Reward() = default;
    Reward(Reward const&) = delete;
    Reward& operator=(Reward const&) = delete;

    RewardTokenFn               m_tokenRewarder;
    RewardTokenOfflineFn        m_tokenOfflineRewarder;
    RewardStatPointsFn          m_statPointsRewarder;
    RewardStatPointsOfflineFn   m_statPointsOfflineRewarder;
    RewCmdRunner                m_cmdRunner;
    RewardKillValueFn           m_killTalismanValueFn;
    RewardKillValueFn           m_killRankValueFn;
};

#define sRew Reward::instance()

#endif