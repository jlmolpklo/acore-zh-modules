#ifndef MODZH_MISC_QUICKRESPONSE_H__
#define MODZH_MISC_QUICKRESPONSE_H__

// 序位 69 QuickResponse(抢答) —— 业务层。
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/QuickResponse/`
//         (QuickResponse.h 65 行 UTF-8 / QuickResponse.cpp 185 行 **GBK**)。
// 驱动方式: **借 game_event 当调度器** —— 事件 id 70 的"开 / 停"各触发一次:
//           开 → 随机抽一题并全服播报题干与选项; 停 → 给答对者发奖并全服播报。
//           玩家用 `.qd A|B|C|D` 作答。
// 迁移落点对照、等价性核对、缺陷清单、不可表达项: 见 QuickResponse.cpp 文件头。

#include "Define.h"
#include "ObjectGuid.h"

#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

class Player;

// game_event id —— 旧核心 `CustomEvent/Event.h:2 #define EVENT_ID_QUICK_RESPONSE 70`。
//
// ★ **值不可改**: 它是运营在世界库 `game_event` 表里配好的 id, 改了事件就再也触发不了
//   本模块(旧核心同样靠这个常量与那张表对齐)。旧核心把它放在 CustomEvent 域, 本模块
//   自带一份 —— 这正是 B5 序位 47a 预留的接缝: `CustomEvent::Start()` 对 70 已**提前 return**,
//   明确把分发权交给"各自模块的 GameEventScript"(见 mod-zh-instance/src/CustomEvent/CustomEvent.cpp:1050)。
constexpr uint16 QUICK_RESPONSE_EVENT_ID = 70;

// 播报前缀 —— 旧核心在 `Anounce()` 里逐句手写 **5 次**、`Reward()` 里再写 1 次(同一串字面量)。
constexpr char const* const kQuickResponseTag = "|cFFFF1717[抢答]|r ";

// 合法作答 —— 旧核心用 **4 次 `strcmp` 硬判**(`!= "A" && != "B" && != "C" && != "D"`)。
// 命名化后由 `IsValidAnswer()` 统一判定; 取值与旧核心逐字一致。
constexpr char const* const kQuickResponseChoices[] = { "A", "B", "C", "D" };

// `__抢答` 的一行配置(列序与 SELECT 逐字对齐: 奖励模板ID,问题文本,正确选项,选项A..D)。
struct QuickResponseTemplate
{
    uint32      rewId{0};           // 奖励模板ID(走 framework `sRew->Rew`)
    std::string question;           // 问题文本
    std::string correctAnswer;      // 正确选项(单字母 "A".."D")
    std::string answerA;            // 选项A(空串 = 该选项不播报)
    std::string answerB;            // 选项B
    std::string answerC;            // 选项C
    std::string answerD;            // 选项D
};

class QuickResponse
{
public:
    static QuickResponse* instance()
    {
        static QuickResponse instance;
        return &instance;
    }

    // 装载题库(旧 `Load()`) —— 世界库 `__抢答`。
    void Load();

    // 事件开始 —— 清空本轮作答记录, 随机抽一题, 全服播报题干与各非空选项(旧 `Anounce()`)。
    void Announce();

    // 事件结束 —— 给答对者发奖并全服播报(旧 `Reward()`)。
    void Reward();

    // 玩家作答(旧 `HandleQuickResponseCommand` 的业务部分, 由命令层调用)。
    void OnPlayerAnswer(Player* player, std::string answer);

    // true = 本题不接受作答(尚未出题 / 已结算) —— 旧 `GetAnswerFlag()`(旧成员名 `_answereFlag` 是拼写笔误)。
    //
    // ⚠️ 保留旧核心的公开读接口, 但**本仓库内暂无调用者**: 作答门禁已经收进 `OnPlayerAnswer()`
    //    (它必须在**同一次持锁**里做判定, 不能先调本函数再进去 —— 那会双重加锁)。
    //    留它是为了对齐旧核心的公开 API(旧 `.qd` 就是靠 `GetAnswerFlag()` 判门禁),
    //    以及给将来的 UI / gossip 类消费方一个只读入口。
    [[nodiscard]] bool IsClosed() const;

private:
    [[nodiscard]] static bool        IsValidAnswer(std::string const& answer);
    [[nodiscard]] static std::string ToUpper(std::string text);

    // ⚠️ 三个入口跑在**不同线程**上 ⇒ 必须加锁(旧核心**完全无锁**, 属旧核心缺陷, 见
    //    QuickResponse.cpp 文件头 (4) 缺陷 1):
    //      `Load()`                  世界线程(启动 / 手工 `.reload config`)
    //      `Announce()` / `Reward()` 世界线程(GameEventMgr 由 `World::Update` 驱动)
    //      `OnPlayerAnswer()`        世界会话线程(聊天命令)
    //    约定: **锁内只读写状态与拼串, 锁外发包 / 发奖**(与序位 67 ServerAnnounce 同款,
    //    避免持锁调用 `sRew->Rew()` 这种会进 DB / 其它模块的长路径)。
    mutable std::mutex _mutex;

    std::vector<QuickResponseTemplate> _questions;      // 题库(装载期一次性写入, 之后只读)
    std::unordered_set<ObjectGuid>     _answered;       // 本轮已作答(禁止重复答题)
    std::vector<ObjectGuid>            _correct;        // 本轮答对
    std::string                        _correctAnswer;  // 本轮正确答案(单字母)
    uint32                             _rewId{0};       // 本轮奖励模板ID
    bool                               _closed{true};   // 旧 `_answereFlag`: 初始 true = 尚未出题
};

#define sQuickResponse QuickResponse::instance()

#endif // MODZH_MISC_QUICKRESPONSE_H__
