#include "FixedTimeBG.h"

#include "ScriptMgr.h"

// ==================================================================================================
// 序位 47b-1 FixedTimeBG(定时战场) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                          | 级别
//   --------------------------------------------------|-------------------------------------|------
//   DataLoader.cpp  sFTB->Load()                      | WorldScript::                       | (A)
//                                                      |  OnLoadCustomDatabaseTable          |
//   Battleground.cpp:281  sFTB->AddRandomBuff(this,   | AllBattlegroundScript::             | (C)
//     diff)(Battleground::Update 的 STATUS_IN_        |  OnBattlegroundUpdate               |
//     PROGRESS 分支, 紧跟竞技场计时判断之后)            |   + 模块自管随机光环计时器           |
//   Battleground.cpp:1032-1040  胜方玩家达标发奖      | AllBattlegroundScript::             | (A)
//   Battleground.cpp:1049-1057  败方玩家达标发奖      |  OnBattlegroundEndReward            |
//   Player.cpp:23756  Player::LeaveBattleground 开头  | AllBattlegroundScript::             | (B)
//     sFTB->RemoveRandomBuff(bg, this)                |  OnBattlegroundRemovePlayerAtLeave  |
//
//   (A) = 语义完全等价(钩子的参数/时机与旧调用点一一对应);
//   (B) = 语义**覆盖更广**(见下 ★ 2), 实际是超集;
//   (C) = 语义等价, 但"旧值"(挂在 Battleground 上的自定义字段)需本模块自管, 见 FixedTimeBG.h ★。
//
//   另外 6 类旧核心侵入点**新核心没有钩子**, 只保留配置查询口、不接消费点:
//     跨阵营(队列/组队/聊天)、击杀数结束、各战场常量覆盖、进战场血量上限。
//   逐条见 FixedTimeBG.h 的 [已知差异 1-4] 与 features.txt 序位 47b-1。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) 为什么 `AddRandomBuff` 可以整体搬进 `OnBattlegroundUpdate`
//
//   旧核心那一行在 `Battleground::Update` 的 `case STATUS_IN_PROGRESS:` 分支里, 且**在**
//   竞技场(arena)分支的 `else` 里 ⇒ 只有"非竞技场 + 进行中"的战场才会调。
//   新核心 `ScriptMgr::OnBattlegroundUpdate` 的调用点(Battleground.cpp:325)在 `Battleground::Update`
//   的**最开头**, 早于 status 判断 ⇒ 钩子会被**所有状态**(STATUS_WAIT_QUEUE / WAIT_JOIN /
//   IN_PROGRESS / WAIT_LEAVE)和**竞技场**调用。
//   这不会造成行为差异, 因为:
//     a) `AddRandomBuff` 对未配置的战场类型直接返回(`GetRandomBuffInterval() == 0`);
//     b) 配置里 `随机光环间隔时间 = 0` 的战场也直接返回;
//     c) 只有配了间隔的**战场**(不是竞技场)才会真的上光环 —— 而竞技场(如 5v5)的
//        `BattlegroundTypeId` 与战场不同名, 运营不会给它配行; 万一配了, 也只是"竞技场里也发随机光环",
//        属**放宽**而非破坏(旧核心的 `else` 只排除竞技场, 不排除非进行中状态 —— 但非进行中时
//        `bg->GetPlayers()` 通常是空的, 遍历不到人)。
//   ⚠️ 这里**刻意不**在模块里复刻"STATUS_IN_PROGRESS && !isArena"的门控: 复刻它需要读
//      `bg->GetStatus()` / `bg->isArena()`, 语义上等价, 但会引入"新核心状态机与旧核心不一致"的
//      隐性假设。放宽的影响面为零(见上面 a/b/c), 因此选择不写。
//
// --------------------------------------------------------------------------------------------------
// ★ 2) 为什么"移除随机光环"挂 `OnBattlegroundRemovePlayerAtLeave` 是**超集**而不是漏调
//
//   旧核心把 `sFTB->RemoveRandomBuff(bg, this)` 写在 `Player::LeaveBattleground` 的**开头**
//   (旧 Player.cpp:23756)。新核心的 `Player::LeaveBattleground`(Player.cpp:11491)里没有这一行,
//   也没有钩子 —— 但它的**每一个**调用点最终都会把玩家从战场地图上移除, 而
//   `BattlegroundMap::RemovePlayerFromMap`(Map.cpp:2335-2339) 会调
//   `bg->RemovePlayerAtLeave(player)`, 后者末尾(Battleground.cpp:1119)就是本钩子。
//   ⇒ 本钩子的触发面**覆盖**旧调用点(含登出 WorldSession.cpp:717、战场结束
//     Battleground.cpp:677、AV/AB 的自动离场), 因此是超集, 不存在"漏移 buff"的路径。
//   ⚠️ 唯一差异: 钩子在 `RemovePlayerAtLeave` 的**末尾**触发, 旧调用点在 `LeaveBattleground` 的
//      **开头** ⇒ 本模块移除光环的时机比旧核心晚一小段(同一调用栈内)。光环是持久光环,
//      中途不会被别的逻辑消费, 无影响。
//
// --------------------------------------------------------------------------------------------------
// ★ 3) 钩子必须逐条列进 `enabledHooks`
//
//   `AllBattlegroundScript` 走 `CALL_ENABLED_HOOKS`(见 AllBattlegroundScript.cpp:27-49),
//   只遍历 `EnabledHooks[hook]` ⇒ 构造函数里漏列哪个, 哪个钩子就**静默失效**
//   (无编译错误、无运行时报错、功能全无)。四个钩子全部显式列出。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载(旧 DataLoader 里的 `sFTB->Load()`)
// --------------------------------------------------------------------------------------------------
class ZhInstanceFixedTimeBG_WorldScript : public WorldScript
{
public:
    ZhInstanceFixedTimeBG_WorldScript() : WorldScript("ZhInstanceFixedTimeBG_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sFTB->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sFTB->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 战场生命周期: 随机光环 tick / 达标奖励 / 离场移除光环 / 销毁清理计时器
// --------------------------------------------------------------------------------------------------
class ZhInstanceFixedTimeBG_BattlegroundScript : public AllBattlegroundScript
{
public:
    ZhInstanceFixedTimeBG_BattlegroundScript() : AllBattlegroundScript("ZhInstanceFixedTimeBG_BattlegroundScript", {
        ALLBATTLEGROUNDHOOK_ON_BATTLEGROUND_UPDATE,
        ALLBATTLEGROUNDHOOK_ON_BATTLEGROUND_END_REWARD,
        ALLBATTLEGROUNDHOOK_ON_BATTLEGROUND_REMOVE_PLAYER_AT_LEAVE,
        ALLBATTLEGROUNDHOOK_ON_BATTLEGROUND_DESTROY
    }) { }

    // 旧 Battleground.cpp:281(在 Battleground::Update 里)
    void OnBattlegroundUpdate(Battleground* bg, uint32 diff) override
    {
        sFTB->AddRandomBuff(bg, diff);
    }

    // 旧 Battleground.cpp:1032-1040(胜方) / 1049-1057(败方)
    void OnBattlegroundEndReward(Battleground* bg, Player* player, TeamId winnerTeamId) override
    {
        sFTB->OnEndReward(bg, player, winnerTeamId);
    }

    // 旧 Player.cpp:23756(Player::LeaveBattleground 开头)
    void OnBattlegroundRemovePlayerAtLeave(Battleground* bg, Player* player) override
    {
        sFTB->RemoveRandomBuff(bg, player);
    }

    // 新架构新增: 旧核心的计时器是 Battleground 自己的字段, 对象销毁即消失
    void OnBattlegroundDestroy(Battleground* bg) override
    {
        sFTB->OnDestroyBattleground(bg);
    }
};

void AddSC_zh_instance_fixedtimebg()
{
    new ZhInstanceFixedTimeBG_WorldScript();
    new ZhInstanceFixedTimeBG_BattlegroundScript();
}
