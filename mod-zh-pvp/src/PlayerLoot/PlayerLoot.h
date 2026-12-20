#ifndef MODZH_PVP_PLAYERLOOT_H__
#define MODZH_PVP_PLAYERLOOT_H__

#include <cstdint>
#include <mutex>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Creature;
class GameObject;
class Item;
class Loot;
class Player;

// ==================================================================================================
// mod-zh-pvp / B7 · 序位 60 PlayerLoot(PVP 掉落) —— 业务层
//
// 玩法一句话: 玩家击杀玩家后, 按 `__玩家掉落` 的配置逐物品掷点; 命中的 entry 从死者身上
// **转移**(最多 配置上限/死者持有量, 取小者)到一具**掉落箱**(gameobject_template entry 5,
// 存活 120 秒)里, 杀手到尸体位置开箱拾取 —— 即"PVP 死亡掉落"。
//
// 旧核心侵入面 -> 新核心落点(逐条见 `PlayerLootHooks.cpp` 文件头)
// --------------------------------------------------------------------------------------------------
//   `DataLoader.cpp:266 sPlayerLoot->Load()`              → WorldScript::OnLoadCustomDatabaseTable
//                                                          (+ OnAfterConfigLoad(reload) 保留手工重载)
//   `PlayerLoot.cpp:188 PlayerLootScript::OnPVPKill`      → PlayerScript::OnPlayerPVPKill
//   `Player.cpp:9853 loot->LootExtraItems = go->...`      → PlayerScript::OnPlayerBeforeSendLoot
//                                                          (核心在 FillLoot 之后、发包之前触发)
//   `LootMgr.cpp:480-487 FillLoot 内逐条 AddItem`          → 本类 InjectChestLoot() 内逐条 AddItem
//                                                          (同一手法, 但时机从"FillLoot 内部"
//                                                           挪到"OnPlayerBeforeSendLoot 钩子")
//   `GameObject.h:795 GameObject::LootExtraItems`(**核心字段**) → 本模块自管的
//                                                          `m_chestLoot[ObjectGuid]`(map)。
//                                                          ⚠️ 这是本序位与 B5 序位 47 BattleIC 的
//                                                          **关键分界**: 同一机制, BattleIC 判
//                                                          "能做但不做"(那边塞装备只是装饰性行为且
//                                                          关闭态恒不生效); 本序位塞装备是功能本体,
//                                                          且 `OnPlayerBeforeSendLoot`(带 lootGuid、
//                                                          FillLoot 之后/发包之前)提供注入时机 ⇒ 做。
//
// ★ 本序位的"提升可读性 / 可维护性"落点
// --------------------------------------------------------------------------------------------------
// (1) 旧核心 `LootOnKilled()`(`PlayerLoot.cpp:81-181`)是 **6 段逐字近似的扫描循环**
//     (装备 / 钥匙环+代币 / 背包 / 随身包 / 银行本体 / 银行袋, 每段 12-14 行、只差槽位区间与
//     ban 闸门), 连同 `GetItemCount()`(`:45-79`)里同型的 4 段计数循环 —— 合计 **10 段重复代码**。
//     收敛为**一个**区间遍历器 `ForEachInventoryItem()`(回调带"位置类别"装备/背包/银行,
//     实现在 `PlayerLoot.cpp` 匿名命名空间)+ 一个统一的闸门判定 `IsLocationAllowed()`,
//     扫描与计数共用同一份区间定义 ⇒
//     "候选判定"与"持有量计数"两处的槽位口径**天然一致**, 不可能再各改各的。
// (2) 旧核心文件级全局 `std::unordered_map<uint32, PlayerLootTemplate> PlayerLootMap`
//     (`PlayerLoot.h:12` 是 extern)收敛为单例**私有成员** `m_templates`(与序位 53 CDK 同款),
//     对外只留语义方法。
// (3) 旧核心 `GetLootInfo(entry, out1, out2, out3, out4)` 的"出参四连"改成返回 `LootConfig`。
// (4) 旧核心的 `#define PLAYER_LOOT_GAMEOBJECT 5` / `..._DURATION_TIME 120` 两个对象式宏
//     改为 `constexpr uint32`(带类型与作用域)。
//
// ★ 已修复的旧核心缺陷(逐条留痕三段式见 `features.txt` 序位 60 节)
// --------------------------------------------------------------------------------------------------
// (a) **候选判定与计数口径不一致**: 旧 `GetItemCount()` 的第一段循环
//     (`PlayerLoot.cpp:49-52`, `EQUIPMENT_SLOT_START..INVENTORY_SLOT_ITEM_END`)把**背包**
//     与装备一起计入, **不受 `banBag` 闸门约束**; 而候选判定(`:109-119`)对背包段**受** banBag。
//     ⇒ `banBag = 1` 的 entry 若死者装备/银行里的持有量低于 `掉落数量`, 旧核心会把
//     "禁止参与掉落"的**背包份数也计进转移量上限**, 并经 `DestroyItemCount` 一并销毁
//     —— 玩家"被禁止掉落"的背包物品照样被拿走。修复: 计数与判定共用同一闸门。
//     影响面: 仅 banBag = 1 且背包里也有该物品时, 转移量可能比旧核心少(不再多拿)。
//     回退: 在 `CountItemsOwned()` 里对"背包"段恢复忽略闸门。
// (b) **银行袋槽位上的"容器袋本身"被当作物品计数/判定**: 旧计数与判定的银行段循环上界都是
//     `BANK_SLOT_BAG_END`(`:68` / `:135`), 该区间把"银行袋槽位上的 Bag 对象本身"也当
//     `Item*` 取出计数(袋子的 entry 若恰好配置为掉落物, 袋子会被算进持有量甚至被销毁)。
//     修复: 银行段拆为"银行本体物品区间" + "银行袋内层循环", 容器本身不再参与。
//     影响面: 仅当运营把**容器袋**配置为掉落物且它放在银行袋槽位时, 计数差 1。
//     回退: 把银行物品段上界改回 `BANK_SLOT_BAG_END`。
//
// ★ 线程
// --------------------------------------------------------------------------------------------------
//   * `Load()`            —— 世界更新线程(`OnLoadCustomDatabaseTable` / `.reload config`);
//   * `OnPvpKill()`       —— **地图线程**(击杀发生在 `Map::Update` 中, MapUpdater 多线程并行);
//   * `InjectChestLoot()` —— 世界线程(开箱走 `CMSG_LOOT` 包分发, `World::UpdateSessions`)。
//   ⇒ `m_templates` / `m_chestLoot` 同时被地图线程与世界线程读写, **必须加锁**(并发红线)。
//      锁类型 `std::mutex`: 三个方法各自整体加锁, 无"加锁方法 -> 另一个加锁方法"的边(= 0 条),
//      不需要递归锁。临界区里的最重操作是遍历一名死者背包(几十次指针 chase), 可接受。
//   ⚠️ `m_chestLoot` 的**惰性清理**: 箱子 120 秒后自灭, 核心不会通知模块 ⇒ 在
//      `InjectChestLoot()` 发现箱子已不存在时顺手摘除该条目(见该函数注释)。
// ==================================================================================================

// 掉落箱: gameobject_template entry(与旧核心 `PLAYER_LOOT_GAMEOBJECT` 逐字一致)。
// ⚠️ 前置条件: 线上库必须存在该 entry 且为可开箱型(旧核心同款依赖, 见 features.txt 序位 60 节)。
constexpr uint32 PLAYER_LOOT_CHEST_ENTRY = 5;

// 掉落箱存活秒数(与旧核心 `PLAYER_LOOT_GAMEOBJECT_DURATION_TIME` 逐字一致)。
constexpr uint32 PLAYER_LOOT_CHEST_DESPAWN_SECONDS = 120;

class PlayerLoot
{
public:
    static PlayerLoot* instance()
    {
        static PlayerLoot instance;
        return &instance;
    }

    // ---- 数据加载 ----
    // 旧 `PlayerLoot::Load()`(`PlayerLoot.cpp:6-27`) —— 世界库 `__玩家掉落`。
    // ⚠️ 重复 `物品ID` 时**先出现者胜**(旧核心用 `map::insert`; 本实现 `emplace` 同语义)。
    void Load();

    // ---- 玩家侧(由 `PlayerLootHooks.cpp` 的脚本类调用) ----
    // 旧 `PlayerLoot::LootOnKilled()`(`PlayerLoot.cpp:81-181`), 由旧 `OnPVPKill` 钩子驱动。
    // ⚠️ 内含 `killer == victim` 守卫 —— 旧核心在**核心内**自伤时提前 `return;`(两条分发路
    //    各有一处 `pl->GetGUID() == killedPlr->GetGUID()` 判定), 新核心的分发点没有该守卫,
    //    必须在业务层复刻, 否则自杀也会触发掉落。
    void OnPvpKill(Player* killer, Player* victim);

    // 旧核心 `OnPVPKill` 的**宠物击杀分发路**的复刻入口(动作 1: 核心把一条路拆成两条钩子,
    // 必须每条都接)。旧核心 Unit.cpp:16874-16899: 击杀者是**宠物/守护者等有主单位**且
    // 主人是玩家、死者是玩家时, 以**主人**当 killer 触发 OnPVPKill; 新核心 `Unit::Kill`
    // 只有直杀一条路(`Unit.cpp:14243`), 宠物击杀玩家落到 `OnPlayerKilledByCreature`
    // (`:14250`, 对**所有**生物击杀者触发) ⇒ 本方法在业务层重建旧判据:
    //   `killer->GetOwner()` 非空 且 主人是玩家 且 主人 != 死者 ⇒ 视为一次 PVP 击杀。
    // (旧核心该分支还调 `UpdateEventKills`/`UpdateEventKilleds` —— 那是 B5 序位 47a
    //  CustomEvent 的 counting 面, 归属那边, 本序位不涉及。)
    void OnPetPvpKill(Creature* killer, Player* victim);

    // 新增的注入点(替代旧核心 `GameObject::LootExtraItems` 的核心内消费, 见文件头)。
    // 旧核心语义等价性论证: 旧核心在 `Player.cpp:9853` 仅当箱子处于 GO_READY(即核心刚做完
    // `loot->clear() + FillLoot()`)时把 `go->LootExtraItems` 拷进 loot 并逐条 AddItem;
    // 本方法在 `OnPlayerBeforeSendLoot`(核心 FillLoot 之后、发包之前)触发, 并以
    // `getLootState() == GO_READY` 复刻同一判据 ⇒ 注入次数、时机与旧核心逐位对齐。
    void InjectChestLoot(Player* looter, ObjectGuid chestGuid, Loot* loot);

private:
    PlayerLoot() = default;
    ~PlayerLoot() = default;
    PlayerLoot(PlayerLoot const&) = delete;
    PlayerLoot& operator=(PlayerLoot const&) = delete;

    // 单条 `__玩家掉落` 配置(旧 `PlayerLootTemplate`, `PlayerLoot.h:4-10`)。
    struct LootConfig
    {
        uint32 lootCount;   // 掉落数量: 单次转移的数量上限
        float chance;       // 掉落几率: 百分数(旧核心判据 roll_chance_f)
        bool banBank;       // 是否禁止银行掉落: 银行里的该物品不参与
        bool banBag;        // 是否禁止背包掉落: 背包/随身包/钥匙环里的该物品不参与
    };

    // 旧 `PlayerLoot::GetLootInfo()`(`PlayerLoot.cpp:29-43`)的语义拆开后的两部分:
    // 查配置(本方法)与掷点(调用方 `OnPvpKill` 内联)。
    LootConfig const* FindConfig(uint32 itemEntry) const;

    // 旧 `PlayerLoot::GetItemCount()`(`PlayerLoot.cpp:45-79`)。
    // 口径修正见文件头缺陷 (a)/(b)。
    uint32 CountItemsOwned(Player const* victim, uint32 itemEntry, LootConfig const& config) const;

    // 见文件头 (1): 六段扫描收敛成的统一遍历器。
    std::unordered_map<uint32, LootConfig> m_templates;   // 物品ID -> 配置(旧全局 PlayerLootMap)

    // 掉落箱(箱子 GUID) -> 该箱承载的 {物品ID -> 转移数量}。替代旧核心 `GameObject::LootExtraItems`。
    std::unordered_map<ObjectGuid, std::unordered_map<uint32, uint32>> m_chestLoot;

    // 见文件头"★ 线程": 三入口跨线程 ⇒ 必须加锁。
    mutable std::mutex m_mutex;
};

#define sPlayerLoot PlayerLoot::instance()

#endif // MODZH_PVP_PLAYERLOOT_H__
