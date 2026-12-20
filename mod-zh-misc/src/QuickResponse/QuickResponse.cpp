// ==================================================================================================
// mod-zh-misc / B8 · 序位 69 QuickResponse(抢答) —— 业务层
//
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/QuickResponse/`
//         (QuickResponse.h 65 行 UTF-8 / QuickResponse.cpp 185 行 **GBK**)。
// ==================================================================================================
//
// (1) 旧核心形态与侵入面
// --------------------------------------------------------------------------------------------------
//   驱动方式: **借 game_event 当调度器**。题库来自世界库 `__抢答`(一行一题), 事件 id 70 的
//   "开 / 停"各触发一次业务动作, 玩家用 `.qd A|B|C|D` 作答:
//     事件开始 → 清空本轮作答记录, 随机抽一题, 全服播报题干 + 各非空选项(旧 `Anounce()`)
//     事件结束 → 给答对者逐个发奖 + 全服播报(旧 `Reward()`)
//     答对人数达到开关 `ST_QUICK_RESPONSE` 的阈值 → 立刻 `StopEvent(70)` ⇒ 触发上面那条
//
//   侵入面共 4 处(全部是"直调" —— 与序位 68 GateWay 的"从未启用"相反, 本序位**确实在跑**):
//     a) `DataLoader.cpp:239  sQuickResponse->Load()`              ← 启动装载
//     b) `GameEventMgr.cpp:196  sEvent->Stop(event_id)`  在 `StopEvent` **开头**被无条件调用
//     c) `GameEventMgr.cpp:1288 sEvent->Start(event_id)` 在 `StartEvent` **末尾**被无条件调用
//   b) / c) 调的是旧 `CustomEvent/Event.cpp` 的 `Event::Start` / `Event::Stop`, 而它们各自
//   对本事件**提前 return**:
//        `Event.cpp:1057`  `if (eventId == EVENT_ID_QUICK_RESPONSE) { sQuickResponse->Anounce(); return; }`
//        `Event.cpp:1169`  `if (eventId == EVENT_ID_QUICK_RESPONSE) { sQuickResponse->Reward();  return; }`
//   ⇒ 业务动作**只有这两个入口**。
//     d) `.qd` 命令(旧 `QuickResponse.cpp:118-179`, `SEC_PLAYER`)—— 第三个入口。
//   ⚠️ 另有一处"看起来是侵入面、其实是常量": 旧 `Event.h:2` 的
//      `#define EVENT_ID_QUICK_RESPONSE 70` 只产生一个字面量, 不产生调用。
//
//   ★ `AddSC_QuickResponse()`(旧 `QuickResponse.cpp:181-184`)**真的 `new QuickResponseScript();`**
//     ⇒ 命令**已注册**, 与序位 68 GateWay 的 `AddSC_*` 函数体只有一行注释**完全不同**。
//     判据 11 的应用: 必须打开 `AddSC_*` 的**函数体**看, 不能只看 `ScriptLoader.cpp` 有没有调它。
//
// (2) 新核心落点对照
// --------------------------------------------------------------------------------------------------
//   旧出处                                新核心落点                                    状态
//   --------------------------------------------------------------------------------------------------
//   DataLoader.cpp:239  Load()            WorldScript::OnLoadCustomDatabaseTable          已迁移
//   (经 DataLoaderWorldScript 的 LoadAll()) WorldScript::OnAfterConfigLoad(reload 时)      已迁移
//                                          ⚠️ 旧核心**本来就支持** `.reload config` 重载本表:
//                                          `DataLoaderWorldScript::OnAfterConfigLoad` 会调
//                                          `DataLoader::LoadAll()`, 而 `:239` 就在其中
//   Event.cpp:1057 → Anounce()            GameEventScript::OnStart(eventId == 70)         已迁移
//   Event.cpp:1169 → Reward()             GameEventScript::OnStop(eventId == 70)          已迁移
//   旧 QuickResponse.cpp:118 `.qd`         CommandScript + ChatCommandTable(".qd")         已迁移
//
//   ★ 分发权的接缝(B5 序位 47a 已预留): 新核心 `CustomEvent::Start()` 对 70 **提前 return**,
//     并把分发权交给"各自模块的 GameEventScript" —— 见
//     `mod-zh-instance/src/CustomEvent/CustomEvent.cpp:1050` 的注释与
//     `CustomEventHooks.cpp:185-202` 的钩子模板。本模块**自带一份事件 id 常量**
//     (`QUICK_RESPONSE_EVENT_ID`, 见 .h), 正是那个接缝要求的形态。
//
//   ⚠️ `GameEventScript::OnStart` / `OnStop` 会收到**全部** game_event id ⇒ 钩子层必须
//      `if (eventId != QUICK_RESPONSE_EVENT_ID) return;`。旧核心的等价物就是 `Event::Start/Stop`
//      里那两句 `if (eventId == EVENT_ID_QUICK_RESPONSE)`。漏掉这个过滤 = 对**所有**事件抽题。
//
// (3) 等价性核对(逐条)
// --------------------------------------------------------------------------------------------------
//   * **时序**: 新旧一致 —— `sScriptMgr->OnGameEventStart` 都在 `AddActiveEvent` **之后**
//     (新 `GameEventMgr.cpp:145→155` / `:173→188`; 旧在 `StartEvent` 末尾);
//     `OnGameEventStop` 都在 `RemoveActiveEvent` **之后**(新 `GameEventMgr.cpp:199→237`;
//     旧 `StopEvent` 里 `RemoveActiveEvent` 也在 `sEvent->Stop()` 之后)。⇒ 不引入新差异。
//   * **抽题**: 旧 `urand(0, len-1)` + `for` 扫描找 `i == urand_i` ⇒ 等价于"直接取下标";
//     本实现改为单索引取值(分布完全相同, 少一趟线性扫描)。
//   * **选项播报**: 旧核心 4 段重复的 `if (!answerX.empty())` ⇒ 本实现用"成员指针数组 +
//     选项名数组"同序循环, 输出逐字一致: `|cFFFF1717[抢答]|r [ A ] <选项A>`(方括号内两侧各一空格)。
//   * **正确答案**: 取世界库 `正确选项` 列原值, **不做任何规范化** —— 与旧核心一致。
//     ⚠️ 运营约定: 该列必须是**大写**单字母(`A`..`D`)。玩家的作答在比较前会被转成大写
//     (`ToUpper`), 而这一侧不转 ⇒ 线上若配了小写, **旧核心本来就永远不匹配**; 本实现保持
//     同一行为(不擅自改数据契约 —— 改了等于静默改变发奖结果)。
//   * **作答门禁**: 判据从旧的"`!IsActiveEvent(70) || 标志位`"收敛为"标志位"单条件,
//     观测行为不变(可判定性证明见 (4) 缺陷 6)。
//   * **"已结束" / "重复答题" 的文案与通道**: 逐字保留 —— 均为 `SendAreaTriggerMessage`
//     (屏幕中上方提示), 前缀 `|cFFFF1717[抢答]|r `。
//   * **格式错误提示的通道**: 旧 `ChatHandler(player->GetSession()).PSendSysMessage(...)`
//     (聊天框) ⇒ 保留同一通道。
//   * **答对后的奖励与播报**: `sRew->Rew(player, rewId)`(framework 接缝, 无倍数) +
//     全服播报 `<显示名(带色)>抢答正确,真是才高八斗！`; 显示名走 base 接缝
//     `sCF->GetNameLink(player, nameLink, nameLinkWithColor)`。
//   * **查找玩家**: 旧 `ObjectAccessor::FindPlayerInOrOutOfWorld(MAKE_NEW_GUID(low, 0, HIGHGUID_PLAYER))`
//     的实现就是 `HashMapHolder<Player>::Find`(旧 `ObjectAccessor.h:99-102`)⇒ 与新的
//     `ObjectAccessor::FindConnectedPlayer(guid)` **逐字同构**(`ObjectAccessor.cpp:257`),
//     **不加载离线玩家**(旧名字有误导性)。⇒ 用 `FindConnectedPlayer`, 无新增差异。
//     ⚠️ 也**不用** `FindPlayer` / `FindPlayerByLowGUID` —— 那两个带 `IsInWorld()` 过滤,
//     语义比旧核心**更严**(会漏掉"已登录但尚未进世界"的答对者)。
//   * **`.qd` 的入参形态**: 旧 `const char* msg` 取整行 ⇒ 新 `Acore::ChatCommands::Tail`,
//     语义相同(取该命令之后的整行)。
//   * **命令权限**: `SEC_PLAYER`。判据: 新 `ChatCommand.cpp:519-523` 对
//     `RequiredLevel < rbac::RBAC_PERM_COMMAND_RBAC(=200)` 走旧 `SEC_*` 路径
//     (`GetSecurity() >= AccountTypes(level)`), **不查 RBAC 表** ⇒ 玩家命令**不需要任何
//     RBAC 数据**, 与旧核心的 `SEC_PLAYER` 逐字等价。
//   * **阈值开关**: `ST_QUICK_RESPONSE = 23`(base `Switch.h:37`, 注释"可获得奖励的抢答人数设置")
//     —— 调用与序号原样保留。⚠️ 旧写法的比较是 `size_t >= int32`, 负值会被符号扩展成极大值
//     ⇒ "永远不自动停事件"; 本实现**显式写出同一转换**(不"顺手修"成 clamp), 见 `OnPlayerAnswer`。
//   * **空参**: 旧 `.qd` 首行 `if (!*msg) return true;` ⇒ 静默返回。本实现保持静默。
//   * **`PSendSysMessage` / `SendAreaTriggerMessage` 的 fmt 陷阱**: 新核心这两个方法都有
//     `char const* fmt, Args&&...` 的**变参模板重载**(`Chat.h:140` / `WorldSession.h:449`)
//     ⇒ 直接传字符串字面量会被当成 `fmt` 格式串解析, 文案里出现 `{` 就抛 `fmt` 异常。
//     本实现一律**显式传 `std::string_view`**, 命中非模板重载(`Chat.h:137` / `WorldSession.h:446`)。
//
// (4) 已修复的旧核心缺陷
// --------------------------------------------------------------------------------------------------
//   (1) **完全无锁 ⇒ 真实数据竞争**。
//       旧核心三个入口跨线程: `Load()` 世界线程 / `Anounce()`·`Reward()` 世界线程
//       (GameEventMgr 由 `World::Update` 驱动) / `HandleQuickResponseCommand()` **世界会话线程**,
//       而共享的 `QuickResponsePlayerVec` / `CorrectResponsePlayerVec`(两个 `std::vector<uint32>`)
//       与 `_answer` / `_answereFlag` / `_rewId` **全裸访问** —— 旧 `QuickResponse.cpp:8-10` 甚至是
//       **文件级全局变量**。这是未定义行为: 玩家在事件开始/结束的同一瞬间敲 `.qd`,
//       就可能撞上 `Anounce()` 的 `clear()` 而读到已释放内存。
//       ⇒ 本实现把三块状态收进类内、统一用 `_mutex` 保护, 并约定
//         **锁内只读写状态与拼串, 锁外发包 / 发奖**(与序位 67 ServerAnnounce 同款)。
//   (2) **`_answereFlag` / `_rewId` 未初始化 + `Load()` 提前 return 的缺口**。
//       旧 `QuickResponse.h:62` 是 `bool _answereFlag;`(**没有初值**), 而
//       `Load()` 的三行初始化(`SetAnswerFlag(true)` / `SetAnswer("A")` / `SetRewId(0)`)
//       **排在 `if (!result) return;` 之后** ⇒ 只要查询失败(表不存在 / 世界库连不上),
//       这三行**一行都不执行**, `_answereFlag` 就保持**不确定值**:
//       读到 `true` ⇒ 抢答永远"已结束"; 读到 `false` ⇒ 未出题也接受作答。
//       ⇒ 本实现给所有成员**类内初值**(`_closed{true}` / `_rewId{0}`), 且 `Load()`
//         **无论查询成败都完整复位**。
//   (3) **`Load()` "清了一半再失败"**。旧写法先 `QuickResponseVec.clear()` 再查库,
//       查询失败时题库已被清空、状态又未复位(见缺陷 2)。
//       ⇒ 本实现先装到**局部容器**、最后一次 `swap` 换入(与序位 67 ServerAnnounce 同款)。
//   (4) **`urand(0, len - 1)` 在题库为空时无符号下溢**。
//       旧 `uint32 len = QuickResponseVec.size(); uint32 urand_i = urand(0, len - 1);`
//       ⇒ `len == 0` 时实参是 `0xFFFFFFFF`, 抽出的下标毫无意义(全靠 `for` 循环一次都不命中
//       才"没出事")。⇒ 本实现先判空再取随机数, 并**显式收尾**(`_closed = true`, 不播报)。
//   (5) **`::toupper` 的未定义行为**。旧 `std::transform(..., ::toupper)` 直接把 `char` 传给
//       `::toupper`; `char` 为负值(UTF-8 / GBK 高位字节)时是 UB。
//       ⇒ 本实现按标准要求先转 `unsigned char`(`ToUpper`)。
//   (6) **`Reward()` 在"无人答对"时提前 return, 留下未复位状态**:
//       `_answereFlag` 不置位、`QuickResponsePlayerVec` 不清空, 旧核心只靠
//       `!IsActiveEvent(70)` 兜住(而那是一次**跨线程裸读** `GameEventMgr::_activeEvents`)。
//       ⇒ 本实现让 `Reward()` **无条件收尾**(置 `_closed = true` + 清空本轮两个容器),
//         于是"是否在出题中"由**单一状态位**即可判定, 消掉了那次跨线程裸读。
//         可判定性: `_closed` 只被三处改写 —— `Load()` 置 true、`Anounce()` 置 false、
//         `Reward()` 置 true; 后两者分别只由 `OnStart` / `OnStop` 触发
//         ⇒ `_closed == false` **当且仅当**本模块正处于一轮出题中。
//   (7) **命名化裸字面量**: 前缀 `|cFFFF1717[抢答]|r ` 旧核心手写 6 次、4 次 `strcmp` 硬判
//       `"A".."D"`、4 段重复的选项播报 ⇒ 收进 `kQuickResponseTag` / `kQuickResponseChoices`
//       与同序循环(见 .h 与本文件的 `kChoiceMembers`)。
//   ⚠️ 以下两条**不计入缺陷数**, 但一并登记:
//       * 旧成员名 `_answereFlag` 是拼写笔误(应为 `_answerFlag`) ⇒ 新实现按语义命名 `_closed`
//         (语义同向: `true` = 已结束, 避免"双重否定"读错)。
//       * 旧 `GetAnswer()` 返回 `std::string` **按值**(每次调用一次拷贝) ⇒ 新实现不暴露
//         `_correctAnswer` 的拷贝接口(状态只在锁内使用)。
//
// (5) 已知差异 / 不迁移项
// --------------------------------------------------------------------------------------------------
//   * **无"不迁移"项** —— 四个侵入面全部落地(与序位 68 GateWay 相反)。
//   * **唯一有意差异**: 缺陷 (2)(3)(4)(6) 涉及的"查询失败 / 题库为空 / 无人答对"三种边角
//     情形的状态复位, 见 (4)。正常路径(查询成功 + 有人答对)逐字等价。
//   * ⚠️ 旧 `Load()` 成功时会 `SetAnswer("A")`(把正确答案预置成 `"A"`)。本实现改为
//     `_correctAnswer.clear()`。两者**观测等价**: 该值只在 `_closed == false` 时被比较,
//     而 `_closed` 只在 `Anounce()` 里被置 false, 同一临界区内就会写入真实答案。
//   * ⚠️ `.reload config` **发生在一轮抢答进行中**时: 旧 `Load()` 会把 `_answereFlag` 置 true
//     (本轮作废)但**不清** `CorrectResponsePlayerVec`, 于是事件停止时 `Reward()` 会拿着
//     `_rewId = 0` 去给旧名单发奖(空操作)。本实现连同本轮作答记录一起清掉 ⇒ 不发奖。
//     两者观测等价, 后者更干净。
//   * ⚠️ **数据库侧**: 全仓(含旧核心 `data/sql` 与 3.3 MB 补丁 `commit-24bdf9e`)搜不到
//     `__抢答` / `_quick_response` 的 **DDL 或 INSERT** ⇒ 表是线上运维手建的。
//     与序位 67 `__全服提示` 同判据: 本模块补一份 `CREATE TABLE IF NOT EXISTS`(线上是空操作),
//     **不 DROP**、不迁英文表 `_quick_response`。见 `sql/base/mod_zh_misc_world.sql`。
//
// (6) 并发
// --------------------------------------------------------------------------------------------------
//   见 `QuickResponse.h` 的"线程模型"。本文件的约定: **锁内只读写状态与拼串, 锁外发包 / 发奖**。
//   ⚠️ `OnPlayerAnswer()` 里那次 `sGameEventMgr->StopEvent(70)` **必须在释放 `_mutex` 之后**调用
//      —— 它会同步回调 `GameEventScript::OnStop` → `Reward()`, 而 `Reward()` 也要拿 `_mutex`;
//      非递归 `std::mutex` 在**同一线程**上重入 = 自死锁。
// ==================================================================================================

#include "QuickResponse.h"

#include <cctype>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Chat.h"            // ChatHandler
#include "CommonFunc.h"      // sCF->GetNameLink(mod-zh-base 接缝)
#include "DatabaseEnv.h"     // WorldDatabase
#include "GameEventMgr.h"    // sGameEventMgr->StopEvent
#include "IWorld.h"          // SERVER_MSG_STRING
#include "Log.h"             // LOG_INFO / LOG_WARN
#include "ObjectAccessor.h"  // ObjectAccessor::FindConnectedPlayer
#include "Player.h"
#include "QueryResult.h"     // QueryResult / Field
#include "Random.h"          // urand
#include "Reward.h"          // sRew->Rew(mod-zh-framework 接缝)
#include "Switch.h"          // sSwitch->GetValue(ST_QUICK_RESPONSE)
#include "WorldSession.h"    // WorldSession::SendAreaTriggerMessage
#include "WorldSessionMgr.h" // sWorldSessionMgr

namespace
{
// 世界库 `__抢答`。列名与列序必须与 `sql/base/mod_zh_misc_world.sql` 的建表**逐字一致**
// (apps/verify_module.py 第 [6] 项双向核对)。
//
// ⚠️ 表名是**中文**。旧核心 `QuickResponse.cpp:16-18` 是
//     `sWorld->getBoolConfig(CONFIG_ZHCN_DB) ? "…FROM __抢答" : "…FROM _quick_response"`
//     的三元式, 线上跑中文分支 ⇒ 中文名就是线上真实表名(CONVENTIONS.md §4.5 / §4.6)。
//     英文表 `_quick_response` **不迁移**(线上未使用; 与序位 37 `__招募` / 60 `__玩家掉落` /
//     61 `__自定义阵营` / 67 `__全服提示` 同一判据)。
//
// ⚠️ 这里用**裸 SQL** 而不是 `PreparedStatement`: 语句枚举(`WORLD_SEL_*`)在核心源码里,
//     本模块不许改核心 ⇒ 加不了语句 ID(与 B5 序位 47b-3 / B7 序位 66 同一判据)。本表是运维
//     手工维护的少量配置行, 且只在启动 / 手工 `.reload config` 时查一次。
char const* const kSelectQuestionsSql =
    "SELECT `奖励模板ID`,`问题文本`,`正确选项`,`选项A`,`选项B`,`选项C`,`选项D` FROM `__抢答`";

// 四条回话文案 —— 逐字取自旧核心, 前缀统一由 `kQuickResponseTag` 拼(旧核心是把前缀手写进每一句)。
char const* const kClosedText    = "已结束！";                        // 旧 QuickResponse.cpp:135
char const* const kDuplicateText = "禁止重复答题！";                  // 旧 QuickResponse.cpp:141
char const* const kBadFormatText = "正确答题格式为：.qd A 或 .qd a";  // 旧 QuickResponse.cpp:151
char const* const kCorrectText   = "抢答正确,真是才高八斗！";         // 旧 QuickResponse.cpp:109

// 四个选项字段的**成员指针**表 —— 与 .h 的 `kQuickResponseChoices`("A".."D")**必须同序同长**。
// 旧核心是 4 段复制粘贴的 `if (!answerX.empty())`, 顺序即 A→B→C→D。
// 用成员指针而不是写 4 个分支, 是为了让"顺序"这件事只存在于一处(改一处即全对)。
using ChoiceMember = std::string QuickResponseTemplate::*;
constexpr ChoiceMember kChoiceMembers[] =
{
    &QuickResponseTemplate::answerA,
    &QuickResponseTemplate::answerB,
    &QuickResponseTemplate::answerC,
    &QuickResponseTemplate::answerD
};
static_assert(std::size(kChoiceMembers) == std::size(kQuickResponseChoices),
    "选项字段表与选项名表必须同长, 否则播报会错位或越界");

// 作答判定结果 —— 消息一律**在锁外**发(见文件头 (6))。
enum AnswerOutcome
{
    ANSWER_OUTCOME_SILENT,     // 已记入作答(答对 / 答错都静默, 与旧核心一致)
    ANSWER_OUTCOME_CLOSED,     // 本题不接受作答
    ANSWER_OUTCOME_DUPLICATE,  // 重复作答
    ANSWER_OUTCOME_BAD_FORMAT  // 选项不是 A..D
};
} // namespace

void QuickResponse::Load()
{
    // 先装到局部容器, 最后一次换入(见文件头缺陷 3)。
    std::vector<QuickResponseTemplate> loaded;

    if (QueryResult result = WorldDatabase.Query(kSelectQuestionsSql))
    {
        do
        {
            Field* fields = result->Fetch();

            QuickResponseTemplate question;
            question.rewId         = fields[0].Get<uint32>();
            question.question      = fields[1].Get<std::string>();
            question.correctAnswer = fields[2].Get<std::string>();
            question.answerA       = fields[3].Get<std::string>();
            question.answerB       = fields[4].Get<std::string>();
            question.answerC       = fields[5].Get<std::string>();
            question.answerD       = fields[6].Get<std::string>();

            loaded.push_back(std::move(question));
        } while (result->NextRow());
    }

    size_t count = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);

        _questions.swap(loaded);

        // ★ 已修复的旧核心缺陷 (2)(3): 无论查询成败都**完整复位**。
        //   旧核心这三行排在 `if (!result) return;` 之后 ⇒ 查询失败时一行都不执行,
        //   未初始化的 `_answereFlag` 就带着不确定值继续跑。
        //
        //   ⚠️ `_answered` / `_correct` 也要清: `.reload config` 若发生在一轮抢答进行中,
        //      本轮必须整体作废(旧核心靠 `SetAnswerFlag(true)` 作废, 但不清作答名单 ⇒
        //      见文件头 (5) 的说明)。这里一并清掉, 语义更干净。
        _closed = true;
        _correctAnswer.clear();
        _rewId = 0;
        _answered.clear();
        _correct.clear();

        count = _questions.size();
    }

    LOG_INFO("module.mod-zh-misc", ">> 已装载 {} 条抢答题库(`__抢答`)。", count);
}

void QuickResponse::Announce()
{
    // 锁内只读写状态与拼串, 发包在锁外(见文件头 (6))。
    std::vector<std::string> messages;
    bool                     empty = false;

    {
        std::lock_guard<std::mutex> lock(_mutex);

        // 新一轮 ⇒ 清空上一轮的作答记录(旧 `Anounce()` 抽到题后同样立刻清两个容器)。
        _answered.clear();
        _correct.clear();

        if (_questions.empty())
        {
            // ★ 已修复的旧核心缺陷 (4): 旧写法 `urand(0, len - 1)` 在 `len == 0` 时
            //   无符号下溢成 `0xFFFFFFFF`(靠 `for` 循环一次都不命中才"没出事")。
            //   这里显式收尾: 本轮不开题, 也不播报 —— 与旧核心的实际观测效果一致。
            _closed = true;
            _correctAnswer.clear();
            _rewId = 0;
            empty = true;
        }
        else
        {
            // 旧写法是 `urand(0, len - 1)` + `for` 扫描找 `i == urand_i`;
            // 直接取下标等价(见文件头 (3))。此处 `_questions` 已确认非空 ⇒ 不会下溢。
            uint32 const index = urand(0, uint32(_questions.size()) - 1);
            QuickResponseTemplate const& question = _questions[index];

            _closed        = false;
            _correctAnswer = question.correctAnswer;
            _rewId         = question.rewId;

            // 题干 + 各非空选项, 逐条全服播报(旧核心是一句一次 `SendServerMessage`)。
            messages.push_back(std::string(kQuickResponseTag) + question.question);

            for (size_t i = 0; i < std::size(kChoiceMembers); ++i)
            {
                std::string const& option = question.*(kChoiceMembers[i]);
                if (!option.empty())
                    messages.push_back(std::string(kQuickResponseTag) + "[ " +
                        kQuickResponseChoices[i] + " ] " + option);
            }
        }
    }

    if (empty)
    {
        LOG_WARN("module.mod-zh-misc",
            ">> 抢答题库为空(`__抢答` 无可用行), 事件 {} 开始但不播报。", QUICK_RESPONSE_EVENT_ID);
        return;
    }

    // 旧 `sWorld->SendServerMessage(SERVER_MSG_STRING, text)` ⇒
    // 新 `sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, message, nullptr)`
    // (`WorldSessionMgr.cpp:461`; `player == nullptr` 分支 = `SendGlobalMessage` 全服广播)。
    for (std::string const& message : messages)
        sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, message, nullptr);
}

void QuickResponse::Reward()
{
    // 锁内只取快照(答对者名单 + 本轮奖励模板ID), 发奖与播报一律在锁外
    // (见文件头 (6): `sRew->Rew()` 会进 DB / 其它模块, 不宜持锁)。
    std::vector<ObjectGuid> winners;
    uint32                  rewId = 0;

    {
        std::lock_guard<std::mutex> lock(_mutex);

        // ★ 已修复的旧核心缺陷 (6): 旧 `Reward()` 在"无人答对"时**提前 return**,
        //   留下未复位状态(标志位不置位、作答名单不清)。这里**无条件收尾** ⇒
        //   "是否在出题中"由单一状态位 `_closed` 即可判定, `.qd` 不必再去跨线程裸读
        //   `GameEventMgr::_activeEvents`(可判定性证明见文件头 (4) 缺陷 6)。
        _closed = true;
        _answered.clear();

        winners.swap(_correct);
        rewId = _rewId;
        _rewId = 0;
    }

    // 无人答对 ⇒ 不发奖、不播报(与旧核心的提前 return 同观测效果)。
    if (winners.empty())
        return;

    for (ObjectGuid const& guid : winners)
    {
        // 旧 `ObjectAccessor::FindPlayerInOrOutOfWorld` 与 `FindConnectedPlayer` 逐字同构,
        // **不加载离线玩家**(见文件头 (3))。答对后立刻下线的玩家在这里被静默跳过 —— 与旧核心一致。
        Player* player = ObjectAccessor::FindConnectedPlayer(guid);
        if (!player)
            continue;

        sRew->Rew(player, rewId);

        std::string nameLink;
        std::string nameLinkWithColor;
        sCF->GetNameLink(player, nameLink, nameLinkWithColor);

        sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING,
            std::string(kQuickResponseTag) + nameLinkWithColor + kCorrectText, nullptr);
    }
}

void QuickResponse::OnPlayerAnswer(Player* player, std::string answer)
{
    if (!player)
        return;

    // 旧 `.qd` 首行 `if (!*msg) return true;` ⇒ 空参**静默**返回(见文件头 (3))。
    if (answer.empty())
        return;

    ObjectGuid const  guid       = player->GetGUID();
    std::string const normalized = ToUpper(std::move(answer));

    // 阈值开关在锁外读(它不归 `_mutex` 管)。
    // ⚠️ 旧写法的比较是 `CorrectResponsePlayerVec.size() >= sSwitch->GetValue(...)`:
    //    左边 `size_t`、右边 `int32` ⇒ 负值会被符号扩展成极大值 ⇒ "永远不自动停事件"。
    //    这里**显式写出同一转换**, 不"顺手修"成 clamp —— 那会改变线上语义(见文件头 (3))。
    size_t const rewardLimit = static_cast<size_t>(sSwitch->GetValue(ST_QUICK_RESPONSE));

    AnswerOutcome outcome   = ANSWER_OUTCOME_SILENT;
    bool          stopEvent = false;

    {
        std::lock_guard<std::mutex> lock(_mutex);

        // ★ 判定顺序与旧 `.qd` **逐条一致**(旧: 先"已结束"、再"重复答题"、最后校验格式)。
        //   顺序本身是行为的一部分 —— `.qd xyz` 在已结束时旧核心回的是"已结束！"而不是格式提示。
        if (_closed)
            outcome = ANSWER_OUTCOME_CLOSED;
        else if (_answered.find(guid) != _answered.end())
            outcome = ANSWER_OUTCOME_DUPLICATE;
        else if (!IsValidAnswer(normalized))
            outcome = ANSWER_OUTCOME_BAD_FORMAT;
        else
        {
            _answered.insert(guid);

            if (normalized == _correctAnswer)
            {
                _correct.push_back(guid);
                stopEvent = _correct.size() >= rewardLimit;
            }
        }
    }

    switch (outcome)
    {
        case ANSWER_OUTCOME_CLOSED:
            // ⚠️ 显式传 `std::string_view`: 直接传字面量会命中 `WorldSession.h:449` 的
            //    变参模板重载, 把文案当 `fmt` 格式串解析(见文件头 (3) 末条)。
            player->GetSession()->SendAreaTriggerMessage(std::string_view(kClosedText));
            break;
        case ANSWER_OUTCOME_DUPLICATE:
            player->GetSession()->SendAreaTriggerMessage(std::string_view(kDuplicateText));
            break;
        case ANSWER_OUTCOME_BAD_FORMAT:
            // 旧核心走 `ChatHandler(player->GetSession()).PSendSysMessage(...)`(聊天框)。
            ChatHandler(player->GetSession()).PSendSysMessage(std::string_view(kBadFormatText));
            break;
        case ANSWER_OUTCOME_SILENT:
        default:
            // 答对 / 答错都静默 —— 旧核心同样不回话(结果只在事件结束时全服播报)。
            break;
    }

    // ⚠️ 必须在**释放 `_mutex` 之后**调用: `StopEvent()` 会同步回调
    //    `GameEventScript::OnStop` → `Reward()`, 而 `Reward()` 也要拿 `_mutex`
    //    —— 非递归 `std::mutex` 在同一线程上重入 = 自死锁(见文件头 (6))。
    if (stopEvent)
        sGameEventMgr->StopEvent(QUICK_RESPONSE_EVENT_ID);
}

bool QuickResponse::IsClosed() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _closed;
}

bool QuickResponse::IsValidAnswer(std::string const& answer)
{
    // 旧核心是 4 次 `strcmp` 硬判(`!= "A" && != "B" && != "C" && != "D"`)⇒ 命名化(见文件头缺陷 7)。
    for (char const* const choice : kQuickResponseChoices)
        if (answer == choice)
            return true;

    return false;
}

std::string QuickResponse::ToUpper(std::string text)
{
    // ★ 已修复的旧核心缺陷 (5): 旧 `std::transform(answer.begin(), answer.end(), answer.begin(),
    //   ::toupper)` 直接把 `char` 传给 `::toupper`; `char` 为负值(UTF-8 / GBK 高位字节)时是
    //   未定义行为。按标准要求先转 `unsigned char`。
    for (char& c : text)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    return text;
}
