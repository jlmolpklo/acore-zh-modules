// ==================================================================================================
// mod-zh-economy / B6 · 序位 49 Recovery(物品回收) —— 脚本层
//
// 业务层在 `Recovery.{h,cpp}`; 本文件只负责"旧核心侵入点 → 新核心钩子/注册表"的接线。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新落点                              | 级别
//   ----------------------------------------------------|-------------------------------------|-----
//   `DataLoader.cpp:254 sRecovery->Load()`              | WorldScript::                      | (A)
//                                                        |   OnLoadCustomDatabaseTable         |
//   `DataLoader.cpp:281 OnAfterConfigLoad`              | WorldScript::                       | (A)★
//                                                        |   OnAfterConfigLoad(reload)         |
//   `GCAddon.cpp:121 sRecovery->SendCategoryMsg(p, id)` | sGCAddon->RegisterHandler(          | (A)
//   `GCAddon.cpp:123 sRecovery->Action(p, id)`          |     "GC_C_RECOVERY", ...)            |
//   `MainFunc.cpp:553 sRecovery->OpenPanel(pl)`         | sMF->RegisterHandler(               | (A)
//                                                        |     MF_RECOVERY, ...)                |
//   `MainFunc.cpp:554 CloseMenu(pl)`                    | sMF->CloseMenu(pl)                   | (A)
//   `ItemMod.cpp:2427` 遍历本模块 `RecoveryMap` 填       | sCF->RegisterRecoveryRewIdProvider(  | (A)★2
//     UI 汇总表的 `recoveryRewId` 列(跨域)               |     ...) —— 物品域运行时现查          |
//
//   (A) = 语义完全等价。
//   (A)★ = 同上, 但**只挂 `reload == true` 分支**。旧核心 `DataLoaderWorldScript` 挂在
//          `OnAfterConfigLoad` 上(启动 + 手工 `.reload config` 都跑), 而 `OnLoadCustomDatabaseTable`
//          只在启动跑一次 ⇒ 只挂后者会丢掉手工重载能力。两处都挂 + `if (reload)` 守卫 = 与旧核心
//          等价(启动时 `OnAfterConfigLoad(false)`(World.cpp:297) **早于** `OnLoadCustomDatabaseTable`
//          (:376), 不加守卫会白跑一次)。
//   (A)★2 = 形态**刻意偏离**旧核心(旧核心是物品域装载期直接遍历本模块的全局 `RecoveryMap`)。
//          新架构禁止"领域→领域"include ⇒ 改走 base 中立接缝, 且**由装载期改为运行时现查**。
//          两条理由(顺序依赖 / 重载正确性)与逐条证据见 `Recovery.h` 的 [跨批发现] (1)。
//          ⚠️ 顺带修掉旧核心那行的缺陷(`recoveryRewId = iter->first` 自引用 ⇒ 应为
//             `iter->second.rewid`) —— 见 [跨批发现] (2)。
//   ⚠️ 本序位**不需要加锁**: `Recovery` 的全部入口(装载 / `GC_C_RECOVERY` 包 / `MF_RECOVERY` 菜单)
//      都落在**世界更新线程** —— `World::Update` 里依次跑 `UpdateSessions`(:1205, 会话包分发)、
//      `ProcessCliCommands`(:1327, 控制台/SOAP 命令)、`OnWorldUpdate`(:1332) ⇒ 天然互斥。
//      (对比序位 51/52: 它们的 `OnPlayerUpdate` 在**地图线程**, 故必须加锁。)
//
// 注册表键分配(改本文件前先读 `ScriptLoader.cpp` 头部的"注册表键分配"表)
// --------------------------------------------------------------------------------------------------
//   * MainFunc : `MF_RECOVERY`  —— 全项目**只允许本序位**注册(键唯一, 后注册覆盖先注册)。
//   * GCAddon  : `GC_C_RECOVERY` —— 同上。上下行协议名 `GC_S_RECOVERY` 由业务层直接
//                `SendPacketTo` 下发(旧核心同样是 `SendPacketTo`, 不走数据段注册表)。
//   * 本序位**不**注册 Req/Rew 的 token 口 —— 那是积分基础设施(非序位)的职责。
//
// ⚠️ `GC_C_RECOVERY` 是**客户端可控**的 addon 包, 且**可重放**(见 §4.2 的"gossip/addon 包默认
//    可重放"红线)。本功能的可重放性是**安全的**: `Action()` 的作用对象是"背包里当前确实存在的
//    该分组物品", 第一次执行会把它们全部销毁 ⇒ 重放时找不到任何物品, 积分 +0、奖励不发放,
//    只多发一条 "回收物品获得[积分] X 0" 的提示。**不会重复发奖**(幂等由"物品已消失"保证)。
//    —— 这是与 34/35(魂玉)/ 37(招募)那些"必须加一次性令牌"的包的**关键区别**: 那些包的副作用
//    作用在"玩家身上的状态", 而这里的副作用作用在"被消费掉的物品"上。
// ==================================================================================================

#include <cstdlib>
#include <string>

#include "CommonFunc.h"
#include "GCAddon.h"
#include "Log.h"
#include "MainFunc.h"
#include "Player.h"
#include "Recovery.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `DataLoader.cpp:254 sRecovery->Load()`(在 `LoadAll()` 里, 位于 `sLuckDraw->Load()` 之后)。
class ZhEconomyRecovery_WorldScript : public WorldScript
{
public:
    ZhEconomyRecovery_WorldScript() : WorldScript("ZhEconomyRecovery_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sRecovery->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会把两张表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sRecovery->Load();
    }
};

// 旧 `GCAddon.cpp:115-125` 的 `GC_C_RECOVERY` 分支, 逐字等价。
void RegisterRecoveryToGCAddon()
{
    sGCAddon->RegisterHandler("GC_C_RECOVERY", [](Player* player, std::string const& msg) -> bool
    {
        uint32 const action = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));
        uint32 const id     = uint32(atoi(sGCAddon->SplitStr(msg, 2).c_str()));

        if (action == 0)
            sRecovery->SendCategoryMsg(player, id);
        else if (action == 1)
            sRecovery->Action(player, id);

        return true;
    }, "物品回收");
}

// 旧 `MainFunc.cpp:552-555` 的 `case MF_RECOVERY:` 分支, 逐字等价。
void RegisterRecoveryToMainFunc()
{
    sMF->RegisterHandler(MF_RECOVERY, [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 /*action*/)
    {
        sRecovery->OpenPanel(pl);
        sMF->CloseMenu(pl);
    }, "物品回收");
}

// base 中立接缝: 把"某物品的找回奖励模板 ID"暴露给物品域(说明见 `CommonFunc.h` 上方 (9))。
// 旧核心是物品域**直接遍历**本模块的全局 `RecoveryMap`(旧 `ItemMod.cpp:2427-2452`); 迁移后禁止
// "领域→领域"include ⇒ 由本模块注册实现, 物品域在客户端上行 `GC_C_ITEMENTRY` 时现查。
// ⚠️ 提供器只做**一次哈希查找**(`Recovery::GetRewardId`), 不回调、不发包、不写库 ⇒ 满足接缝约束。
// ⚠️ 不需要加锁: 调用方(物品域的 GCAddon 上行分发)与唯一写方(`Load()`)同在**世界更新线程**。
void RegisterRecoveryToCommonFunc()
{
    sCF->RegisterRecoveryRewIdProvider([](uint32 entry, uint32& rewid) -> bool
    {
        return sRecovery->GetRewardId(entry, rewid);
    });
}
} // namespace

void AddSC_zh_economy_recovery()
{
    new ZhEconomyRecovery_WorldScript();

    RegisterRecoveryToGCAddon();
    RegisterRecoveryToMainFunc();
    RegisterRecoveryToCommonFunc();
}
