#include "ZhInstanceScriptLoader.h"

#include "ScriptMgr.h"

// 各功能注册函数(在各自 .cpp 内实现, 与 mod-zh-base / mod-zh-framework / mod-zh-items /
// mod-zh-combat / mod-zh-chars 的惯例一致)
//
// 红线: 此处只允许调用 features.txt 中状态为 active 的注册函数。
//       未落地的功能必须保持注释, 否则会产生未定义符号导致链接失败。
//
// 另注(易踩的坑): 脚本类若 override 了钩子, 又**显式列出**了 enabledHooks 集合, 就必须把
// 用到的钩子枚举列全。AzerothCore 的 CALL_ENABLED_HOOKS 只遍历
// ScriptRegistry<T>::EnabledHooks[hook], 而该表仅由该参数填充 —— 显式列了却漏掉某个 =
// 那个钩子静默失效(无编译期报错, 运行时行为全无)。
// 反之, **完全不传**第二个参数是安全的: 基类构造函数里
// `if (enabledHooks.empty()) for (i = 0; i < XXXHOOK_END; ++i) enabledHooks.emplace_back(i);`
// 会把全部钩子打开(见 WorldScript.cpp:87-95 / PlayerScript.cpp:957-965)。
// 详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
void AddSC_zh_instance_resetinstance();   // ResetInstance.cpp + ResetInstanceHooks.cpp (序位 42)
void AddSC_zh_instance_mapmod();          // MapMod.cpp + MapModHooks.cpp (序位 43)
void AddSC_zh_instance_deadline();        // Deadline.cpp + DeadlineHooks.cpp (序位 44)
void AddSC_zh_instance_instancedietele(); // InstanceDieTele.cpp + InstanceDieTeleHooks.cpp (序位 45)
void AddSC_zh_instance_challenge();       // Challenge.cpp + ChallengeHooks.cpp (序位 46 挑战模式)
void AddSC_zh_instance_stage();           // Stage.cpp + StageHooks.cpp (序位 46 闯关模式)
void AddSC_zh_instance_customevent();     // CustomEvent.cpp + CustomEventHooks.cpp (序位 47a 活动框架)
void AddSC_zh_instance_fixedtimebg();     // FixedTimeBG.cpp + FixedTimeBGHooks.cpp (序位 47b-1 定时战场)
void AddSC_zh_instance_battleic();        // BattleIC.cpp + BattleICHooks.cpp (序位 47b-2 吃鸡战场)
void AddSC_zh_instance_unknownbg();       // UnknownBG.cpp + UnknownBGHooks.cpp (序位 47b-2 死亡寻宝)
void AddSC_zh_instance_arenaduel();       // ArenaDuel.cpp + ArenaDuelHooks.cpp (序位 47b-3 竞技场擂台赛)
void AddSC_zh_instance_sacity();          // SACityHooks.cpp (序位 47b-3 僵尸围城)
void AddSC_zh_instance_gurubashi();       // GurubashiChestHooks.cpp (序位 47b-3 古拉巴什宝箱)
// ⚠️ 序位 47b 至此**全部落地**: 47b-1(FixedTimeBG) / 47b-2(BattleIC + UnknownBG) /
//    47b-3(ArenaDuel + SACity + GurubashiChest)。47a 里标了 `[47b 待接]` 的
//    StageTrigger / HitSpellClone 也已并入 `AddSC_zh_instance_customevent()`
//    (旧核心的 `AddSC_CustomEventScript()` 就是一起注册这三个, 1:1 映射)。

// ⚠️⚠️ 调用顺序不是随意的: `EnabledHooks[v].emplace_back(script)`(ScriptMgr.h:791)按
//      `new XxxScript()` 的先后追加, 而 `CALL_ENABLED_BOOLEAN_HOOKS`(ScriptMgrMacros.h:76-80)
//      是"按顺序遍历, 遇到返回 false 的**立刻 return false**" ⇒ **布尔否决型钩子上, 注册在
//      先的会吃掉机会, 注册在后的根本不会被执行**。
//      两处已知的**顺序敏感**点(改动本函数的顺序前先读这两段):
//        1) `PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD`(释放尸体):
//           旧核心顺序是 `sEvent->DiedTele`(CustomEvent) → `sInstanceDieTele->Tele`
//           → UkBG 分支(UnknownBG, 旧 Player.cpp:6208 / :6211 / :6214)
//           ⇒ `AddSC_zh_instance_customevent()` **必须**排在
//             `AddSC_zh_instance_instancedietele()` 之前(序位 47a 落地时已按此兑现,
//             见下面的调用顺序), 而 `AddSC_zh_instance_unknownbg()` **必须**排在两者之后。
//           详见 InstanceDieTele.h 文件头 ★ 2 / InstanceDieTeleHooks.cpp ★ 2 /
//           UnknownBGHooks.cpp 文件头 ★ 1。
//        2) `ALLMAPHOOK_ON_MAP_UPDATE`(逐图 tick) 与其它事件型钩子: **没有**顺序依赖
//           (旧核心的先后已由 Map::Update / Map::AddPlayerToMap 的代码顺序决定, 各模块互不干涉)。
void Addmod_zh_instanceScripts()
{
    AddSC_zh_instance_resetinstance();
    AddSC_zh_instance_mapmod();
    AddSC_zh_instance_deadline();

    // ★ 顺序敏感(见上 "顺序敏感点 1"): 活动框架必须先于副本死亡传送注册。
    AddSC_zh_instance_customevent();
    AddSC_zh_instance_instancedietele();

    AddSC_zh_instance_challenge();
    AddSC_zh_instance_stage();

    // 序位 47b-1 定时战场: 全部钩子都是事件型(AllBattlegroundScript 的 4 个 + WorldScript 装载),
    // **没有布尔否决型钩子** ⇒ 与其它序位无顺序依赖, 放在末尾即可。
    AddSC_zh_instance_fixedtimebg();

    // 序位 47b-2 吃鸡战场(BattleIC): 三个 PlayerScript 钩子(ON_PVP_KILL /
    // ON_PLAYER_KILLED_BY_CREATURE / ON_MAP_CHANGED)与一个 SpellScript, 全是事件型
    // ⇒ 与其它序位无顺序依赖。放在 47b-1 之后仅为保持与 §9.1 表同序。
    AddSC_zh_instance_battleic();

    // ★ 顺序敏感(见上 "顺序敏感点 1" 的延伸): 序位 47b-2 死亡寻宝(UnknownBG)的
    // `PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD` 在旧核心里的执行顺序是
    // `sEvent->DiedTele` → `sInstanceDieTele->Tele` → UkBG 分支(旧 Player.cpp:6208/6211/6214),
    // 而该钩子是**先注册者胜** ⇒ 必须排在 customevent / instancedietele **之后**。
    AddSC_zh_instance_unknownbg();

    // 序位 47b-3: 竞技场擂台赛 + 僵尸围城 + 古拉巴什宝箱。
    // 三者的钩子/脚本全是**事件型**(ArenaDuel 的 `PLAYERHOOK_ON_DUEL_END` /
    // `PLAYERHOOK_ON_GOSSIP_SELECT_CODE`, 另两个是纯 CreatureScript)
    // ⇒ **没有**布尔否决型钩子, 与其它序位无顺序依赖。放在末尾仅为保持与 §9.1 表同序。
    AddSC_zh_instance_arenaduel();
    AddSC_zh_instance_sacity();
    AddSC_zh_instance_gurubashi();
}
