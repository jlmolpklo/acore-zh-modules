#include "ZoneAura.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "Log.h"
#include "Map.h"
#include "Player.h"
#include "QueryResult.h"

// ==================================================================================================
// 区域平衡光环 (ZoneAura) —— 序位 21, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/ZoneAura/ZoneAura.cpp (115 行)
// 本文件与旧实现逐行对应, 差异只有三处:
//   1) 表名只保留中文分支(`CONFIG_ZHCN_DB` 双分支在新核心不存在);
//   2) 配置表由全局 `ZoneAuraMap` 收进本模块自管;
//   3) ★ 2026-09-28: 该表改为本文件匿名命名空间的 **RCU-lite 双缓冲**(见下方 `ZoneAuraTableRef`)。
// ==================================================================================================

namespace
{
    // ----------------------------------------------------------------------------------------------
    // 旧核心把 GetMapIdByZone 加在 DBCStores.h/.cpp 上(旧 DBCStores.cpp:684), 新核心没有这个函数。
    // 这里逐字复刻原实现: 在 AreaTable 里找 "zone == 0(顶层区域) 且 ID == zoneId" 的那一行,
    // 返回它所属的 mapid; 找不到返回 -1。
    //
    // 只在本文件使用, 故放在匿名命名空间, 不污染全局命名空间。
    // **注意**: B5 的 CustomEvent(旧 CustomEvent/Event.cpp:599)也调用同一函数, 迁移到序位 47 时
    // 可复用本实现, 不要另写一份语义不同的版本。
    // ----------------------------------------------------------------------------------------------
    int32 GetMapIdByZone(uint32 zoneId)
    {
        if (zoneId == 0)
            return -1;

        uint32 const numRows = sAreaTableStore.GetNumRows();

        for (uint32 id = 0; id < numRows; ++id)
        {
            AreaTableEntry const* info = sAreaTableStore.LookupEntry(id);

            if (info && info->zone == 0 && info->ID == zoneId)
                return int32(info->mapid);
        }

        return -1;
    }

    // ----------------------------------------------------------------------------------------------
    // ★★ 2026-09-28: 配置表 —— RCU-lite 双缓冲("原子换指针 + 旧表永不释放")
    //
    //   原实现: `ZoneAura` 的私有成员 `_zoneAuras`, **无锁**。其安全前提是"只有一个装载阶段,
    //   且它在所有地图线程起来之前"; 本序位补回 `OnAfterConfigLoad(bool reload)` 后, 该前提失效:
    //     * 写者: `Load()`(世界更新线程, `.reload config` 时可在地图线程运行期跑)
    //     * 读者: `UpdateAura()`(每张图每 2 秒, `AllMapScript::OnMapUpdate` —— **地图线程, 并行**)
    //             `RemoveAllZoneAuras()`(`PlayerScript::OnPlayerUpdateZone` —— 地图线程)
    //   ⇒ 运行期 `clear()` = 在别的线程遍历时销毁容器 = UB。
    //
    //   ★ 为什么用双缓冲而不是给 `UpdateAura()` 加锁: 它循环体内会调 `player->SetAuraStack()` /
    //     `RemoveAura()`(核心回调, 可能很慢), 持锁遍历会把全部地图线程串起来。
    //     双缓冲让读者只做一次 `acquire` load ⇒ **零阻塞、零调用方改动**。
    //   ★ 旧表进"墓地"**永不释放** —— 读者可能持有旧表内的引用跨越 swap。
    //     reload 频率极低(手工操作) ⇒ 墓地无上限增长不是问题。
    // ----------------------------------------------------------------------------------------------
    using ZoneAuraTable = std::unordered_map<uint32, ZoneAuraTemplate>;

    std::atomic<ZoneAuraTable*>                 g_zoneAuraTable{ nullptr };
    std::vector<std::unique_ptr<ZoneAuraTable>> g_zoneAuraGraveyard;   // ★ 旧表永不释放
    std::mutex                                  g_zoneAuraLoadMutex;   // 只串行化 Load() 自身
    ZoneAuraTable const                         g_zoneAuraEmpty;       // 兜底(尚未装载时)

    // 取当前表引用。**每个函数只取一次**并存入局部名 `zoneAuras`(原成员 `_zoneAuras` 的替身) ——
    // 否则 `begin()` / `end()` 可能来自**不同**的表(swap 恰好发生在两次取值之间)。
    ZoneAuraTable const& ZoneAuraTableRef()
    {
        ZoneAuraTable const* table = g_zoneAuraTable.load(std::memory_order_acquire);
        return table ? *table : g_zoneAuraEmpty;
    }
}

void ZoneAura::Load()
{
    // ★ 2026-09-28: 本函数现已可在运行期重跑(补回了 `OnAfterConfigLoad(bool reload)` 钩子),
    //   故改为"**先在私有表上填满 → 最后一步原子发布**" —— 不再就地 `clear()` 旧表。
    //   ⚠️ 与旧实现一致: 查询失败时**发布一张空表**(不是保留上一版) ⇒ 本轮区域平衡光环不生效。
    std::lock_guard<std::mutex> guard(g_zoneAuraLoadMutex);

    auto table = std::make_unique<ZoneAuraTable>();

    // 旧核心: WorldDatabase.PQuery(getBoolConfig(CONFIG_ZHCN_DB) ? "SELECT 区域ID,光环ID,玩家最小血量
    //                       FROM _属性调整_区域平衡光环" : "SELECT zone,aura,limitHP FROM _pvp_gap_aura")
    // 新核心无 CONFIG_ZHCN_DB, 统一采用中文分支(即线上库真实表名)。
    // 列顺序必须与 sql/base/mod_zh_combat_world.sql 的 CREATE TABLE 一致(内核按位置取值)。
    QueryResult result = WorldDatabase.Query("SELECT 区域ID,光环ID,玩家最小血量 FROM `_属性调整_区域平衡光环`");

    if (result)
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 const zone = fields[0].Get<uint32>();

            ZoneAuraTemplate temp;
            temp.aura    = fields[1].Get<uint32>();
            temp.limitHP = fields[2].Get<uint32>();

            // 旧核心同为 insert(重复 zone 保留先读到的那条)
            table->insert(std::make_pair(zone, temp));
        } while (result->NextRow());
    }

    uint32 const loadedCount = uint32(table->size());

    // ★ `store(release)` 必须是最后一步, 且**先填满再发布** —— 发布后该表即不可变(读者只 acquire load)。
    g_zoneAuraTable.store(table.get(), std::memory_order_release);
    g_zoneAuraGraveyard.emplace_back(std::move(table));   // 交给墓地, 永不释放

    if (!result)
    {
        LOG_WARN("modules.mod-zh-combat",
                 "ZoneAura: 未读到 `_属性调整_区域平衡光环`, 本轮区域平衡光环不生效"
                 " (表不存在或为空; 建表脚本见 modules/mod-zh-combat/data/sql/db-world/mod_zh_combat_world.sql).");
        return;
    }

    LOG_INFO("modules.mod-zh-combat", "ZoneAura: 区域平衡光环已装载 {} 条.", loadedCount);
}

int32 ZoneAura::GetAuraStack(Map* map, uint32 zone, uint32 limitHP)
{
    if (!map)
        return 0;

    Map::PlayerList const& players = map->GetPlayers();

    if (players.IsEmpty())
        return 0;

    int32 allianceCount = 0;
    int32 hordeCount    = 0;

    for (Map::PlayerList::const_iterator itr = players.begin(); itr != players.end(); ++itr)
    {
        Player* player = itr->GetSource();

        if (!player)
            continue;

        // 旧核心: 只统计"在本区域"且"最大生命值 >= 玩家最小血量"的玩家
        if (player->GetZoneId() != zone || player->GetMaxHealth() < limitHP)
            continue;

        if (player->GetTeamId() == TEAM_ALLIANCE)
            ++allianceCount;
        else
            ++hordeCount;
    }

    return allianceCount - hordeCount;
}

void ZoneAura::UpdateAura(Map* map)
{
    // ★ 热重载(2026-09-28): 表已收为匿名命名空间的双缓冲 ⇒ 走局部名遮蔽, 函数体其余代码零改动。
    //   ⚠️ **只取一次**引用, 整段遍历用同一张表。旧表进墓地**永不释放** ⇒ 本函数内跨
    //      `SetAuraStack()` / `RemoveAura()`(核心回调)持有该引用依然有效。
    ZoneAuraTable const& zoneAuras = ZoneAuraTableRef();

    if (!map || zoneAuras.empty())
        return;

    for (auto const& entry : zoneAuras)
    {
        uint32 const zone = entry.first;
        ZoneAuraTemplate const& auraTemplate = entry.second;

        // 旧核心: if (map->GetId() != GetMapIdByZone(iter->first)) continue;
        // 原写法是 int32 与 uint32 直接比较(隐式转 uint32, -1 变 0xFFFFFFFF); 这里显式判负,
        // 语义等价且不触发 -Wsign-compare。
        int32 const auraMapId = GetMapIdByZone(zone);

        if (auraMapId < 0 || map->GetId() != uint32(auraMapId))
            continue;

        int32 const stack = GetAuraStack(map, zone, auraTemplate.limitHP);

        Map::PlayerList const& players = map->GetPlayers();

        if (players.IsEmpty())
            continue;

        for (Map::PlayerList::const_iterator itr = players.begin(); itr != players.end(); ++itr)
        {
            Player* player = itr->GetSource();

            if (!player)
                continue;

            if (player->GetZoneId() != zone)
                continue;

            if (stack > 0)
            {
                // 联盟多 -> 给部落叠 stack 层, 联盟摘掉该光环
                if (player->GetTeamId() == TEAM_HORDE)
                    player->SetAuraStack(auraTemplate.aura, player, uint32(stack));
                else
                    player->RemoveAura(auraTemplate.aura);
            }
            else if (stack < 0)
            {
                // 部落多 -> 给联盟叠 -stack 层, 部落摘掉该光环
                if (player->GetTeamId() == TEAM_ALLIANCE)
                    player->SetAuraStack(auraTemplate.aura, player, uint32(-stack));
                else
                    player->RemoveAura(auraTemplate.aura);
            }
            else
                player->RemoveAura(auraTemplate.aura);
        }
    }
}

void ZoneAura::RemoveAllZoneAuras(Player* player)
{
    if (!player)
        return;

    // ★ 热重载(2026-09-28): 同 `UpdateAura` —— 走局部名遮蔽, **只取一次**引用。
    ZoneAuraTable const& zoneAuras = ZoneAuraTableRef();

    // 旧 ZoneAuraScript::OnUpdateZone:
    //     for (auto iter = ZoneAuraMap.begin(); iter != ZoneAuraMap.end(); ++iter)
    //         player->RemoveAura(iter->second.aura);
    for (auto const& entry : zoneAuras)
        player->RemoveAura(entry.second.aura);
}
