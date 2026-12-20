// ==================================================================================================
// mod-zh-pvp / B7 · 序位 60 PlayerLoot(PVP 掉落) —— 脚本层
//
// 业务层在 `PlayerLoot.{h,cpp}`; 本文件只负责"旧核心侵入点 → 新核心钩子"的接线。
//
// 旧核心侵入面 → 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                             | 新落点                                | 级别
//   -------------------------------------------------------|---------------------------------------|-----
//   `DataLoader.cpp:266 sPlayerLoot->Load()`               | WorldScript::                          | (A)
//                                                          |   OnLoadCustomDatabaseTable            |
//   `DataLoader.cpp:281 OnAfterConfigLoad -> LoadAll()`    | WorldScript::OnAfterConfigLoad         | (A)★
//                                                          |   (只走 reload 分支, 见注 ①)            |
//   `PlayerLoot.cpp:188 PlayerLootScript::OnPVPKill`       | PlayerScript::OnPlayerPVPKill          | (A)
//   `Player.cpp:9853 loot->LootExtraItems = go->...`       | PlayerScript::OnPlayerBeforeSendLoot   | (C)
//   `LootMgr.cpp:480-487 FillLoot 内逐条 AddItem`           | PlayerLoot::InjectChestLoot 内逐条      | (C)
//                                                          |   AddItem(时机见下)                     |
//
//   (A) = 语义完全等价。
//   (C) = 机制等价但**载体换了**: 旧核心把"箱子承载的物品"存在**核心字段**
//         `GameObject::LootExtraItems`(`GameObject.h:795`), 由核心在 `Loot::FillLoot()` 内部
//         (`LootMgr.cpp:480-487`)与开箱拷贝(`Player.cpp:9853`)消费 —— 那是核心改动, 与
//         "零核心改动"硬目标冲突。新核心既没有该字段, `FillLoot` 内部也没有钩子, 但复核发现:
//         * `Player.cpp:8358` 的 `OnPlayerBeforeSendLoot` 在 GO 分支 `FillLoot()` **之后**、
//           `SMSG_LOOT_RESPONSE` **之前**触发, 且带 `lootGuid`(能定位箱子);
//         * 旧核心的注入条件本身就是 `go->getLootState() == GO_READY`(即核心刚 FillLoot 的
//           那一次, `Player.cpp:9853` 就在那个分支里) ⇒ 以 `getLootState() == GO_READY`
//           复刻同一判据后, 注入的**次数与时机**与旧核心逐位对齐(半途关窗重开不重注入)。
//         ⇒ B5 序位 47 BattleIC 对同一机制判"能做但不做"(那边塞装备只是装饰性行为且关闭态
//           恒不生效, 见 mod-zh-instance/features.txt [已知差异 1] 的互链); 本序位"塞装备
//           进箱子"是**功能本体**(不做 = 功能全死), 且注入点带 `lootGuid` 能定位箱子 ⇒ 做。
//
// --------------------------------------------------------------------------------------------------
// 注 ①: 两个 WorldScript 钩子都挂(与 B6 序位 49-53 统一形态一致)
// --------------------------------------------------------------------------------------------------
//   旧核心的装载入口是 `DataLoaderWorldScript::OnAfterConfigLoad(bool)`(`DataLoader.cpp:281`)
//   —— 它忽略 reload 参数、每次都跑 `LoadAll()`(其中 `:266` 就是 `sPlayerLoot->Load()`)。
//   新架构把"启动装载"与"手工重载"分给两个钩子(论证与序位 53 CDKHooks.cpp 注 ① 完全同源):
//     * `OnLoadCustomDatabaseTable`(`World.cpp:376`) —— 启动装载;
//     * `OnAfterConfigLoad(bool reload)` + `if (reload)` —— 保留 `.reload config` 的重载路径。
//   ⚠️ 必须加 `if (reload)`: 启动时 `OnAfterConfigLoad(false)`(`World.cpp:297`) 早于
//      `OnLoadCustomDatabaseTable`(`:376`) ⇒ 不加守卫会在启动时白跑一趟 DB(幂等, 但没必要)。
//
// --------------------------------------------------------------------------------------------------
// 钩子线程与锁(见 `PlayerLoot.h` 文件头"★ 线程")
// --------------------------------------------------------------------------------------------------
//   * `OnPlayerPVPKill`    —— 地图线程(击杀发生在 `Map::Update`);
//   * `OnPlayerBeforeSendLoot` —— 世界线程(`CMSG_LOOT` 包分发);
//   * `Load`               —— 世界线程。
//   ⇒ 业务层容器以 `std::mutex` 保护(并发红线), 本层不做额外同步。
// ==================================================================================================

#include "PlayerLoot.h"

#include "LootMgr.h"
#include "Player.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `PlayerLoot.cpp:183-192 PlayerLootScript`(OnPVPKill)。
class ZhPvpPlayerLoot_PlayerScript : public PlayerScript
{
public:
    // ⚠️ 显式列出 `enabledHooks` 就必须把用到的钩子**列全**(漏一个 = 那个钩子静默失效,
    //    无编译期报错; 见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项)。
    ZhPvpPlayerLoot_PlayerScript() : PlayerScript("ZhPvpPlayerLoot_PlayerScript", {
        PLAYERHOOK_ON_PVP_KILL,
        PLAYERHOOK_ON_PLAYER_KILLED_BY_CREATURE,
        PLAYERHOOK_ON_BEFORE_SEND_LOOT
    }) { }

    // 旧 `PlayerLoot.cpp:188-191`(钩子名从 `OnPVPKill` 改为 `OnPlayerPVPKill`, 参数同序)。
    // 只覆盖直杀路; 自伤守卫在业务层(见 PlayerLoot::OnPvpKill)。
    void OnPlayerPVPKill(Player* killer, Player* killed) override
    {
        sPlayerLoot->OnPvpKill(killer, killed);
    }

    // 旧核心宠物击杀分发路的复刻(判据重建见 PlayerLoot::OnPetPvpKill 与注 ②)。
    void OnPlayerKilledByCreature(Creature* killer, Player* killed) override
    {
        sPlayerLoot->OnPetPvpKill(killer, killed);
    }

    // 新增注入点(替代旧核心 `GameObject::LootExtraItems` 的核心内消费, 见文件头 (C))。
    void OnPlayerBeforeSendLoot(Player* player, ObjectGuid lootGuid, Loot* loot) override
    {
        sPlayerLoot->InjectChestLoot(player, lootGuid, loot);
    }
};

// 旧 `DataLoader.cpp:266`(启动)与 `:281`(手工重载)的装载接线, 见注 ①。
class ZhPvpPlayerLoot_WorldScript : public WorldScript
{
public:
    ZhPvpPlayerLoot_WorldScript() : WorldScript("ZhPvpPlayerLoot_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sPlayerLoot->Load();
    }

    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sPlayerLoot->Load();
    }
};
} // namespace

void AddSC_zh_pvp_playerloot()
{
    new ZhPvpPlayerLoot_PlayerScript();
    new ZhPvpPlayerLoot_WorldScript();
}
