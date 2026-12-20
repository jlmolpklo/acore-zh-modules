#include "DataLoader.h"

#include <atomic>
#include <memory>
#include <mutex>

#include "DatabaseEnv.h"
#include "Log.h"
#include "MyString.h"
#include "Player.h"
#include "QueryResult.h"
#include "World.h"
#include "WorldSessionMgr.h"

// ==================================================================================================
// 全局容器与同步 —— 分 A(只读, 双缓冲) / B(可写, 互斥量) 两类, 见 DataLoader.h 文件头
// ==================================================================================================
namespace
{
    using KillerStreakTable   = std::unordered_map<uint32, KillerStreakTemplate>;
    using MountAllowedTable   = std::unordered_map<uint32, MountAllowedTemplate>;
    using BuyTransItemTable   = std::unordered_map<uint32, uint32>;
    using AreaVisibilityTable = std::unordered_map<uint32, float>;
    using DirtyWordTable      = std::vector<std::string>;

    // ---- A 类: 只读表(原子换指针 + 旧表永不释放) ----
    std::atomic<KillerStreakTable*>   g_killerStreakTable{ nullptr };
    std::atomic<MountAllowedTable*>   g_mountAllowedTable{ nullptr };
    std::atomic<BuyTransItemTable*>   g_buyTransItemTable{ nullptr };
    std::atomic<AreaVisibilityTable*> g_areaVisibilityTable{ nullptr };
    std::atomic<DirtyWordTable*>      g_dirtyWordTable{ nullptr };

    std::vector<std::unique_ptr<KillerStreakTable>>   g_killerStreakGraveyard;
    std::vector<std::unique_ptr<MountAllowedTable>>   g_mountAllowedGraveyard;
    std::vector<std::unique_ptr<BuyTransItemTable>>   g_buyTransItemGraveyard;
    std::vector<std::unique_ptr<AreaVisibilityTable>> g_areaVisibilityGraveyard;
    std::vector<std::unique_ptr<DirtyWordTable>>      g_dirtyWordGraveyard;

    // 未装载时的兜底空表 —— 保证读者永远拿到有效引用(等价旧实现的"查不到 ⇒ 走默认分支")。
    KillerStreakTable const   g_killerStreakEmpty;
    MountAllowedTable const   g_mountAllowedEmpty;
    BuyTransItemTable const   g_buyTransItemEmpty;
    AreaVisibilityTable const g_areaVisibilityEmpty;
    DirtyWordTable const      g_dirtyWordEmpty;

    // ---- B 类: 可写表(互斥量) ----
    std::mutex g_dropRateMutex;

    // ---- 串行化 Load() ----
    std::mutex g_loadMutex;
}

// ---- B 类可写表定义(仍以 `extern` 导出, 见 .h) ----
std::unordered_map<uint32, float> PlayerDropRateMap;

// ---- A 类访问器 ----
std::unordered_map<uint32, KillerStreakTemplate> const& DataLoader::GetKillerStreakMap()
{
    KillerStreakTable const* t = g_killerStreakTable.load(std::memory_order_acquire);
    return t ? *t : g_killerStreakEmpty;
}

std::unordered_map<uint32, MountAllowedTemplate> const& DataLoader::GetMountAllowedMap()
{
    MountAllowedTable const* t = g_mountAllowedTable.load(std::memory_order_acquire);
    return t ? *t : g_mountAllowedEmpty;
}

std::unordered_map<uint32, uint32> const& DataLoader::GetBuyTransItemMap()
{
    BuyTransItemTable const* t = g_buyTransItemTable.load(std::memory_order_acquire);
    return t ? *t : g_buyTransItemEmpty;
}

std::unordered_map<uint32, float> const& DataLoader::GetAreaVisibilityDistMap()
{
    AreaVisibilityTable const* t = g_areaVisibilityTable.load(std::memory_order_acquire);
    return t ? *t : g_areaVisibilityEmpty;
}

std::vector<std::string> const& DataLoader::GetDirtyWordVector()
{
    DirtyWordTable const* t = g_dirtyWordTable.load(std::memory_order_acquire);
    return t ? *t : g_dirtyWordEmpty;
}

void DataLoader::AddLootPl(Player* target, uint32 mod)
{
    // ★ B 类可写表: 与 `Load()` 的重填互斥(两者可能来自不同线程)。
    std::lock_guard<std::mutex> guard(g_dropRateMutex);

    std::unordered_map<uint32, float>::const_iterator itr = PlayerDropRateMap.find(target->GetGUID().GetCounter());
    if (itr != PlayerDropRateMap.end())
    {
        PlayerDropRateMap[target->GetGUID().GetCounter()] = float(mod);
        WorldDatabase.Execute("UPDATE `_属性调整_玩家掉率修改` SET `掉落倍率`={} WHERE `玩家GUID`={}",
            mod, target->GetGUID().GetCounter());
    }
    else
    {
        PlayerDropRateMap[target->GetGUID().GetCounter()] = float(mod);
        WorldDatabase.Execute("INSERT INTO `_属性调整_玩家掉率修改` (`玩家GUID`, `掉落倍率`) VALUES ({}, {})",
            target->GetGUID().GetCounter(), mod);
    }
}

void DataLoader::Load()
{
    std::lock_guard<std::mutex> guard(g_loadMutex);

    // 坐骑使用区域 (A 类)
    {
        g_mountAllowedGraveyard.emplace_back(std::make_unique<MountAllowedTable>());
        MountAllowedTable* table = g_mountAllowedGraveyard.back().get();

        if (QueryResult result = WorldDatabase.Query("SELECT 坐骑技能ID,是否允许室内使用,是否允许副本使用,是否允许战场使用,"
            "禁用地图ID1,禁用地图ID2,禁用地图ID3,禁用地图ID4,禁用地图ID5,禁用地图ID6,禁用地图ID7,禁用地图ID8,禁用地图ID9,禁用地图ID10 FROM `_坐骑_使用区域`"))
        {
            do
            {
                Field* fields = result->Fetch();
                uint32 mountSpellId = fields[0].Get<uint32>();

                MountAllowedTemplate temp;
                temp.indoor = fields[1].Get<bool>();
                temp.instance = fields[2].Get<bool>();
                temp.battleground = fields[3].Get<bool>();
                for (size_t i = 0; i < BAN_MAP_MAX; i++)
                {
                    temp.BanMap[i] = fields[4 + i].Get<int32>();
                }

                (*table)[mountSpellId] = temp;
            } while (result->NextRow());
        }

        g_mountAllowedTable.store(table, std::memory_order_release);
    }

    // 连杀 (A 类)
    {
        g_killerStreakGraveyard.emplace_back(std::make_unique<KillerStreakTable>());
        KillerStreakTable* table = g_killerStreakGraveyard.back().get();

        if (QueryResult result = WorldDatabase.Query("SELECT 连杀数量,连杀奖励模板ID,终结奖励模板ID,提示类型,连杀奖励类型,终结奖励类型 FROM `__连杀`"))
        {
            do
            {
                Field* fields = result->Fetch();

                KillerStreakTemplate temp;
                uint32 num = fields[0].Get<uint32>();
                temp.rewId = fields[1].Get<uint32>();
                temp.endRewId = fields[2].Get<uint32>();
                temp.announceFlag = fields[3].Get<uint32>();
                temp.rewFlag = fields[4].Get<uint32>();
                temp.endRewFlag = fields[5].Get<uint32>();
                (*table)[num] = temp;
            } while (result->NextRow());
        }

        g_killerStreakTable.store(table, std::memory_order_release);
    }

    // 幻化购买 (A 类)
    {
        g_buyTransItemGraveyard.emplace_back(std::make_unique<BuyTransItemTable>());
        BuyTransItemTable* table = g_buyTransItemGraveyard.back().get();

        if (QueryResult result = WorldDatabase.Query("SELECT 物品ID,需求模板ID FROM `_物品_购买幻化`"))
        {
            do
            {
                Field* fields = result->Fetch();
                (*table)[fields[0].Get<uint32>()] = fields[1].Get<uint32>();
            } while (result->NextRow());
        }

        g_buyTransItemTable.store(table, std::memory_order_release);
    }

    // 玩家掉率倍率 (B 类可写表 ⇒ 互斥量, 与 AddLootPl 互斥)
    {
        std::lock_guard<std::mutex> guard(g_dropRateMutex);

        PlayerDropRateMap.clear();
        if (QueryResult result = WorldDatabase.Query("SELECT 玩家GUID,掉落倍率 FROM `_属性调整_玩家掉率修改`"))
        {
            do
            {
                Field* fields = result->Fetch();
                PlayerDropRateMap[fields[0].Get<uint32>()] = fields[1].Get<float>();
            } while (result->NextRow());
        }
    }

    // 地域可视距离 (A 类)
    {
        g_areaVisibilityGraveyard.emplace_back(std::make_unique<AreaVisibilityTable>());
        AreaVisibilityTable* table = g_areaVisibilityGraveyard.back().get();

        if (QueryResult result = WorldDatabase.Query("SELECT 地域ID,可视距离 FROM `_属性调整_地域可视距离`"))
        {
            do
            {
                Field* fields = result->Fetch();
                (*table)[fields[0].Get<uint32>()] = fields[1].Get<float>();
            } while (result->NextRow());
        }

        g_areaVisibilityTable.store(table, std::memory_order_release);
    }

    // 聊天屏蔽词 (A 类)
    // 旧核心: DataLoader.cpp:191-200 —— 双表名分支 `CONFIG_ZHCN_DB ? "SELECT 屏蔽词 FROM __聊天屏蔽词列表"
    //                                              : "SELECT DirtyWord FROM _dirtyword"`,
    //         线上跑中文分支 ⇒ 固定取中文名、零迁移。
    {
        g_dirtyWordGraveyard.emplace_back(std::make_unique<DirtyWordTable>());
        DirtyWordTable* table = g_dirtyWordGraveyard.back().get();

        if (QueryResult result = WorldDatabase.Query("SELECT 屏蔽词 FROM `__聊天屏蔽词列表`"))
        {
            do
            {
                Field* fields = result->Fetch();
                table->push_back(fields[0].Get<std::string>());
            } while (result->NextRow());
        }

        g_dirtyWordTable.store(table, std::memory_order_release);
    }

    LOG_INFO("module.zhbase", "DataLoader: loaded mount/killerstreak/trans/lootrate/visibility/dirtyword data");
}

// 聊天屏蔽词替换（旧核心在核心文件 ChatHandler.cpp:305-306 里直接做，见 DataLoader.h 的说明）
void DataLoader::SanitizeChatMessage(std::string& msg) const
{
    static std::string const replacement("***");

    for (std::string const& word : GetDirtyWordVector())
    {
        // ★ 已修复的旧核心缺陷 (a): CoreString::Replace 的前进量是**替换串**长度
        //   （`pos += s3.size()`）。因此当被替换词是空串、或是替换串自身的子串（如 `*`）时，
        //   `find` 会在原地反复命中同一位置 ⇒ **死循环，直接挂住世界会话线程**。
        //   旧核心对这两类词没有任何防护（运营表里误留一个空行即可触发）。
        //   这里一律跳过（这两种词也没有实际屏蔽意义）。
        if (word.empty() || replacement.find(word) != std::string::npos)
        {
            continue;
        }

        sString->Replace(msg, word, replacement);
    }
}
