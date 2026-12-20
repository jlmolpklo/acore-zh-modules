#include "Talisman.h"

#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 36 Talisman —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新核心落点                            | 级别
//   ----------------------------------------------------|---------------------------------------|------
//   DataLoader.cpp:247  sTalisman->Load()               | WorldScript::OnBeforeWorldInitialized | (A)★
//   (同一 Load 的手工重载路径 .reload config / .rl all)  | WorldScript::OnAfterConfigLoad(reload)| (A)
//   Talisman.cpp:...    OnLogin(player)                 | PlayerScript::OnPlayerLogin           | (A)
//   Talisman.cpp:...    OnLogout(player)                | PlayerScript::OnPlayerLogout          | (A)
//   GCAddon.cpp:256-268 GC_C_TALISMAN                   | sTalisman->RegisterToGCAddon()        | (A)
//   GCAddon.cpp:693     SendAllData 下发法宝值           | sTalisman->RegisterToGCAddon()        | (A)
//   MainFunc.cpp:549    case MF_TALISMAN                | sTalisman->RegisterToMainFunc()       | (A)
//   UnitMod/CreatureMod.cpp:181-208  击杀奖励            | sTalisman->RegisterToReward()         | (B)★
//
//   (A) = 语义等价, 仅落点从"核心硬编码"改为"钩子/注册表"。
//   (B) = 跨模块, 必须走 framework 注册表(见 .h 的"依赖倒挂"一节)。
//   ★   = 含刻意偏离, 逐条见 .h 的"(a)/(b)/(c)/(d)" 与 features.txt 的三段式留痕。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意偏离 (a): Load() 的时机
// --------------------------------------------------------------------------------------------------
//   旧核心把 `sTalisman->Load()` 放在 DataLoader 的 `OnAfterConfigLoad`(DataLoader.cpp:247,
//   由 DataLoaderWorldScript 驱动)。而 `OnAfterConfigLoad` 在
//      新核心 World.cpp:297   <   LoadItemTemplates()  World.cpp:525
//      旧核心 World.cpp:1410  <   LoadItemTemplates()  World.cpp:1613
//   —— 两个核心的先后顺序**完全一致**: 配置加载早于物品模板加载。
//   而 `Load()` 里有一句 `if (sObjectMgr->GetItemTemplate(entry))` 过滤(旧核心逐字如此),
//   于是 `OnAfterConfigLoad` 时刻该调用**恒返回 nullptr** ⇒ `TalismanMap` 恒为空
//   ⇒ **每次开服后整个法宝功能都是死的**(不崩服, 静默失效), 只有运维手工执行
//   `.reload config` 或 `.rl all`(那时物品模板已加载)之后才恢复正常。
//
//   本模块的落点:
//     1) 主路径改挂 `WORLDHOOK_ON_BEFORE_WORLD_INITIALIZED`(World.cpp:1018)——
//        晚于 LoadItemTemplates(:525)、早于网络监听启动, 是"加载静态内容"的正确时机;
//     2) **保留** `OnAfterConfigLoad(reload == true)` 分支 —— 这条路径就是旧核心
//        唯一能生效的那条(手工 `.reload config`), 不能丢, 否则运维的重载手段消失。
//   注: `reload == false` 是开服首次配置加载, 此时物品模板尚未加载, 调用无意义且必然空载,
//       故与旧核心"首次也是空载"的等价行为合并为: 首次不调, 交给主路径。行为上**更强**
//       (旧核心首次是空载 + 主路径不存在 ⇒ 首开必坏; 现在是首开即正确)。
// ==================================================================================================

class ZhCharsTalisman_WorldScript : public WorldScript
{
public:
    ZhCharsTalisman_WorldScript() : WorldScript("ZhCharsTalisman_WorldScript", {
        WORLDHOOK_ON_BEFORE_WORLD_INITIALIZED,  // 刻意偏离 (a): 主路径, 晚于 LoadItemTemplates
        WORLDHOOK_ON_AFTER_CONFIG_LOAD          // 刻意偏离 (a): 保留旧核心的手工重载路径
    }) { }

    // 对应旧 DataLoader.cpp:247(经 DataLoaderWorldScript::OnAfterConfigLoad 驱动)。
    // 旧核心在此刻取不到 ItemTemplate ⇒ 这里换成物品模板已就绪的钩子。
    void OnBeforeWorldInitialized() override
    {
        sTalisman->Load();
    }

    // 对应旧核心唯一**能生效**的那条路径: 运维手工 `.reload config` / `.rl all`。
    // 开服首次(reload == false)不重复加载 —— 主路径已经做过了(见文件头 (a))。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sTalisman->Load();
    }
};

class ZhCharsTalisman_PlayerScript : public PlayerScript
{
public:
    // 只挂登录 / 登出。
    // ⚠️ 刻意**不注册** `PLAYERHOOK_ON_CREATURE_KILL`:
    //    旧 `TalismanPlayerScript::OnCreatureKill` 的函数体**整段被注释**(死代码),
    //    真正的击杀奖励逻辑在 `UnitMod/CreatureMod.cpp:181-208`(属 mod-zh-combat),
    //    该钩子由 CreatureMod 注册并经 `sRew->AddKillTalismanValue(...)` 回调进来。
    //    若在此处也注册, 会与 CreatureMod 的 OnPlayerCreatureKill 同时被调用 —— 语义重复。
    //    (详见 .h 的"死代码"一节。)
    ZhCharsTalisman_PlayerScript() : PlayerScript("ZhCharsTalisman_PlayerScript", {
        PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT
    }) { }

    // 旧核心: Player 对象自带 TalismanMap / TalismanValue 字段, 登录时从
    // `character_talisman` + `characters.TalismanValue` 填充(旧 Talisman.cpp 的 OnLogin)。
    // 新核心 Player 无这两个字段 ⇒ 由本模块的 `_equipped` / `_values` 承载, 在此处填充。
    void OnPlayerLogin(Player* player) override
    {
        sTalisman->OnLogin(player);
    }

    // 旧核心: 登出时把 TalismanValue 写回 characters 表(槽位变更时已即时落库)。
    // 新核心改为写入模块自管表 `_法宝_本命值`, 并在落库后 erase 本条内存记录
    // (避免 ObjectGuid 复用导致的脏读)。
    void OnPlayerLogout(Player* player) override
    {
        sTalisman->OnLogout(player);
    }
};

void AddSC_zh_chars_talisman()
{
    new ZhCharsTalisman_WorldScript();
    new ZhCharsTalisman_PlayerScript();

    // 旧 GCAddon.cpp 里硬编码的两处(上行 handler + 数据段下发), 改为向 framework 注册。
    // (GCAddon 的同名数据段是"后注册覆盖先注册", 本序位只注册自己的 TALISMAN_VALUE。)
    sTalisman->RegisterToGCAddon();

    // 旧 MainFunc.cpp:549 的 `case MF_TALISMAN`, 改为向 framework 的 MainFunc 注册表注册。
    sTalisman->RegisterToMainFunc();

    // 旧 UnitMod/CreatureMod.cpp:181-208 的"领域直调领域", 改为向 framework 的 Reward 注册表
    // 注册一个回调, 由 CreatureMod 侧调用 `sRew->AddKillTalismanValue(...)` 转发进来。
    sTalisman->RegisterToReward();
}
