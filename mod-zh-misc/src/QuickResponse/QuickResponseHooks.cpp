// ==================================================================================================
// mod-zh-misc / B8 · 序位 69 QuickResponse(抢答) —— 钩子层
//
// 旧核心四个侵入面 → 新核心钩子的逐条对照(详细留证见 QuickResponse.cpp 文件头):
//
//   旧核心出处                              新核心落点                                     状态
//   ------------------------------------------------------------------------------------------------
//   DataLoader.cpp:239  Load()              WorldScript::OnLoadCustomDatabaseTable         已迁移
//   DataLoader.cpp:280  LoadAll()           WorldScript::OnAfterConfigLoad(手工 .reload)    已迁移
//     (经 DataLoaderWorldScript)              ⚠️ 旧核心**本来就**支持 .reload 重载本表:
//                                             `DataLoaderWorldScript::OnAfterConfigLoad` 会调
//                                             `DataLoader::LoadAll()`, 而 `:239` 就在其中
//   Event.cpp:1057 → Anounce()              GameEventScript::OnStart(过滤 id == 70)        已迁移
//   Event.cpp:1169 → Reward()               GameEventScript::OnStop(过滤 id == 70)         已迁移
//   旧 QuickResponse.cpp:118 `.qd`           本模块自带的 CommandScript(表项 `"qd"`)        已迁移
//
// ★ 为什么是"本模块自带 CommandScript"而不是走 base 的注册表: 命令是**事件型入口**
//   (由玩家聊天触发), 不是"传模块状态"的接缝 ⇒ 按项目约定(纯函数走 base 直调, 注册表只为
//   传模块状态)自带一份即可, 与 B7 序位 53 CDK / B6 各序位的做法一致。
//
// ⚠️ 三个脚本类都**显式列出**了 `enabledHooks`, 因此必须把用到的钩子枚举**列全** ——
//    显式列了却漏掉某个 = 那个钩子静默失效(无编译期报错、运行时行为全无)。
//    详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
// ==================================================================================================

#include "QuickResponse.h"

#include <string>

#include "Chat.h"        // ChatHandler
#include "ChatCommand.h" // ChatCommandTable / Console
#include "Player.h"
#include "ScriptMgr.h"

using namespace Acore::ChatCommands;

namespace
{
// 旧 `DataLoader.cpp:239 sQuickResponse->Load()` + `DataLoader.cpp:280 LoadAll()`
// (后者被旧 `DataLoaderWorldScript::OnAfterConfigLoad` 调用 ⇒ 手工 `.reload config` 也会重载)。
//
// ⚠️ 两个钩子都**只**做装载: 启动走 `OnLoadCustomDatabaseTable`, 手工重载走
//    `OnAfterConfigLoad` 且加 `if (reload)` 守卫(启动时那个钩子也会跑一遍, 不加守卫就查两遍库)。
//    与 mod-zh-economy 序位 49-53 / mod-zh-misc 序位 67 的装载范式一致。
class ZhMiscQuickResponse_WorldScript : public WorldScript
{
public:
    ZhMiscQuickResponse_WorldScript() : WorldScript("ZhMiscQuickResponse_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    // 启动装载(世界库 `__抢答`)。
    void OnLoadCustomDatabaseTable() override
    {
        sQuickResponse->Load();
    }

    // 手工 `.reload config` 重载。`reload == false` 时是启动路径, 已由上一个钩子装载过 ⇒ 跳过。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sQuickResponse->Load();
    }
};

// 旧 `CustomEvent/Event.cpp:1057` / `:1169` —— 本事件(70)在旧 `Event::Start` / `Event::Stop`
// 里各有一处**提前 return** 的转发。B5 序位 47a 已把 `CustomEvent::Start()` 对 70 改为直接
// return(见 mod-zh-instance/src/CustomEvent/CustomEvent.cpp:1050), 分发权交给本类。
class ZhMiscQuickResponse_GameEventScript : public GameEventScript
{
public:
    ZhMiscQuickResponse_GameEventScript() : GameEventScript("ZhMiscQuickResponse_GameEventScript", {
        GAMEEVENTHOOK_ON_START,
        GAMEEVENTHOOK_ON_STOP
    }) { }

    // ⚠️ 这两个钩子会收到**全部** game_event id(不只是 70)⇒ 必须过滤。
    //    旧核心的等价物就是 `Event::Start/Stop` 里那两句 `if (eventId == EVENT_ID_QUICK_RESPONSE)`。
    //    漏掉过滤 = 服务器上**任何**一个游戏事件开始/结束都会抽一次题 / 发一次奖。
    void OnStart(uint16 eventId) override
    {
        if (eventId != QUICK_RESPONSE_EVENT_ID)
            return;

        sQuickResponse->Announce();
    }

    void OnStop(uint16 eventId) override
    {
        if (eventId != QUICK_RESPONSE_EVENT_ID)
            return;

        sQuickResponse->Reward();
    }
};

// 旧 `QuickResponse.cpp:118-179` 的 `QuickResponseScript`(表项 `{ "qd", SEC_PLAYER, true, ... }`)。
class ZhMiscQuickResponse_CommandScript : public CommandScript
{
public:
    ZhMiscQuickResponse_CommandScript() : CommandScript("ZhMiscQuickResponse_CommandScript") { }

    ChatCommandTable GetCommands() const override
    {
        // 旧语法 `{ "qd", SEC_PLAYER, true, &HandleQuickResponseCommand, "" }` 对应新语法
        // `{ "qd", handler, SEC_PLAYER, Console::Yes }`:
        //   * `SEC_PLAYER`(0) < `rbac::RBAC_PERM_COMMAND_RBAC`(200) ⇒ 新 `ChatCommand.cpp:523`
        //     走旧 `SEC_*` 路径(`GetSecurity() >= AccountTypes(0)`), **不查 RBAC 表**
        //     ⇒ 玩家命令**不需要任何 RBAC 数据**, 与旧核心逐字等价(见 QuickResponse.cpp 文件头 (3))。
        //   * `Console::Yes` = 旧第 3 参 `true`(允许控制台)。⚠️ 控制台没有 session, 由下面的
        //     空指针守卫兜住 —— 旧核心在这里是 `pChat->GetSession()->GetPlayer()` **裸解引用**
        //     (控制台 session 为 nullptr ⇒ 崩溃), 属旧核心潜在缺陷, 本实现加守卫修掉。
        static ChatCommandTable quickResponseCommandTable =
        {
            { "qd", HandleQuickResponseCommand, SEC_PLAYER, Console::Yes }
        };

        return quickResponseCommandTable;
    }

    // 旧 `HandleQuickResponseCommand` 的**命令层薄壳**: 只做"取玩家 + 转发"。
    // 业务判定(已结束 / 重复作答 / 格式 / 记分 / 达阈值停事件)全在 `OnPlayerAnswer` 里,
    // 与旧核心把这三段混在一个函数里不同 —— 便于单测与复用。
    static bool HandleQuickResponseCommand(ChatHandler* handler, Tail answer)
    {
        // 旧核心是 `Player* player = pChat->GetSession()->GetPlayer();` + `if (!player) return true;`
        // ⇒ 这里同样静默返回(控制台 / 尚未选角的会话都走这条)。
        Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
        if (!player)
            return true;

        sQuickResponse->OnPlayerAnswer(player, std::string(answer));
        return true;
    }
};
} // namespace

void AddSC_zh_misc_quickresponse()
{
    new ZhMiscQuickResponse_WorldScript();
    new ZhMiscQuickResponse_GameEventScript();
    new ZhMiscQuickResponse_CommandScript();
}
