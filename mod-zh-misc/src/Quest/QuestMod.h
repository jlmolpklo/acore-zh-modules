#ifndef MODZH_MISC_QUESTMOD_H__
#define MODZH_MISC_QUESTMOD_H__

// 序位 72 Quest(任务增强) —— 业务层。
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/Quest/QuestMod.{h,cpp}`
//         (QuestMod.h 40 行 UTF-8 / QuestMod.cpp 268 行 **GBK**)。
//
// 三条**互相独立**的入口(与旧核心一一对应):
//   ① 任务传送        —— MainFunc 菜单 `MF_QUEST_TELE` 列出"进行中且配了传送点的任务",
//                        玩家点条目 → sender `SENDER_QUEST_TELE` → 传送到 `_任务.任务传送坐标ID`。
//   ② 交任务随机奖励  —— 玩家交任务时按 `_任务.随机奖励几率N` 逐条掷骰, 命中即发 `随机奖励模板IDN`。
//   ③ 随机任务        —— MainFunc 菜单 `MF_RANDOM_QUEST` → 按 `_任务_随机配置.接到几率` 加权抽一个。
//
// ⚠️ 旧核心的 `QuestMod` 还有第四、第五个子功能(**接任务前需求判定** / **任务详情附加描述**),
//    它们靠**改核心**实现, 而新核心那两个位置**没有任何脚本钩子** ⇒ **定案不迁移**,
//    逐条留证见 QuestMod.cpp 文件头 (3)。表里对应的两列保留但**无消费者**。
//
// 迁移落点对照、等价性核对、缺陷清单、并发模型: 见 QuestMod.cpp 文件头。

#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Define.h"

class Object;
class Player;

// 旧 `QuestMod.h:1-2` 的两个宏 —— 命名化后仍在, 取值逐字一致。
constexpr uint32 QUEST_MOD_REW_COUNT      = 4;  // 旧 `MAX_QUEST_MOD_REW_COUNT`
constexpr uint32 QUEST_RANDOM_QUEST_LIMIT = 5;  // 旧 `MAX_RANDOM_QUEST_COUNT`

// 旧 `FunctionCollection.h:5 #define SENDER_QUEST_TELE 7000` —— 任务传送子菜单的 gossip sender。
// ★ **值不可改**: 它是旧核心 MainFunc 的硬编码常量, 且本模块注册进 framework 的 `RegisterSender`
//   用的是同一个键空间(见 MIGRATION_PROGRESS.md 的"注册表键分配"), 改值会与其它模块撞键。
constexpr uint32 QUEST_TELE_SENDER = 7000;

// `_任务` 的一行配置(只含本模块**实际消费**的列)。
// ⚠️ 旧 `QuestMod.h:5-12 struct QuestModTemplate` 还有 `reqId` / `desReq` 两个成员
//    (旧核心的"接任务前需求判定"), 本模块**刻意不迁移** —— 见文件头 (3)。
//    表里那两列保留(与线上表逐字一致)但**无消费者**,
//    详见 `sql/base/mod_zh_misc_world.sql` 的 `_任务` 注释。
struct QuestModTemplate
{
    uint32 telePosId{0};                          // 任务传送坐标ID(0 = 不提供传送)
    uint32 randomRewId[QUEST_MOD_REW_COUNT]{};    // 随机奖励模板ID1..4
    uint32 rewChance[QUEST_MOD_REW_COUNT]{};      // 随机奖励几率1..4(百分数, 0 = 不掷)
};

class QuestMod
{
public:
    static QuestMod* instance()
    {
        static QuestMod instance;
        return &instance;
    }

    // 装载两张表(旧 `Load()`): 世界库 `_任务` + `_任务_随机配置`。
    void Load();

    // ---- ① 任务传送 ----
    // 旧 `AddTeleGossip()` —— 列出玩家"进行中 + 配了传送点"的任务, 每个一条 gossip 条目。
    void AddTeleGossip(Player* player, Object* obj);
    // 旧 `Tele()` —— 点条目后按任务ID 取坐标并传送(坐标走 framework `_模板_坐标` 接缝)。
    void Tele(Player* player, uint32 questId);

    // ---- ② 交任务随机奖励 ----
    // 旧 `RandomReward()` —— 逐条按几率掷骰, 命中即 `sRew->Rew()`。
    void RandomReward(Player* player, uint32 questId);

    // ---- ③ 随机任务 ----
    // 旧 `AddRandomQuest()` —— 按"接到几率"加权抽一个**可领**的随机任务并发放。
    [[nodiscard]] bool AddRandomQuest(Player* player);
    // 旧 `AddAllRandomQuest()` —— 反复调用上者直到失败或达到上限。
    void AddAllRandomQuest(Player* player);

    // ---- 只读出口(全部在锁内完成; 供钩子层在**锁外**做副作用) ----
    //
    // ⚠️ 为什么不让钩子层直接读容器: 见 .cpp 文件头的"并发模型" ——
    //    `Load()` 跑世界线程, `OnQuestReward` 跑地图线程, MainFunc 处理器跑会话线程
    //    ⇒ 容器必须加锁; 而锁内**不许**调核心 / 发奖 / 发包(会进 DB 或其它模块的长路径)。
    //    因此统一成"锁内取快照 → 锁外干活"。

    // 任务传送: 快照"配了传送点(`任务传送坐标ID != 0`)的任务 ID"。表是运维手填的少量行, 成本可忽略。
    [[nodiscard]] std::vector<uint32> GetTeleportableQuestIds() const;
    // 任务传送: 取单个任务的传送点(0 = 未配)。
    [[nodiscard]] uint32 GetTelePosId(uint32 questId) const;
    // 交任务随机奖励: 取单个任务的 4 条(模板ID, 几率)。未配则返回全 0(调用方按"不掷"处理)。
    [[nodiscard]] QuestModTemplate GetRandomRewards(uint32 questId) const;
    // 随机任务: 快照(questId -> 接到几率)。
    [[nodiscard]] std::vector<std::pair<uint32, float>> SnapshotRandomQuests() const;

private:
    QuestMod() = default;
    ~QuestMod() = default;
    QuestMod(QuestMod const&) = delete;
    QuestMod& operator=(QuestMod const&) = delete;

    // 旧 `CanRandomReward()` —— 命名化(旧名把"掷一次骰"说成了"能否发奖")。
    [[nodiscard]] static bool RollChance(uint32 chance);

    // ⚠️ 三个入口跑在**不同线程**上 ⇒ 必须加锁(旧核心把两个容器放在**文件级全局变量**上,
    //    且**完全无锁**, 属旧核心缺陷, 见 .cpp 文件头 (4) 缺陷 (a)):
    //      `Load()`                       世界线程(启动 / 手工 `.reload config`)
    //      `RandomReward()`               地图线程(`OnQuestReward` 由玩家所在地图更新线程调)
    //      `AddTeleGossip()` / `Tele()`   世界会话线程(MainFunc 菜单)
    //      `AddRandomQuest()`             世界会话线程(MainFunc 菜单)
    //    约定: **锁内只做容器读改写, 锁外做一切核心调用 / 发奖 / 发包**(与序位 67/69 同款)。
    mutable std::mutex _mutex;

    std::unordered_map<uint32, QuestModTemplate> _questModMap;      // 任务ID -> 配置
    std::unordered_map<uint32, float>            _questRandomMap;   // 任务ID -> 接到几率
};

#define sQuestMod QuestMod::instance()

#endif // MODZH_MISC_QUESTMOD_H__
