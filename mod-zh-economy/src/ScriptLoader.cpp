#include "ZhEconomyScriptLoader.h"

#include "ScriptMgr.h"

// 各功能注册函数(在各自 .cpp 内实现, 与 mod-zh-base / mod-zh-framework / mod-zh-items /
// mod-zh-combat / mod-zh-chars / mod-zh-instance 的惯例一致)
//
// 红线: 此处只允许调用 features.txt 中状态为 active 的注册函数。
//       未落地的功能必须保持注释, 否则会产生未定义符号导致链接失败。
//
// 另注(易踩的坑): 脚本类若 override 了钩子, 又**显式列出**了 enabledHooks 集合, 就必须把
// 用到的钩子枚举列全 —— 显式列了却漏掉某个 = 那个钩子静默失效(无编译期报错, 运行时行为全无)。
// 反之, **完全不传**第二个参数是安全的(基类构造函数会把全部钩子打开)。
// 详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
//
// ⚠️ 文件形态说明(本域特有的坑): 旧核心 `Custom/<功能>/` 里有些功能**根本没有独立文件对**,
//    甚至整个目录只有 1 个 .cpp ⇒ 新模块同样保持单文件, **不为了"凑三件套"造空头文件**。
//    已核实:
//      * 48 SellReward —— 旧 `SellReward.{h,cpp}` 的 70 活行里 `Reward()` 与 `CanRefund()` 两支活着
//        (`Load()` 是死声明、`GetSellDes()` 是无调用点的死代码), 两支都实现在**同一份**
//        `SellReward/SellRewardHooks.cpp` 里(`CanRefund` 因买回侧无钩子而改成
//        `OnPlayerUpdate` 摘买回槽, 见该文件头 [已实现 1]) ⇒ 仍只落一个文件。
void AddSC_zh_economy_token();      // Token/Token.cpp (积分基础设施, 非序位: 全经济域共用)
// ⛔ 2026-09-24 **已删除**: `Token/TokenCommands.cpp`(即 `.token add|del|sub|set|query` 那 5 条命令)。
//    原因: 它要求运维填**角色名**再由 `characters.name`(`utf8mb4_bin`, 逐字节)反查账号, 而积分是
//    **账号级**数据 ⇒ 中文名/编码/大小写任一处不一致就恒报"找不到角色", 且**没有角色的账号根本改不了**。
//    改积分的入口统一为 `mod-zh-framework/src/Command/Command.cpp` 的 `._add token <数量>`
//    (对**选中目标**、靠正负号, 走 base 中立接缝 `sCF->UpdatePlayerToken`, 不做任何名字解析)。
//    ⚠️ 只删了"命令"; `Token/Token.{h,cpp}`(积分值的持有者 + 4 个注册口)与 `_积分_账号` /
//       `chatacters_token_monitor` 两张表**都保留** —— 全经济域的业务仍靠它们。
//    详见 features.txt 的"★ 2026-09-24 `.token` 删除留痕"。
//    历史: 曾声明并调用 `AddSC_zh_economy_token_commands()`(旧 `:28` 声明 / `:76` 调用)。
void AddSC_zh_economy_sellreward(); // SellReward/SellRewardHooks.cpp (序位 48)
void AddSC_zh_economy_recovery();   // Recovery/Recovery.cpp + RecoveryHooks.cpp (序位 49)
void AddSC_zh_economy_lottery();    // Lottery/Lottery.cpp + LotteryHooks.cpp (序位 50)
void AddSC_zh_economy_luckdraw();   // LuckDraw/LuckDraw.cpp + LuckDrawHooks.cpp (序位 51)
void AddSC_zh_economy_gift();       // Gift/Gift.cpp + GiftHooks.cpp (序位 52)
void AddSC_zh_economy_cdk();        // CDK/CDK.cpp + CDKHooks.cpp (序位 53)
void AddSC_zh_economy_mountvendor(); // MountVendor/MountVendor.cpp + MountVendorHooks.cpp (序位 54)
void AddSC_zh_economy_blackmarket(); // BlackMarket/BlackMarket.cpp + BlackMarketHooks.cpp (序位 57)

// ⚠️ 调用顺序说明:
//   本域只有**一个**布尔否决型钩子 —— 序位 48 的 `PLAYERHOOK_CAN_SELL_ITEM`
//   (`CALL_ENABLED_BOOLEAN_HOOKS`: 任一脚本返回 false 即否决, 派发点 `PlayerScript.cpp:517`;
//   该脚本**永远返回 true**, 只借这个时机发奖励)。其余全是事件型钩子 ⇒ 各序位之间无顺序依赖。
//   唯一有顺序含义的是**注册表写入顺序**:
//   `sMF->RegisterHandler` / `sGCAddon->RegisterHandler` / `sReq->RegisterTokenReader` 等
//   都是"键唯一"的表(后注册覆盖先注册), 因此**同一个键只允许一个序位注册**。
//   已核对的键分配(改本函数顺序前先读这里):
//     - MainFunc : MF_BUY_LOTTERY→Lottery(50) / MF_LUCKDRAW→LuckDraw(51) / MF_RECOVERY→Recovery(49)
//                  / MF_CDK→CDK(53)
//     - codeSender: 9980/9981/9982(豹子/大/小)→Lottery(50) / 6000→招募(37, 在 mod-zh-chars)
//                   / 9991→CDK(53)。取值来源: `Lottery.h` 的 `SENDER_LOTTERY_BASE` /
//                   `CDK.h` 的 `SENDER_CDK`(后者与旧核心逐字一致, 见该常量注释)。
//     - GCAddon  : GC_C_LUCKDRAW_V3 / GC_C_BUY_LUCKDRAW→LuckDraw(51)
//                  GC_C_RECOVERY→Recovery(49) / GC_C_BUY_BLACKMARKET→BlackMarket(57, 已迁)
//     - GCAddon 数据段名(RegisterDataSender): "TOKEN"→Token(基础设施) /
//                  "LUCKDRAW"→LuckDraw(51) / "BLACKMARKET"→BlackMarket(57)。
//                  framework 内置占 "REQ"/"REW";
//                  mod-zh-chars 占 "SPIRITPOWER"/"RUNE"/"TALISMAN_VALUE"。
//     - Req tokenReader / Reward tokenRewarder → **只有 Token(基础设施)注册**, 别处不许再注册
//     - 序位 52 Gift **不注册任何键** —— 旧核心 `Custom/Gift/` 只有 56 活行, 依赖面仅
//       Reward(framework) + CommonFunc(base) 两个直调, 没有 GCAddon / MainFunc / codeSender。
//       它的钩子是 PlayerScript::OnPlayerLogin / OnPlayerUpdate / OnPlayerLogout。
//     - 序位 53 CDK 只注册上面那两个 MainFunc 键, **没有** GCAddon / Req / Rew 依赖。
//     - ⚠️ 装载钩子(49–53 统一): **全部**都挂两个 —— `WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE`
//       管启动, `WORLDHOOK_ON_AFTER_CONFIG_LOAD` + `if (reload)` 守卫管手工 `.reload config`。
//       旧核心 `DataLoaderWorldScript` 就挂在后者上(它忽略 reload 参数、每次都跑 `LoadAll()`,
//       实际承担"启动装载 + 手工重载"两件事)。2026-09-20 跨批清账前, 49–52 **只挂了前者** ⇒
//       相对旧核心丢了重载能力, 现已补齐。
//       ⚠️ 不能"只挂 `OnAfterConfigLoad`": 启动时 `OnAfterConfigLoad(false)`(`World.cpp:297`)
//       **早于** `OnLoadCustomDatabaseTable`(`:376`), 且序位 50 的 `Load()` 要读 base 的 `Switch`
//       (也挂在 `:376`) ⇒ 会读到还没装载的开关(恒假 ⇒ 功能静默全死)。
//       理由详见 `CDKHooks.cpp` 的注 ① 与各 `*Hooks.cpp` 文件头的 (A)★。
void Addmod_zh_economyScripts()
{
    // 积分基础设施必须**最先**注册: 它给 framework 的 Req/Reward 提供 token 读写口,
    // 而 49/50/51 等序位的业务里都要用到积分。
    // (改积分的 GM 命令不在这里 —— 见文件上方 ⛔ 说明, 已改由 framework 的 `._add token` 承担。)
    AddSC_zh_economy_token();

    AddSC_zh_economy_sellreward();
    AddSC_zh_economy_recovery();
    AddSC_zh_economy_lottery();
    AddSC_zh_economy_luckdraw();
    AddSC_zh_economy_gift();
    AddSC_zh_economy_cdk();
    AddSC_zh_economy_mountvendor();
    AddSC_zh_economy_blackmarket();
}
