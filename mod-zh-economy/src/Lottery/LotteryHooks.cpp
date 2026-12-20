// ==================================================================================================
// mod-zh-economy / B6 · 序位 50 Lottery(彩票) —— 脚本层
//
// 业务层在 `Lottery.{h,cpp}`; 本文件只负责"旧核心侵入点 → 新核心钩子/注册表"的接线。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                            | 新落点                                | 级别
//   ------------------------------------------------------|---------------------------------------|-----
//   `DataLoader.cpp:224 sLottery->Load()`                  | WorldScript::                         | (A)
//                                                          |   OnLoadCustomDatabaseTable           |
//   `DataLoader.cpp:281 OnAfterConfigLoad`                 | WorldScript::                          | (A)★
//                                                          |   OnAfterConfigLoad(reload)           |
//   `Lottery.cpp:376 Lottery_WorldScript::OnStartup()`     | WorldScript::OnStartup                | (A)
//   `Lottery.cpp:381 Lottery_WorldScript::OnUpdate(diff)`  | WorldScript::OnUpdate                 | (A)
//   `MainFunc.cpp:505 sLottery->AddLotteryGossip(pl,obj)`  | sMF->RegisterHandler(                 | (A)
//                                                          |     MF_BUY_LOTTERY, ...)              |
//   `MainFunc.cpp:645/686/725 输入框分支`                   | sMF->RegisterCodeSender(              | (B)★
//                                                          |     LotterySender(type), ...)         |
//
//   (A) = 语义完全等价。
//   (A)★ = 同上, 但**只挂 `reload == true` 分支**。旧核心 `DataLoaderWorldScript` 挂在
//          `OnAfterConfigLoad`(启动 + 手工 `.reload config` 都跑), 而 `OnLoadCustomDatabaseTable`
//          只在启动跑一次 ⇒ 只挂后者会丢掉手工重载能力。
//          ⚠️ 本序位**可以**补这个分支, 但**不能**把 `Load()` 整体搬到 `OnAfterConfigLoad`:
//          `Load()` 要读 `__通用配置` 的 `ST_LOTTERY` 开关(`sSwitch->GetOnOff`), 而 `Switch::Load`
//          也在 `OnLoadCustomDatabaseTable` 里 —— 挂早了会读到"还没装载的开关"(恒假 ⇒ 开奖静默全死)。
//          手工 `.reload config` 时 Switch 早已装载完毕, 故 `if (reload)` 分支是安全的。
//   ⚠️ 本序位**不需要加锁**: `Lottery` 的全部入口(装载 / `OnStartup` / `OnUpdate` 开奖 / 买彩输入框 /
//      `MF_BUY_LOTTERY` 菜单)都在**世界更新线程** —— `World::Update` 里依次跑 `UpdateSessions`(:1205)、
//      `ProcessCliCommands`(:1327)、`OnWorldUpdate`(:1332) ⇒ 天然互斥。
//   ⚠️ 重载**不动** `m_infoVec`(在途压注, 由 `LoadLotterData()` 在 `OnStartup` 装载一次) —— 手工重载
//      只重读 `__彩票` 的开奖配置, 不会冲掉玩家已下的注。这一点与旧核心一致。
//   (B) = 分发机制等价, 但**sender 取值有意改动**(旧核心复用 `LotteryType` 的 0/1/2; 新架构下
//         sender 是 `RegisterCodeSender` 的全局注册表键, 0/1/2 与 framework 的主菜单条目编码
//         冲突) ⇒ 改用 `SENDER_LOTTERY_BASE`(9980-9982), 见 `Lottery.h` 的常量说明。
//         玩家侧不可感知: sender 由客户端原样回传, 不进任何显示。
//
// ⚠️ 旧核心 `MainFunc::OnGossipSelectCode` 是"CDK → 招募 → 彩票"三段 `if (X(...)) return;`
//    直调, 且用**返回值**决定是否已接管。新架构改成"按 sender 查注册表", 三条 sender 互不相同
//    (9991 / 6000 / 9980-9982) ⇒ 分发结果与旧核心逐字等价; `PlayerBuyLottery` 的 `bool` 返回值
//    因此**不再参与分发**(保留仅为与旧签名一致)。
//
// 注册表键分配(改本文件前先读 `ScriptLoader.cpp` 头部的"注册表键分配"表)
// --------------------------------------------------------------------------------------------------
//   * MainFunc : `MF_BUY_LOTTERY`  —— 全项目**只允许本序位**注册(键唯一, 后注册覆盖先注册)。
//   * MainFunc : codeSender 9980/9981/9982(豹子/大/小) —— 同上。
//   * 本序位**不**注册 Req/Rew 的 token 口 —— 那是积分基础设施(非序位)的职责。
//
// ⚠️ 可重放性(见 §4.2 的"gossip/addon 包默认可重放"红线) —— 本功能是**赌博型**, 必须逐个入口看:
//   * 输入框(code)分支: 每提交一次就**真扣一次积分**、`character_lottery` 多一行 ⇒ 重放 =
//     多扣积分换多注。这是**设计如此**(玩家自愿下注), 不是漏洞 —— 旧核心同样如此, 且
//     `PlayerCanBuy` 的总量上限就是为此设的。⇒ 无需一次性令牌。
//   * `AddLotteryGossip`(打开面板): 只发菜单, 无副作用 ⇒ 无需令牌。
//   * 开奖(`OnUpdate` → `LotteryEnd`): 服务端自驱, 玩家无法触发。
// ==================================================================================================

#include <cstdlib>
#include <initializer_list>

#include "Common.h"
#include "CommonFunc.h"
#include "Log.h"
#include "Lottery.h"
#include "MainFunc.h"
#include "Object.h"
#include "Player.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `class Lottery_WorldScript`(`Lottery.cpp:368-399`)。
//
// ⚠️ `enabledHooks` 显式列出 ⇒ 必须把用到的三个钩子**列全**(漏一个 = 那个钩子静默失效)。
class ZhEconomyLottery_WorldScript : public WorldScript
{
public:
    ZhEconomyLottery_WorldScript() : WorldScript("ZhEconomyLottery_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD,
        WORLDHOOK_ON_STARTUP,
        WORLDHOOK_ON_UPDATE
    }) { }

    // 旧 `DataLoader.cpp:224 sLottery->Load()` —— 世界库 `__彩票` 开奖配置。
    // ⚠️ **启动**必须挂在 `OnLoadCustomDatabaseTable`(不能挂 `OnAfterConfigLoad`): 它内部要读
    //    `__通用配置` 的 `ST_LOTTERY` 开关(`sSwitch->GetOnOff`), 而 Switch 也是在
    //    `OnLoadCustomDatabaseTable` 装载的 ⇒ 两个 WorldScript 的注册顺序决定先后。base 模块先于
    //    economy 加载, 因此 `Switch::Load` 先跑(见 `ScriptLoader.cpp` 的调用顺序说明)。
    void OnLoadCustomDatabaseTable() override
    {
        sLottery->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ 本分支**只**在 `reload == true` 时跑。理由见上一条: 启动时走这里会读到"还没装载的 Switch"
    //    (恒假 ⇒ 开奖静默全死)。手工重载时 Switch 早已装载完毕 ⇒ 安全, 且这正是旧核心的行为。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sLottery->Load();
    }

    // 旧 `Lottery_WorldScript::OnStartup()` —— 角色库 `character_lottery` 在途压注。
    void OnStartup() override
    {
        sLottery->LoadLotterData();
    }

    // 旧 `Lottery_WorldScript::OnUpdate(uint32 diff)`。
    void OnUpdate(uint32 diff) override
    {
        if (!sLottery->IsConfigLoaded())
            return;

        uint32 const intervalMinutes = sLottery->GetIntervalMinutes();

        // ★ 已修复的旧核心缺陷 (d): **间隔为 0 时每个 tick 都开一次奖**。
        //   旧写法 `intervalMs = 0` ⇒ `Timer > intervalMs` 在第一轮就成立, 而 `Timer` 每轮被清 0
        //   ⇒ 世界更新线程上无限开奖 + 全服刷屏 + 反复 `TRUNCATE character_lottery`。
        //   `开奖间隔` 的语义是"分钟"(列注释已写明), 0 是无效配置 ⇒ 直接停摆比疯狂开奖安全。
        //   影响面: 仅在"运营把间隔配成 0"时不同 —— 那是错误状态。回退: 去掉本守卫。
        if (intervalMinutes == 0)
            return;

        uint32 const intervalMs = intervalMinutes * MINUTE * IN_MILLISECONDS;

        _timer += diff;

        // 顺序与旧核心逐字一致(注意是 `if / else if`, 不是两个独立 `if`)。
        if (_timer > intervalMs - 10 * IN_MILLISECONDS && !_remind)
        {
            _remind = true;
            sCF->BroadcastScreenMessage("10秒钟后开奖...");
        }
        else if (_timer > intervalMs)
        {
            _timer  = 0;
            _remind = false;
            sLottery->LotteryEnd();
        }
    }

private:
    // 旧核心这两个是**公开成员**(脚本类实例只在 ScriptMgr 里, 外部拿不到) ⇒ 收成私有。
    uint32 _timer{ 0 };
    bool   _remind{ false };
};
} // namespace

// 旧 `MainFunc.cpp:505`(case MF_BUY_LOTTERY) 与 `:645/:686/:725`(三个载体的输入框分支)。
void AddSC_zh_economy_lottery()
{
    new ZhEconomyLottery_WorldScript();

    // (A) 打开彩票面板: 旧 `case MF_BUY_LOTTERY: sLottery->AddLotteryGossip(pl, obj); break;`
    //     —— 旧核心**没有** CloseMenu, 菜单要保持打开供玩家点三个输入框条目。
    sMF->RegisterHandler(MF_BUY_LOTTERY, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sLottery->AddLotteryGossip(pl, obj);
    }, "彩票");

    // (B)★ 输入框回执: 玩家在"压豹子/压大/压小"里填了数量并确认。
    //     旧核心靠 `LotteryType(sender)` 反推类型; 新架构 sender 换成专用键 ⇒ 用 `LotteryTypeFromSender`。
    auto const codeHandler = [](Player* pl, Object* /*obj*/, uint32 sender, uint32 /*action*/, char const* code)
    {
        // `atoi` 的负值会被 `uint32` 强转成天文数字, 随后被"积分不足"分支拦下 ⇒ 与旧核心同效。
        sLottery->PlayerBuyLottery(pl, LotteryTypeFromSender(sender), uint32(atoi(code)));
    };

    for (LotteryType type : { LOTTERY_TYPE_AAA, LOTTERY_TYPE_MAX, LOTTERY_TYPE_MIN })
        sMF->RegisterCodeSender(LotterySender(type), codeHandler, "彩票");
}
