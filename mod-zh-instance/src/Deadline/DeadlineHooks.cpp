#include "Deadline.h"

#include "Common.h"
#include "Map.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 44 Deadline(限时模式) —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                            | 级别
//   --------------------------------------------------|--------------------------------------|------
//   DataLoader.cpp:236   sDeadline->Load()            | WorldScript::                        | (A)
//                                                      |  OnLoadCustomDatabaseTable           |
//   Map.cpp:519          sDeadline->SetActive(this)   | PlayerScript::OnPlayerMapChanged 末尾| (C)
//     (Map::AddPlayerToMap 里, 紧跟 OnPlayerEnterMap)  |   ⚠️ 顺序敏感, 见下 ★ 1               |
//   Map.cpp:856-878 倒计时 tick(Map::Update 内,      | AllMapScript::OnMapUpdate            | (C)
//     `sScriptMgr->OnMapUpdate` 之后)                  |   + 模块自管逐地图状态 / 计时器        |
//   Deadline.cpp:128  DeadlineKill::OnCreatureKill   | PlayerScript::OnPlayerCreatureKill   | (C)
//                                                      |   + OnPlayerCreatureKilledByPet(★ 2) |
//   Deadline.cpp:143  DeadlineKill::OnMapChanged     | PlayerScript::OnPlayerMapChanged     | (A)
//
//   (A) = 语义完全等价(钩子的参数/时机与旧调用点一一对应);
//   (C) = 语义等价, 但"旧值"(挂在 Map 上的自定义字段)需本模块自管 + 一处顺序/范围差异(见下)。
//
// --------------------------------------------------------------------------------------------------
// ★ 1) `SetActive` 为什么挂在 OnPlayerMapChanged 的末尾
//
//   旧核心的调用顺序(Map::AddPlayerToMap):
//       sScriptMgr->OnPlayerEnterMap(this, player);   // ① AllMapScript::OnPlayerEnterAll
//                                                     //    ② PlayerScript::OnMapChanged
//       sDeadline->SetActive(this);                   // ③
//   新核心 `ScriptMgr::OnPlayerEnterMap`(AllMapScript.cpp:184-193) 保留了这个顺序, 但 ③ 在新核心
//   没有对应位置。若把 ③ 放进 `AllMapScript::OnPlayerEnterAll`, 它就会**跑到 ② 之前** ⇒ 玩家进图
//   时会多出一次"剩余 N 分钟"播报(旧 ② 在 `countDown == 0` 时直接 return, 现在 countDown 已被
//   ③ 激活成非 0)。挂在本模块 `OnPlayerMapChanged` 的**末尾**则完全对齐:
//       ② [旧 OnMapChanged 体](此时还未激活 ⇒ return) → ③ [SetActive](激活 + 广播"限时开始")
//   `PlayerScript::OnPlayerMapChanged` 的分发点在核心全仓**只有 AllMapScript.cpp:193 一处**,
//   与旧 `OnMapChanged` 一一对应 ⇒ 不会漏调/多调。
//
// --------------------------------------------------------------------------------------------------
// ★ 2) 击杀钩子要接**两个**
//
//   旧核心 `Unit::Kill` 在"宠物/图腾击杀"与"玩家直接击杀"两种情况下都会调
//   `sScriptMgr->OnCreatureKill(ownerOrKiller, killedCre)`(旧 Unit.cpp:16894 / :16915)
//   ⇒ 旧 DeadlineKill::OnCreatureKill 在宠物打死目标怪时同样发奖。
//   新核心把这两条路拆成两个钩子:
//       Unit.cpp:14242  直接击杀  -> PlayerScript::OnPlayerCreatureKill
//       Unit.cpp:14046  宠物/图腾 -> PlayerScript::OnPlayerCreatureKilledByPet
//   ⇒ **两个都接, 都转发到同一个 `Deadline::OnCreatureKill`**。只接前者会导致
//     "用宠物打死目标怪拿不到通关奖励"(无编译错误、无运行时报错的功能缺失)。
//
// --------------------------------------------------------------------------------------------------
// ★ 3) 倒计时 tick 的线程安全(全项目级红线, 见 MIGRATION_PROGRESS §6.2)
//
//   `AllMapScript::OnMapUpdate` 由 `MapUpdater` 的 N 个 worker 线程**并行**调用(每张图一个线程)
//   ⇒ 模块自管的逐地图状态必须用 `std::mutex` 保护, 且临界区里不能做耗时/回调的事
//   (真正的遍历玩家发包在锁外做, 见 Deadline.cpp 的 Update)。
//   旧核心之所以不需要锁, 是因为状态是 `Map` 自己的字段(每张图各一份, 天然隔离)。
//
// --------------------------------------------------------------------------------------------------
// ★ 4) 为什么要接 `OnDestroyMap`
//
//   旧核心状态随 Map 对象销毁自动消失; 新架构按 `Map*` 存状态表 ⇒ 必须在
//   `AllMapScript::OnDestroyMap` 里 erase, 否则地址被后续新建的同址地图复用时
//   会错误地继承旧状态(ZoneAura 序位 21 同款处理)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 配置装载(旧 DataLoader.cpp:236)
// --------------------------------------------------------------------------------------------------
class ZhInstanceDeadline_WorldScript : public WorldScript
{
public:
    ZhInstanceDeadline_WorldScript() : WorldScript("ZhInstanceDeadline_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sDeadline->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sDeadline->Load();
    }
};

// --------------------------------------------------------------------------------------------------
// 倒计时 tick + 状态清理(旧 Map.cpp:856-878)
// --------------------------------------------------------------------------------------------------
class ZhInstanceDeadline_MapScript : public AllMapScript
{
public:
    ZhInstanceDeadline_MapScript() : AllMapScript("ZhInstanceDeadline_MapScript", {
        ALLMAPHOOK_ON_MAP_UPDATE,
        ALLMAPHOOK_ON_DESTROY_MAP
    }) { }

    void OnMapUpdate(Map* map, uint32 diff) override
    {
        sDeadline->Update(map, diff);
    }

    void OnDestroyMap(Map* map) override
    {
        sDeadline->OnDestroyMap(map);
    }
};

// --------------------------------------------------------------------------------------------------
// 击杀(发奖 + 召唤通关物体 + 广播) + 进图(激活 / 剩余时间播报)
// --------------------------------------------------------------------------------------------------
class ZhInstanceDeadline_PlayerScript : public PlayerScript
{
public:
    // ⚠️ `PLAYERHOOK_ON_MAP_CHANGED` 与序位 43 MapMod 的情况相同: 核心分发
    //    `PlayerScript::OnPlayerMapChanged` 用的是 AllMapScript.cpp:193 的
    //    `ExecuteScript<PlayerScript>(...)`, 它**遍历全部脚本、不查 `EnabledHooks`**
    //    (见 ScriptMgrMacros.h) ⇒ 列在这里其实不参与门控。
    //    仍然列出来的理由: (a) 与同模块序位 43 及上游 mod-ale 的写法一致;
    //    (b) 万一将来核心改成 `CALL_ENABLED_HOOKS` 分发, 这里不会静默失效。
    //    apps/verify_module.py 第 [4] 项会因此提示"多列了"(非致命)—— 已知误报。
    ZhInstanceDeadline_PlayerScript() : PlayerScript("ZhInstanceDeadline_PlayerScript", {
        PLAYERHOOK_ON_MAP_CHANGED,
        PLAYERHOOK_ON_CREATURE_KILL,
        PLAYERHOOK_ON_CREATURE_KILLED_BY_PET
    }) { }

    // 旧 Deadline.cpp:128 DeadlineKill::OnCreatureKill
    void OnPlayerCreatureKill(Player* killer, Creature* killed) override
    {
        sDeadline->OnCreatureKill(killer, killed);
    }

    // ★ 2) 宠物/图腾击杀 —— 旧核心走的是同一个 OnCreatureKill(旧 Unit.cpp:16894),
    //    新核心拆成了独立钩子, 必须一并转发, 否则宠物击杀不发奖。
    void OnPlayerCreatureKilledByPet(Player* petOwner, Creature* killed) override
    {
        sDeadline->OnCreatureKill(petOwner, killed);
    }

    // 旧 Deadline.cpp:143 DeadlineKill::OnMapChanged
    // (+ 旧 Map::AddPlayerToMap 末尾的 `sDeadline->SetActive(this)`, 见文件头 ★ 1)
    void OnPlayerMapChanged(Player* player) override
    {
        sDeadline->OnPlayerMapChanged(player);
    }
};

void AddSC_zh_instance_deadline()
{
    new ZhInstanceDeadline_WorldScript();
    new ZhInstanceDeadline_MapScript();
    new ZhInstanceDeadline_PlayerScript();
}
