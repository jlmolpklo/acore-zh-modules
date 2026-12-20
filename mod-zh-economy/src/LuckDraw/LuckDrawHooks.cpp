// ==================================================================================================
// mod-zh-economy / B6 · 序位 51 LuckDraw(幸运抽奖) —— 脚本层
//
// 业务层在 `LuckDraw.{h,cpp}`; 本文件只负责"旧核心侵入点 → 新核心钩子/注册表"的接线。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                              | 新落点                              | 级别
//   --------------------------------------------------------|-------------------------------------|-----
//   `DataLoader.cpp:253 sLuckDraw->Load()`                  | WorldScript::                       | (A)
//                                                           |   OnLoadCustomDatabaseTable         |
//   `DataLoader.cpp:281 OnAfterConfigLoad`                  | WorldScript::                       | (A)★
//                                                           |   OnAfterConfigLoad(reload)         |
//   `Player.cpp:2347-2376 抽奖心跳`                          | PlayerScript::OnPlayerUpdate        | (A)
//   `Player.cpp:2378-2398 十连 UI 动画心跳`                   | (同上, 同一个 OnPlayerUpdate)        | (A)
//   `GCAddon.cpp:64-114  GC_C_LUCKDRAW_V3`                  | sGCAddon->RegisterHandler           | (A)
//   `GCAddon.cpp:183-211 GC_C_BUY_LUCKDRAW`                 | sGCAddon->RegisterHandler           | (B)★
//   `GCAddon.cpp:699-716 SendDBData 里 sLuckDraw->SendData`  | sGCAddon->RegisterDataSender        | (A)
//   `MainFunc.cpp:544-547 case MF_LUCKDRAW`                 | sMF->RegisterHandler(MF_LUCKDRAW)   | (A)
//
//   (A) = 语义完全等价。
//   (A)★ = 同上, 但**只挂 `reload == true` 分支**(启动时 `OnAfterConfigLoad(false)`(World.cpp:297)
//          早于 `OnLoadCustomDatabaseTable`(:376), 不加守卫会白跑一次)。旧核心 `DataLoaderWorldScript`
//          挂 `OnAfterConfigLoad` ⇒ 手工 `.reload config` 会重读 `__抽奖`; 本序位此前丢了这条路径。
//   ✅ 本序位**已有锁**(`m_mutex`), 且 `Load()` 自己也加锁 ⇒ 补重载路径**不引入**新的竞态。
//      (对比 49/50: 它们全在世界线程, 不需要锁; 51 的 `OnPlayerUpdate` 在**地图线程**, 必须锁。)
//   ✅ `Load()` **不读** `Switch`: `sSwitch->GetFlagByIndex(ST_LUCKDRAW, ...)` 全部出现在运行时路径
//      (`:221/:329/:376/:441`), 不在装载里 ⇒ 与序位 50 不同, 这里**没有**钩子顺序约束。
//   (B) = 分发机制等价, 但**有意补了一条守卫**, 见下。
//
//   ★ `GC_C_BUY_LUCKDRAW` 的差异: 旧核心**缺**"已有动画在跑"的守卫, 而它的姊妹入口
//     `GC_C_LUCKDRAW_V3` **有**(`if (player->LuckDrawTotalCount == 0)`)。后果是动画进行中
//     重发本包会**再扣一次费**并把奖励计数归零(玩家付两份钱拿不到两份物品)。
//     已在 `LuckDraw::StartUiDraw` 补守卫, 详见 `features.txt` 的"★ 已修复的旧核心缺陷 (a)"。
//
// --------------------------------------------------------------------------------------------------
// 旧核心还给 Player 挂了 8 个字段(Player.h:1321-1328) + 构造函数置 0(Player.cpp:752-760),
// 迁移后是本模块自管的 `unordered_map<ObjectGuid, LuckDrawState>` ⇒ 需要**新增**一个
// `OnPlayerLogout` 清理钩子(旧核心不需要: 字段是 Player 的成员, 随对象销毁)。
// 不清会随在线人数无限增长。见 `LuckDraw::ClearPlayer`。
//
// --------------------------------------------------------------------------------------------------
// 可重放性逐个入口审(addon 包默认"可重放", 见 MIGRATION_PROGRESS.md §5.6)
// --------------------------------------------------------------------------------------------------
//   入口                                 | 重放会怎样?                                        | 处置
//   -------------------------------------|---------------------------------------------------|---------
//   `GC_C_LUCKDRAW_V3`(单抽/十连)         | 旧核心自带 `if (LuckDrawTotalCount == 0)` 守卫 ⇒    | 保留原守卫
//                                        | 进行中重放**不扣费**(直接 return)                   |
//   `GC_C_BUY_LUCKDRAW`(UI 动画)          | 旧核心**无**守卫 ⇒ 重放会重复扣费 + 状态错乱        | 补守卫 (B)★
//   `GC_C_RELOAD` -> SendData            | 纯下发, 无副作用                                    | 无需处理
//   `MF_LUCKDRAW`(菜单点击)               | 纯下发面板, 无副作用                                | 无需处理
//
//   ⚠️ 这里**不需要**一次性令牌: 两个入口都不"先做有副作用的动作再等确认",
//      重复执行要么被守卫挡下、要么就是"再买一次"(真扣费换真抽奖, 设计如此)。
//
// --------------------------------------------------------------------------------------------------
// 注册表键分配(改本文件前先读 `ScriptLoader.cpp` 头部的"注册表键分配"表)
// --------------------------------------------------------------------------------------------------
//   MainFunc   : MF_LUCKDRAW            (framework 的 MFTypes 里**已预留**, MainFunc.cpp:195
//                                        也已有 "抽奖" -> MF_LUCKDRAW 的名字映射)
//   GCAddon    : "GC_C_LUCKDRAW_V3" / "GC_C_BUY_LUCKDRAW" / 数据段名 "LUCKDRAW"
//                (framework 内置用 "REQ"/"REW"; economy 已占 "TOKEN"; chars 占
//                 "SPIRITPOWER"/"RUNE"/"TALISMAN_VALUE")
//   ⚠️ 三个键都是**全局唯一**的注册表键, 后注册覆盖先注册 ⇒ 别处不许再注册同名键。
//
// --------------------------------------------------------------------------------------------------
// enabledHooks 说明(红线, 见 ScriptLoader.cpp 头部)
// --------------------------------------------------------------------------------------------------
//   下面两个脚本类都**显式列出**了用到的钩子 ⇒ 必须列全, 漏一个 = 该钩子静默失效(无编译期报错)。
// ==================================================================================================

#include <cstdlib>
#include <string>

#include "GCAddon.h"
#include "LuckDraw.h"
#include "MainFunc.h"
#include "Object.h"
#include "Player.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `DataLoader.cpp:253 sLuckDraw->Load()`(在 `LoadAll()` 里, 位于 `sRecovery->Load()` 之后)。
//
// ⚠️ **启动**必须挂 `OnLoadCustomDatabaseTable` 而不是更早的 `OnAfterConfigLoad`: 本函数读世界库
//    `__抽奖`。`OnLoadCustomDatabaseTable` 的时机见 MIGRATION_PROGRESS.md 的"前置钩子时机表"
//    (World.cpp:376, 晚于 `OnAfterConfigLoad`:297、早于 `LoadItemTemplates`:525)。
//    与序位 49 Recovery / 50 Lottery 同款。
// ⚠️ 手工 `.reload config` 由下面 `OnAfterConfigLoad(reload)` 的 `if (reload)` 分支接管 —— 本函数
//    **不读** `Switch`(见文件头 (A)★), 所以这个分支没有钩子顺序约束。
class ZhEconomyLuckDraw_WorldScript : public WorldScript
{
public:
    ZhEconomyLuckDraw_WorldScript() : WorldScript("ZhEconomyLuckDraw_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sLuckDraw->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会把整表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sLuckDraw->Load();
    }
};

// 旧 `Player.cpp:2347-2398` 的两段心跳 —— 在旧核心里它们写在 `Player::Update()` 里,
// 新核心用 `PlayerScript::OnPlayerUpdate` 接管(**地图线程**, 见 LuckDraw.h 的"锁的选型")。
//
// `OnPlayerLogout` 是本模块**新增**的(旧核心的 8 个字段随 Player 对象销毁, 不需要清理)。
class ZhEconomyLuckDraw_PlayerScript : public PlayerScript
{
public:
    ZhEconomyLuckDraw_PlayerScript() : PlayerScript("ZhEconomyLuckDraw_PlayerScript", {
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerUpdate(Player* player, uint32 p_time) override
    {
        sLuckDraw->OnPlayerUpdate(player, p_time);
    }

    void OnPlayerLogout(Player* player) override
    {
        sLuckDraw->ClearPlayer(player->GetGUID());
    }
};

// 旧 `GCAddon.cpp:64-114` 的 `GC_C_LUCKDRAW_V3` 分支。
// 协议: `GC_C_LUCKDRAW_V3 <action>`, action ∈ {1, 10}。
void RegisterLuckDrawToGCAddon()
{
    sGCAddon->RegisterHandler("GC_C_LUCKDRAW_V3", [](Player* player, std::string const& msg) -> bool
    {
        // 旧核心 `GCAddon.cpp:66` 用 `atoi(SplitStr(msg, 1).c_str())` 取第 2 个词。
        // 客户端可控 ⇒ 段数不足时 `SplitStr` 返回空串, `atoi("") = 0`, 会被
        // `LuckDraw::StartDraw` 的 `action != 1 && action != 10` 守卫挡下 ⇒ 无需额外加固。
        uint32 const action = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));

        sLuckDraw->StartDraw(player, action);
        return true;
    }, "幸运抽奖");

    // 旧 `GCAddon.cpp:183-211` 的 `GC_C_BUY_LUCKDRAW` 分支。
    // 协议: `GC_C_BUY_LUCKDRAW <count>`, count ∈ {1, 10}。
    sGCAddon->RegisterHandler("GC_C_BUY_LUCKDRAW", [](Player* player, std::string const& msg) -> bool
    {
        uint32 const count = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));

        sLuckDraw->StartUiDraw(player, count);
        return true;
    }, "幸运抽奖");

    // 旧 `GCAddon.cpp:716 sLuckDraw->SendData(player)`(在 `SendDBData()` 里)。
    // 新框架把"登录补发"与"客户端 GC_C_RELOAD 请求全量"统一成 `SendAllData()` 依次调各数据段
    // ⇒ 与 chars 的 "RUNE" / "TALISMAN_VALUE"、economy 的 "TOKEN" 同款, 注册成一个数据段。
    sGCAddon->RegisterDataSender("LUCKDRAW", [](Player* player)
    {
        sLuckDraw->SendData(player);
    });
}

// 旧 `MainFunc.cpp:544-547` 的 `case MF_LUCKDRAW:` 分支, 逐字等价(含 `CloseMenu`)。
// 菜单名 "抽奖" -> MF_LUCKDRAW 的映射在 framework 的 `MainFunc.cpp:195` 已就位。
void RegisterLuckDrawToMainFunc()
{
    sMF->RegisterHandler(MF_LUCKDRAW, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 /*action*/)
    {
        sLuckDraw->OpenPanel(pl);
        sMF->CloseMenu(pl);
    }, "幸运抽奖");
}
} // namespace

void AddSC_zh_economy_luckdraw()
{
    new ZhEconomyLuckDraw_WorldScript();
    new ZhEconomyLuckDraw_PlayerScript();

    RegisterLuckDrawToGCAddon();
    RegisterLuckDrawToMainFunc();
}
