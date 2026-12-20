#ifndef MODZH_FRAMEWORK_REQUIREMENT_H__
#define MODZH_FRAMEWORK_REQUIREMENT_H__

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"

class Player;

// 需求模板:某个行为要求玩家满足的条件与消耗 (对应世界库表 `_模板_需求`)
struct ReqMapData
{
    uint32 map;
    uint32 zone;
    uint32 area;
};

struct ReqCommandTemplate
{
    std::string command;
    std::string icon;
    std::string des;
};

#define REQ_ITEM_MAX 10

struct ReqTemplate
{
    uint32 meetLevel;               // 需要人物等级
    int32  meetHRRank;              // 需要军衔等级(正>=, 负=相等)
    int32  meetVipLevel;            // 需要会员等级(正>=, 负=相等)
    int32  meetRankLevel;           // 需要自定义等级(正>=, 负=相等)
    int32  meetFaction;             // 需要自定义阵营(相等)
    uint32 meetAchievementPoints;   // 需要成就点数
    uint32 desXp;                   // 消耗经验
    uint32 desGoldCount;            // 消耗金币(铜币单位)
    uint32 desTokenCount;           // 消耗积分
    uint32 desHRPoints;             // 消耗荣誉
    uint32 desArenaPoints;          // 消耗竞技场点数
    uint32 desSpiritPower;          // 消耗灵力值
    bool   inInstance;              // 必须在副本内
    int32  reincarnation;           // 需要转生等级(正>=, 负=相等)
    uint32 desItem[REQ_ITEM_MAX];   // 消耗物品
    uint32 desItemCount[REQ_ITEM_MAX];
    std::vector<ReqMapData> MapDataVec;          // 满足的地图/区域
    std::vector<int32> SpellDataVec;             // 正=技能, 负=光环
    std::vector<int32> QuestDataVec;             // 正=未完成, 负=已完成
    std::vector<uint32> AchieveDataVec;          // 已达成成就
    std::vector<ReqCommandTemplate> CommandDataVec;
};

// ★ 热重载: `ReqMap` 已从模块级全局改为 `Requirement.cpp` 内的"原子指针 + 墓地"双缓冲, **不再导出**。
//   `Requirement.cpp` 内的读者用局部名 `ReqMap` 遮蔽访问(见 .cpp 的 `ReqTableRef()`);
//   **跨文件**读者走 `Req::GetTable()` —— 同模块 `GCAddon.cpp` 的 `SendReqData()` 是唯一消费方。
//   ⚠️ 曾经的"实测全项目无本模块之外的读者"是**错的**: 漏了同模块的 `GCAddon.cpp`(2026-09-28 编译失败
//      后订正)。教训: 查"残留旧全局"时必须把 `ReqMap` / `RewMap` 也列入扫描清单。

// --- 依赖注入:各外部模块迁移后注册, 未注册项自动降级为"不校验/不展示" ---
using ReqValueGetter  = std::function<int32(Player*)>;                              // 玩家当前值(等级/军衔/阵营/灵力等)
using ReqValueName    = std::function<std::string(int32)>;                          // 数值 -> 名称
using ReqValueSpender = std::function<void(Player*, uint32, std::string const&)>;   // 扣除(积分/灵力)
using ReqCmdRunner    = std::function<void(Player*, std::string const&)>;           // 消费时执行命令组
using ReqRateGetter   = std::function<int32(Player*)>;                              // 成功率加成(会员/军衔)

class Req
{
public:
    static Req* instance()
    {
        static Req instance;
        return &instance;
    }

    void Load();

    // ---- ★ 热重载: 当前表的只读出口 (2026-09-28) ----
    //   给**跨文件**读者用(同模块的 `GCAddon::SendReqData()`); `Requirement.cpp` 内的读者仍走局部名遮蔽。
    //   ⚠️ 调用方必须**每个函数只取一次**引用 —— 否则 `begin()` / `end()` 可能来自不同表
    //      (swap 恰好发生在两次取值之间)。旧表进墓地永不释放 ⇒ 引用跨越 `.reload config` 依然有效。
    static std::unordered_map<uint32, ReqTemplate> const& GetTable();

    bool Check(Player* player, uint32 reqId, uint32 count = 1, bool notice = true);
    void Des(Player* player, uint32 reqId, uint32 count = 1, uint32 expItemId = 0);
    std::string Notice(Player* player, uint32 reqId, std::string generalText, std::string text, uint32 count = 1, uint32 chance = 100, uint32 vipRateType = 0, uint32 hrRateType = 0);
    uint32 Golds(uint32 reqId, uint32 count = 1);
    std::string GetDescription(uint32 reqId, Player* player, uint32 count = 1);
    bool IsExist(uint32 reqId);
    std::string GetExtraDes(uint32 reqId, uint32 count = 1);

    bool CheckMap(Player* pl, uint32 reqId, bool notice = true);
    bool CheckSpell(Player* pl, uint32 reqId, bool notice = true);
    bool CheckQuest(Player* pl, uint32 reqId, bool notice = true);
    bool CheckAchieve(Player* pl, uint32 reqId, bool notice = true);

    // 注册玩家状态访问器(由各功能模块在迁移后注册)
    void RegisterVipLevelReader(ReqValueGetter readLevel, ReqValueName readName);
    void RegisterHrLevelReader(ReqValueGetter readLevel);
    void RegisterRankLevelReader(ReqValueGetter readLevel, ReqValueName readName);
    void RegisterFactionReader(ReqValueGetter readFaction, ReqValueName readName);
    void RegisterReincarnationReader(ReqValueGetter readLevel);
    void RegisterSpiritPowerReader(ReqValueGetter readSpirit, ReqValueSpender spendSpirit);
    void RegisterTokenReader(ReqValueGetter readToken, ReqValueSpender spendToken);
    void RegisterCmdRunner(ReqCmdRunner runner);
    void RegisterRateReader(ReqRateGetter vipRate, ReqRateGetter hrRate);

    // ---- 已注册玩家状态的只读出口 ----
    // 供**别的模块**读取同一份注册值, 避免各模块各造一个"平行读取器"(那种平行注册表在
    // 真正的提供者落地时必然漏掉一处, 且是**静默**失效 —— 见 MIGRATION_PROGRESS.md §8.8 判据 2)。
    // 当前唯一的消费方: 序位 41 VIP 拼 `GC_S_CHAR` 数据段的第 3 段(旧 `player->faction`)。
    // 序位 61 Faction(B7)落地后调用 `RegisterFactionReader(...)` 即可让需求校验与 GC_S_CHAR
    // 同时生效, 不需要改 VIP 的任何一行代码。未注册时返回 0(等价于"未加入自定义阵营")。
    int32 GetFaction(Player* player) const;

private:
    Req() = default;
    ~Req() = default;
    Req(Req const&) = delete;
    Req& operator=(Req const&) = delete;

    // 未注册的访问器统一返回 0 / 空, 读取时按"不满足/不展示"处理
    ReqValueGetter  m_vipLevelReader;
    ReqValueName    m_vipNameReader;
    ReqValueGetter  m_hrLevelReader;
    ReqValueGetter  m_rankLevelReader;
    ReqValueName    m_rankNameReader;
    ReqValueGetter  m_factionReader;
    ReqValueName    m_factionNameReader;
    ReqValueGetter  m_reincarnationReader;
    ReqValueGetter  m_spiritReader;
    ReqValueSpender m_spiritSpender;
    ReqValueGetter  m_tokenReader;
    ReqValueSpender m_tokenSpender;
    ReqCmdRunner    m_cmdRunner;
    ReqRateGetter   m_vipRateReader;
    ReqRateGetter   m_hrRateReader;
};

#define sReq Req::instance()

#endif