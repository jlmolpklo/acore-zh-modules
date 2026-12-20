// ==================================================================================================
// mod-zh-misc / B8 · 序位 67 ServerAnnounce(全服提示) —— 钩子层
//
// 旧核心四个侵入面 → 新核心钩子的逐条对照(详细留证见 ServerAnnounce.cpp 文件头):
//
//   旧核心出处                          新核心落点                                        状态
//   -----------------------------------------------------------------------------------------------
//   DataLoader.cpp:232  Load()          WorldScript::OnLoadCustomDatabaseTable            已迁移
//   DataLoader.cpp:280  LoadAll()       WorldScript::OnAfterConfigLoad(手工 .reload)      已迁移
//     (经 DataLoaderWorldScript)          ⚠️ 旧核心**本来就**支持 .reload 重载本表:
//                                        `DataLoaderWorldScript::OnAfterConfigLoad` 会调
//                                        `DataLoader::LoadAll()`, 而 `sServerAnnounce->Load()`
//                                        就在 `LoadAll()` 里(DataLoader.cpp:232)
//   Player.cpp:9918  GO 分支            PlayerScript::OnPlayerBeforeSendLoot              已迁移
//                                        (核心 Player.cpp:8358; 按 lootGuid.IsGameObject() 区分)
//   Player.cpp:9964  item 分支          同一钩子, 按 lootGuid.IsItem() 区分                已迁移
//   Player.cpp:13407 StoreNewItem       PlayerScript::OnPlayerStoreNewItem                已迁移
//                                        (核心 PlayerStorage.cpp:2655)
//   GameEventMgr.cpp:1362 生物刷新       —— 无等价落点 ——                                 不迁移
//                                        (新核心 GameEventSpawn 已无钩子; 见 ServerAnnounce.cpp
//                                         文件头 (5) 的 5 条留证)
//
// ⚠️ 本文件**不使用** `AllCreatureScript::OnCreatureAddWorld`。那个钩子在**网格加载**路径
//    也会触发(`GridObjectLoader::AddObjectHelper` 显式调 `AddToWorld()`), 语义是"每次进世界"
//    而不是"每次刷新" ⇒ 挂上去等于全服刷屏。理由同上。
//
// ⚠️ 两个脚本类都**显式列出**了 `enabledHooks`, 因此必须把用到的钩子枚举**列全** ——
//    显式列了却漏掉某个 = 那个钩子静默失效(无编译期报错、运行时行为全无)。
//    详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
// ==================================================================================================

#include "ServerAnnounce.h"

#include "Item.h"
#include "LootMgr.h"     // Loot(OnPlayerBeforeSendLoot 的第三个形参)
#include "ObjectGuid.h"  // ObjectGuid
#include "Player.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `DataLoader.cpp:232 sServerAnnounce->Load()` + `DataLoader.cpp:280 LoadAll()`
// (后者被旧 `DataLoaderWorldScript::OnAfterConfigLoad` 调用 ⇒ 手工 `.reload config` 也会重载)。
//
// ⚠️ 两个钩子都**只**做装载: 启动走 `OnLoadCustomDatabaseTable`, 手工重载走
//    `OnAfterConfigLoad` 且加 `if (reload)` 守卫(启动时那个钩子也会跑一遍, 不加守卫就查两遍库)。
//    与 mod-zh-economy 序位 49-53 的装载范式一致。
class ZhMiscServerAnnounce_WorldScript : public WorldScript
{
public:
    ZhMiscServerAnnounce_WorldScript() : WorldScript("ZhMiscServerAnnounce_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    // 启动装载(世界库 `__全服提示`)。
    void OnLoadCustomDatabaseTable() override
    {
        sServerAnnounce->Load();
    }

    // 手工 `.reload config` 重载。`reload == false` 时是启动路径, 已由上一个钩子装载过 ⇒ 跳过。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sServerAnnounce->Load();
    }
};

// 旧 `Player.cpp` 的两个调用点(打开拾取界面 / 获得物品)。
class ZhMiscServerAnnounce_PlayerScript : public PlayerScript
{
public:
    ZhMiscServerAnnounce_PlayerScript() : PlayerScript("ZhMiscServerAnnounce_PlayerScript", {
        PLAYERHOOK_ON_BEFORE_SEND_LOOT,
        PLAYERHOOK_ON_STORE_NEW_ITEM
    }) { }

    // 旧 `Player.cpp:9918`(gameobject 分支) + `Player.cpp:9964`(item 分支)。
    //
    // ⚠️ 旧核心在**两个分支里各调一次**, 新核心只在 `permission != NONE_PERMISSION` 时
    //    **在公共点调一次**(核心 `Player.cpp:8352-8358`) ⇒ 这里按 `lootGuid` 的类型分发。
    //    `lootGuid` 是**只读值参**, 不持有任何对象指针, 无生命周期问题。
    void OnPlayerBeforeSendLoot(Player* player, ObjectGuid lootGuid, Loot* /*loot*/) override
    {
        if (lootGuid.IsGameObject())
            sServerAnnounce->Announce(player, lootGuid.GetEntry(), SERVER_ANNOUNCE_OPEN_GAMEOBJECT);
        else if (lootGuid.IsItem())
            sServerAnnounce->Announce(player, lootGuid.GetEntry(), SERVER_ANNOUNCE_OPEN_ITEM);
        // 其余类型(尸体 / 生物 / 玩家)不是本功能的对象 ⇒ 静默跳过(旧核心同样只认这两类)。
    }

    // 旧 `Player.cpp:13407`(`Player::StoreNewItem` 五参重载末尾)。
    void OnPlayerStoreNewItem(Player* player, Item* item, uint32 /*count*/) override
    {
        // 旧核心那次调用在 `if (pItem)` 内 ⇒ 这里同样判空(item 为 null 时核心不会调, 属防御)。
        if (item)
            sServerAnnounce->Announce(player, item->GetEntry(), SERVER_ANNOUNCE_OBTAIN_ITEM);
    }
};
} // namespace

void AddSC_zh_misc_serverannounce()
{
    new ZhMiscServerAnnounce_WorldScript();
    new ZhMiscServerAnnounce_PlayerScript();
}
