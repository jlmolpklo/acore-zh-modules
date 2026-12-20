#include "ZoneAura.h"

#include <mutex>
#include <unordered_map>

#include "Common.h"
#include "Map.h"
#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 区域平衡光环 (ZoneAura) —— 核心钩子接入 (序位 21)
//
// 旧核心对核心源码共 3 处侵入, 逐条对照如下:
//
//   旧核心调用点                                          新核心钩子
//   ----------------------------------------------------  ------------------------------------------
//   DataLoader.cpp:265  sZoneAura->Load()                 WorldScript::OnLoadCustomDatabaseTable
//   Map.cpp:889  ZoneAuraTimer(2 秒) -> UpdateAura(this)  AllMapScript::OnMapUpdate + 模块自管计时器
//   ZoneAura.cpp:101 ZoneAuraScript::OnUpdateZone         PlayerScript::OnPlayerUpdateZone
//
// --------------------------------------------------------------------------------------------------
// [已知差异] 计时器的落点
//
//   旧核心给 Map 加了一个字段 `uint32 ZoneAuraTimer`(旧 Map.h:279), 在 Map 构造函数里置 0
//   (旧 Map.cpp:253), 每次 Map::Update 累加 t_diff, 超过 2 秒就归零并调用 sZoneAura->UpdateAura(this):
//
//       ZoneAuraTimer += t_diff;
//       if (ZoneAuraTimer > 2 * IN_MILLISECONDS)
//       {
//           ZoneAuraTimer = 0;
//           sZoneAura->UpdateAura(this);
//       }
//
//   新架构不允许给 Map 加字段, 也没有"Map 自定义数据"的公共 API, 故改为**按 Map 实例**索引的
//   计时器表(`std::unordered_map<Map*, uint32>`), 在 AllMapScript::OnDestroyMap 里清理。
//   语义与旧核心逐字一致, 差异仅在存储位置:
//     * Map 的销毁发生在 Map::~Map()(Map.cpp:61), 析构时 Map* 仍有效, 可安全 erase。
//     * 极端情况下(进程直接退出)可能残留若干条目, 只是 uint32, 无实际影响。
//
//   ★ 必须加锁: MapUpdater::activate(num_threads) 会起 N 个 worker 线程
//     (MapUpdater.cpp:95-102), 每个线程执行 MapUpdateRequest::call() -> Map::Update ->
//     sScriptMgr->OnMapUpdate(Map.cpp:524)。即**不同地图的 OnMapUpdate 是并行执行的**,
//     共用一张表就是数据竞争。故计时器表用 std::mutex 保护, 临界区只含计时器读改写,
//     真正耗时的 sZoneAura->UpdateAura() 放在锁外。
//     旧核心之所以不需要锁, 是因为计时器是 Map 自己的字段(每张地图各一份, 天然隔离)。
// ==================================================================================================

namespace
{
    // 旧核心的阈值: `ZoneAuraTimer > 2 * IN_MILLISECONDS`
    constexpr uint32 ZONE_AURA_UPDATE_INTERVAL = 2 * IN_MILLISECONDS;
}

// 旧 DataLoader.cpp:265 sZoneAura->Load(); —— 世界库自定义表加载时机
class ZhCombatZoneAura_WorldScript : public WorldScript
{
public:
    // ⚠️ 钩子列表是**显式**的 ⇒ 每个要用的钩子都必须登记, 漏登记 = 静默不触发
    ZhCombatZoneAura_WorldScript() : WorldScript("ZhCombatZoneAura_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sZoneAura->Load();
    }

    // ==============================================================================================
    // ★★ 2026-09-28 补回热重载 —— 取代 2026-09-20 跨批清账的"**刻意不补**"
    //
    //   旧决定(理由**当时成立**): 旧核心把自定义表装载统一挂在 `DataLoader.cpp:281
    //   DataLoaderWorldScript::OnAfterConfigLoad`(启动 + `.reload config` 都跑), 本序位只挂启动钩子
    //   ⇒ 相对旧核心**少了手工重载**; 但**不能**简单补上 —— `_zoneAuras` 是**无锁**的, 而读者都在
    //   **地图线程**, 运行期 `Load()` 里的 `clear()` = 在别的线程遍历时销毁容器 = UB。
    //   ★ 旧注释还写对了修复方向: "**不能**只是给 `UpdateAura()` 加一把锁: 它循环体内会调
    //     `player->SetAuraStack()` / `RemoveAura()`(核心回调) ⇒ 必须改成'锁内快照容器 → 锁外遍历',
    //     否则会把全部地图线程堵在锁上。"
    //
    //   ★ 本次采用的方案比"锁内快照"更好: **RCU-lite 双缓冲**("原子换指针 + 旧表永不释放",
    //     与 base 的 `Switch` / `String` / DataLoader 同款)。读者只做一次 `acquire` load
    //     ⇒ **零阻塞、零调用方改动**, 且不必在每次 `UpdateAura()` 时拷贝整张表。
    //     落点: `ZoneAura.cpp` 的匿名命名空间(`ZoneAuraTableRef()` / `g_zoneAuraGraveyard`)。
    //     ⚠️ 表已**不再**是 `ZoneAura` 的成员; 全部读者都是 `ZoneAura` 的成员函数(同文件)
    //        ⇒ 用局部名遮蔽即可, **不需要**公开访问器。
    //
    //   ⚠️ `if (reload)` 守卫**必需**(与 base 三个类一致): 启动时本钩子(`World.cpp:297`, 实参 false)
    //      **早于** `OnLoadCustomDatabaseTable`(`:376`) ⇒ 不加守卫会在开服时白读一遍表。
    //
    //   ★ 拓扑顺序: 本序位的**唯一**数据源是世界库表 `_属性调整_区域平衡光环`(`WorldDatabase` 直查),
    //     **不依赖任何其它模块的装载结果** ⇒ 与 base/framework 的钩子顺序无关, 无级联重载需求。
    //     (对比 `AntiFarm`: 它读 base 的 `sSwitch` ⇒ 必须依赖 base 先跑。)
    //
    //   ⚠️ 仍需**重启**才能生效的相邻项: 无。本表是自管表, `.reload config` 后即时生效。
    // ==============================================================================================
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sZoneAura->Load();
    }
};

// 旧 Map.cpp:885-890 —— 每张地图每 2 秒跑一次区域平衡
class ZhCombatZoneAura_MapScript : public AllMapScript
{
public:
    ZhCombatZoneAura_MapScript() : AllMapScript("ZhCombatZoneAura_MapScript", {
        ALLMAPHOOK_ON_MAP_UPDATE,
        ALLMAPHOOK_ON_DESTROY_MAP
    }) { }

    void OnMapUpdate(Map* map, uint32 diff) override
    {
        if (!map)
            return;

        bool needUpdate = false;

        {
            std::lock_guard<std::mutex> guard(_timerLock);

            uint32& timer = _timers[map];
            timer += diff;

            if (timer > ZONE_AURA_UPDATE_INTERVAL)
            {
                timer = 0;
                needUpdate = true;
            }
        }

        // 放到锁外: UpdateAura 会遍历玩家并施放/移除光环, 不应占着计时器表的锁
        if (needUpdate)
            sZoneAura->UpdateAura(map);
    }

    void OnDestroyMap(Map* map) override
    {
        std::lock_guard<std::mutex> guard(_timerLock);
        _timers.erase(map);
    }

private:
    // Map 实例 -> 距离上次 UpdateAura 的累计毫秒数 (见文件头 "必须加锁")
    std::unordered_map<Map*, uint32> _timers;
    std::mutex                       _timerLock;
};

// 旧 ZoneAura.cpp:101-110 ZoneAuraScript::OnUpdateZone —— 换区域时先摘掉全部平衡光环,
// 等下一轮(<= 2 秒)由 MapScript 按新区域重新施加。
class ZhCombatZoneAura_PlayerScript : public PlayerScript
{
public:
    ZhCombatZoneAura_PlayerScript() : PlayerScript("ZhCombatZoneAura_PlayerScript", {
        PLAYERHOOK_ON_UPDATE_ZONE
    }) { }

    void OnPlayerUpdateZone(Player* player, uint32 /*newZone*/, uint32 /*newArea*/) override
    {
        sZoneAura->RemoveAllZoneAuras(player);
    }
};

void AddSC_zh_combat_zoneaura()
{
    new ZhCombatZoneAura_WorldScript();
    new ZhCombatZoneAura_MapScript();
    new ZhCombatZoneAura_PlayerScript();
}
