#include "ModZhBaseLoader.h"

#include "DataLoader.h"
#include "MyString.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "Switch.h"

// 序位 1: String 文本库
// 在新核心的自定义数据库表加载时机 (World::SetInitialWorldSettings -> sScriptMgr->OnLoadCustomDatabaseTable)
// 中拉取 __提示文本 文本表。
class ZhBaseString_WorldScript : public WorldScript
{
public:
    // ⚠️ 本类**刻意不传**钩子列表 —— 按 `WorldScript.cpp:90-93`, 空列表的语义是"启用全部钩子",
    //    故 override 任意钩子都会生效, 不存在"忘记登记钩子 ⇒ 静默失效"的风险。
    ZhBaseString_WorldScript() : WorldScript("ZhBaseString_WorldScript") { }

    void OnLoadCustomDatabaseTable() override
    {
        sString->Load();
    }

    // 旧核心 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 false)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在开服时把表白读一遍。
    // ⚠️ 线程安全: `Load()` 内部已串行化, `GetText()` 走"原子指针 + 旧表延迟回收"
    //    ⇒ 地图线程读者**零阻塞、零悬垂**(见 MyString.h 的"墓地")。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sString->Load();
    }
};

// 序位 2: Switch 开关配置
class ZhBaseSwitch_WorldScript : public WorldScript
{
public:
    // ⚠️ 本类**刻意不传**钩子列表 —— 空列表 = 启用全部钩子(见 `WorldScript.cpp:90-93`)。
    ZhBaseSwitch_WorldScript() : WorldScript("ZhBaseSwitch_WorldScript") { }

    void OnLoadCustomDatabaseTable() override
    {
        sSwitch->Load();
    }

    // 旧核心 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`) **早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在开服时把表白读一遍。
    // ⚠️ 线程安全: 容器走"原子换指针 + 旧表永不释放", 三个派生值走 `std::atomic`
    //    ⇒ 地图线程读者(AntiFarm / AntiCheat / VIP / LoginAnnounce)零阻塞、零竞争。
    // ⚠️ 下游影响: `mod-zh-combat/AntiCheat` 在 `SaveAndNotice()` 里**现读**
    //    `sSwitch->GetValue(ST_ANTICHEAT)`(不做成员快照) ⇒ 本表 reload 后其处置方式
    //    **自动跟随**, 无需级联重载。
    //    ⚠️ 但 `AntiCheat.h` 里"`SwitchVec` 启动装载后只读"的无锁前提已因本次改动失效 ——
    //    现由"原子换指针 + 旧表永不释放"保证, 该处注释已同步更新。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sSwitch->Load();
    }
};

// 序位 4: DataLoader 数据加载（骨架：self-only，其余模块 Load 已下放各自模块）
class ZhBaseDataLoader_WorldScript : public WorldScript
{
public:
    // ⚠️ 本类**刻意不传**钩子列表 —— 空列表 = 启用全部钩子(见 `WorldScript.cpp:90-93`)。
    ZhBaseDataLoader_WorldScript() : WorldScript("ZhBaseDataLoader_WorldScript") { }

    void OnLoadCustomDatabaseTable() override
    {
        sDataLoader->Load();
    }

    // 旧核心 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`) **早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在开服时把 6 张表白读一遍。
    // ⚠️ 同步策略分两类(见 DataLoader.h 文件头): 5 张只读表走双缓冲(读者零阻塞),
    //    `PlayerDropRateMap` 是可写表(`AddLootPl`)故走互斥量。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sDataLoader->Load();
    }
};

// 序位 4b: 聊天屏蔽词替换
//
// 旧核心是在**核心文件** `src/server/game/Handlers/ChatHandler.cpp:305-306` 里直接做的:
//     for (auto itr = DirtyWordVector.begin(); itr != DirtyWordVector.end(); itr++)
//         sString->Replace(msg, *itr, "***");
// 零核心改动 ⇒ 改挂 `PlayerScript::OnPlayerBeforeSendChatMessage`。
// 触发点: `src/server/game/Handlers/ChatHandler.cpp:364` —— `msg` 是**非 const 引用**，可原地改写。
//   位置对照: 旧核心在 `recvData >> msg`(旧 :266-298) 之后、255 长度检查(旧 :312) 之前;
//             新核心在消息读取(:255-283) + 校验(:292-362) 之后、`switch (type)` 派发(:366) 之前。
//             ⚠️ 新核心的钩子比旧核心晚一点（落在"畸形字符检查 / 空格折叠 / 超链接校验"之后），
//                即屏蔽词替换**不再影响**这些前置校验 —— 与旧核心的差异仅限"极端脏词 + 超链接"的组合，
//                登记为 [已知差异 ②]（见 features.txt 序位 4）。
//
// ⚠️ 刻意偏离 (b): 旧核心对 **LANG_ADDON** 消息也会替换（addon 载荷里含屏蔽词时会被改成 `***`）。
//    本实现**只处理非 addon 消息** —— 屏蔽词过滤的意图显然是"玩家可见聊天"，
//    而 addon 载荷是 `\t` 分隔的协议串，改写其中的文本属于无意义且有风险的副作用。
class ZhBaseChatFilter_PlayerScript : public PlayerScript
{
public:
    ZhBaseChatFilter_PlayerScript() : PlayerScript("ZhBaseChatFilter_PlayerScript", {
        PLAYERHOOK_ON_BEFORE_SEND_CHAT_MESSAGE
    }) { }

    void OnPlayerBeforeSendChatMessage(Player* /*player*/, uint32& /*type*/, uint32& lang, std::string& msg) override
    {
        if (lang == LANG_ADDON)
        {
            return;
        }

        sDataLoader->SanitizeChatMessage(msg);
    }
};

void AddSC_mod_zh_base_commands();

void Addmod_zh_baseScripts()
{
    new ZhBaseString_WorldScript();
    new ZhBaseSwitch_WorldScript();
    new ZhBaseDataLoader_WorldScript();
    new ZhBaseChatFilter_PlayerScript();
    AddSC_mod_zh_base_commands();
}
