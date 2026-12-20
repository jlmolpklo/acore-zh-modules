// ==================================================================================================
// mod-zh-pvp / B7 · 序位 60 PlayerLoot(PVP 掉落) —— 业务层实现
//
// 旧核心: `Custom/PlayerLoot/PlayerLoot.{h,cpp}`(198 行) + 三处核心内消费
// (`GameObject.h:795` 字段 / `Player.cpp:9853` 开箱拷贝 / `LootMgr.cpp:480-487` FillLoot 注入)。
// 旧侵入面 -> 新落点的完整对照见 `PlayerLoot.h` 文件头; 本文件只补**实现级**的决策。
//
// ★ 旧 `LootOnKilled()` 的执行顺序(逐段保序)
// --------------------------------------------------------------------------------------------------
//   旧核心分两阶段: ① 六段扫描(边扫边掷点)登记候选 entry; ② **召唤箱子成功之后**才逐 entry
//   计数、销毁、装箱 —— 召唤失败时**一件都不销毁**(旧核心 `PlayerLoot.cpp:164` 的 if 结构,
//   销毁逻辑在 if 体内)。本实现保持同一顺序与同一失败语义(见 `OnPvpKill` 内注)。
//
// ★ 掷点语义(逐字保留)
// --------------------------------------------------------------------------------------------------
//   旧核心 `GetLootInfo()` 把 `roll_chance_f(chance)` 与查配置捆绑: 同一 entry 的**每个候选物品**
//   都会各掷一次点, 直到某次命中才登记(其后同 entry 物品因"已登记"跳过)。
//   ⇒ entry 的综合命中率 = 1-(1-几率)^该位置类别内物品数 —— 这不是缺陷而是旧线上行为,
//   逐字保留(见 `OnPvpKill` 内注)。
// ==================================================================================================

#include "PlayerLoot.h"

#include "Bag.h"
#include "GameObject.h"
#include "Item.h"
#include "LootMgr.h"
#include "Map.h"
#include "Player.h"
#include "Random.h"

#include <algorithm>

namespace
{

// 位置类别: 闸门判据按"位置类别"而不是按具体槽位区间 —— 与旧核心一致
// (旧核心对"钥匙环/背包/随身包"统一用 banBag, 对"银行本体/银行袋"统一用 banBank,
//  装备段不受任何闸门约束, 见 `PlayerLoot.cpp:85-159` 的六段循环)。
enum class LootLocation : uint8
{
    Equipment,  // 装备栏(不受任何 ban 闸门约束)
    Bag,        // 背包 / 随身包 / 钥匙环 / 代币(受 banBag)
    Bank        // 银行本体 / 银行袋(受 banBank)
};

// 旧核心 `GetLootInfo()` 返回的 banBag/banBank 与"该物品所在位置"的判据, 收敛成一个谓词。
bool IsLocationAllowed(LootLocation location, bool banBag, bool banBank)
{
    switch (location)
    {
        case LootLocation::Equipment:
            return true;
        case LootLocation::Bag:
            return !banBag;
        case LootLocation::Bank:
            return !banBank;
    }

    return false;
}

// 文件头 (1) 的统一遍历器: 把旧核心散在 `LootOnKilled()`(6 段)与 `GetItemCount()`(4 段)里的
// 十段槽位循环收敛到这一处。回调签名 `(Item const*, LootLocation)`。
//
// 区间与旧核心逐条对齐(`PlayerLoot.cpp:85-159` / `:45-76`):
//   装备     EQUIPMENT_SLOT_START      .. EQUIPMENT_SLOT_END       -> Equipment
//   背包     INVENTORY_SLOT_ITEM_START .. INVENTORY_SLOT_ITEM_END  -> Bag
//   钥匙环   KEYRING_SLOT_START        .. CURRENCYTOKEN_SLOT_END   -> Bag
//   随身包   INVENTORY_SLOT_BAG_START  .. INVENTORY_SLOT_BAG_END   -> Bag(内层按袋容量)
//   银行本体 BANK_SLOT_ITEM_START      .. BANK_SLOT_ITEM_END       -> Bank
//   银行袋   BANK_SLOT_BAG_START       .. BANK_SLOT_BAG_END        -> Bank(内层按袋容量)
// ⚠️ 与旧核心的**两处刻意差异**(均为已修复缺陷, 见 `PlayerLoot.h` 文件头 (a)/(b)):
//   * 银行本体段上界是 `BANK_SLOT_ITEM_END` 而非旧核心的 `BANK_SLOT_BAG_END`
//     —— 旧上界会把"银行袋槽位上的容器袋本身"当物品取出来;
//   * 背包段在计数侧也受 banBag 约束(旧计数侧不受) —— 由调用侧统一走 IsLocationAllowed 达成。
template <typename F>
void ForEachInventoryItem(Player const* victim, F&& onItem)
{
    // 装备栏(旧核心候选扫描的第一段; 计数时也在同一段)。
    for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
        if (Item const* item = victim->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            onItem(item, LootLocation::Equipment);

    // 背包主区。
    for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
        if (Item const* item = victim->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            onItem(item, LootLocation::Bag);

    // 钥匙环 + 货币代币页。
    for (uint8 i = KEYRING_SLOT_START; i < CURRENCYTOKEN_SLOT_END; ++i)
        if (Item const* item = victim->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            onItem(item, LootLocation::Bag);

    // 随身包(袋子内部)。
    for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
        if (Bag const* bag = victim->GetBagByPos(i))
            for (uint32 j = 0; j < bag->GetBagSize(); ++j)
                if (Item const* item = victim->GetItemByPos(i, j))
                    onItem(item, LootLocation::Bag);

    // 银行本体(见上注: 上界刻意用 BANK_SLOT_ITEM_END)。
    for (uint8 i = BANK_SLOT_ITEM_START; i < BANK_SLOT_ITEM_END; ++i)
        if (Item const* item = victim->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            onItem(item, LootLocation::Bank);

    // 银行袋(袋子内部)。
    for (uint8 i = BANK_SLOT_BAG_START; i < BANK_SLOT_BAG_END; ++i)
        if (Bag const* bag = victim->GetBagByPos(i))
            for (uint32 j = 0; j < bag->GetBagSize(); ++j)
                if (Item const* item = victim->GetItemByPos(i, j))
                    onItem(item, LootLocation::Bank);
}

} // namespace

// 旧 `PlayerLoot::Load()`(`PlayerLoot.cpp:6-27`)。
// ⚠️ 双分支只按中文名读写: 旧核心 `CONFIG_ZHCN_DB` 的中文分支 `__玩家掉落` 就是线上真实表名
//    (与 B2-B6 各序位同款判据), 英文分支 `_pvp_killed_loot` 不迁移。
void PlayerLoot::Load()
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_templates.clear();

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `物品ID`,`掉落数量`,`掉落几率`,`是否禁止银行掉落`,`是否禁止背包掉落`"
            " FROM `__玩家掉落`"))
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 const entry = fields[0].Get<uint32>();
            LootConfig config;
            config.lootCount = fields[1].Get<uint32>();
            config.chance    = fields[2].Get<float>();
            config.banBank   = fields[3].Get<bool>();
            config.banBag    = fields[4].Get<bool>();

            // 旧核心 `PlayerLootMap.insert(std::make_pair(entry, Temp))`: 重复 entry 先到先得,
            // `emplace` 对已存在的 key 不覆盖 ⇒ 同语义。
            m_templates.emplace(entry, config);
        } while (result->NextRow());
    }
}

// 旧 `PlayerLoot::GetLootInfo()`(`PlayerLoot.cpp:29-43`)的查配置半边。
// 旧版"出参四连"(lootCount/banBag/banBank + bool)拆为"查配置 + 掷点"两步: 掷点挪到调用侧,
// 因为旧掷点其实发生在"每个候选物品"上而配置是按 entry 的(见 `OnPvpKill` 内注)。
PlayerLoot::LootConfig const* PlayerLoot::FindConfig(uint32 itemEntry) const
{
    auto const itr = m_templates.find(itemEntry);
    return itr != m_templates.end() ? &itr->second : nullptr;
}

// 旧 `PlayerLoot::GetItemCount()`(`PlayerLoot.cpp:45-79`)。
// 与旧版的两处口径差异(均为已修复缺陷)见 `PlayerLoot.h` 文件头 (a)/(b)。
uint32 PlayerLoot::CountItemsOwned(Player const* victim, uint32 itemEntry, LootConfig const& config) const
{
    uint32 count = 0;

    ForEachInventoryItem(victim, [&](Item const* item, LootLocation location)
    {
        if (item->GetEntry() == itemEntry
            && IsLocationAllowed(location, config.banBag, config.banBank))
        {
            count += item->GetCount();
        }
    });

    return count;
}

// 旧 `PlayerLoot::LootOnKilled()`(`PlayerLoot.cpp:81-181`)。
void PlayerLoot::OnPvpKill(Player* killer, Player* victim)
{
    if (!killer || !victim)
        return;

    // 旧核心的自伤守卫(旧 Unit.cpp 两条分发路各有一处 `GetGUID()` 相等即 `return;`)。
    // ⚠️ 新核心的分发点没有该守卫 ⇒ 必须在业务层复刻, 否则自杀也会触发掉落。
    if (killer == victim)
        return;

    std::lock_guard<std::mutex> guard(m_mutex);

    // ---- 阶段 ①: 扫描 + 掷点, 登记候选 entry(旧核心 `:83-159` 的六段循环) ----
    // ⚠️ 掷点语义逐字保留: 旧核心对同一 entry 的每个候选物品各掷一次 `roll_chance_f`,
    //    首次命中才登记(其后同 entry 物品因"已登记"短路) —— 见文件头"★ 掷点语义"。
    // ⚠️ 闸门按"该物品所在位置 + 该 entry 的配置"逐物品判定(旧核心各段循环内判定同款):
    //    装备恒可候选; 背包/随身包/钥匙环受 banBag; 银行本体/银行袋受 banBank。
    std::unordered_map<uint32, LootConfig const*> candidates;

    ForEachInventoryItem(victim, [&](Item const* item, LootLocation location)
    {
        uint32 const entry = item->GetEntry();

        if (candidates.contains(entry))                     // 旧核心: 已登记的 entry 不再掷点
            return;

        LootConfig const* config = FindConfig(entry);
        if (!config)
            return;

        if (!IsLocationAllowed(location, config->banBag, config->banBank))
            return;

        if (!roll_chance_f(config->chance))
            return;

        candidates.emplace(entry, config);
    });

    if (candidates.empty())
        return;

    // ---- 阶段 ②: 召唤箱子; **召唤成功之后**才销毁/装箱(旧核心 `:161-180` 的结构) ----
    // 旧核心坐标: 死者位置、朝向 0(逐字保留); entry 与存活时间见 PlayerLoot.h 常量。
    GameObject* chest = killer->GetMap()->SummonGameObject(PLAYER_LOOT_CHEST_ENTRY,
        victim->GetPositionX(), victim->GetPositionY(), victim->GetPositionZ(), 0.0f,
        0.0f, 0.0f, 0.0f, 0.0f, PLAYER_LOOT_CHEST_DESPAWN_SECONDS);

    if (!chest)
    {
        // 旧核心召唤失败时**一件都不销毁**(销毁逻辑在 `if (chest)` 体内), 逐字保留 ——
        // 否则会出现"物品被拿走却无处可捡"的玩家资产丢失。
        LOG_DEBUG("module.zh_pvp", "PlayerLoot: 掉落箱(entry {})召唤失败, 跳过本次 PVP 掉落。",
            PLAYER_LOOT_CHEST_ENTRY);
        return;
    }

    std::unordered_map<uint32, uint32> chestItems;

    for (auto const& [entry, config] : candidates)
    {
        // 旧核心 `:173-174`: 转移量 = min(死者持有量, 配置上限)。
        uint32 const owned    = CountItemsOwned(victim, entry, *config);
        uint32 const transfer = std::min(owned, config->lootCount);

        // 旧核心 `:175`: 先销毁再装箱(销毁数量即装箱数量)。
        // ⚠️ 新核心 `DestroyItemCount` 的数量形参按值传递(旧核心按引用), 无需再备份实参。
        victim->DestroyItemCount(entry, transfer, true);

        if (transfer > 0)
            chestItems.emplace(entry, transfer);
    }

    // 替代旧核心 `chest->LootExtraItems = LootExtraItems;`(`:179`) —— 核心字段改模块自管。
    if (!chestItems.empty())
        m_chestLoot[chest->GetGUID()] = std::move(chestItems);
}

// 旧核心 `OnPVPKill` 宠物击杀分发路的复刻入口(判据见 `PlayerLoot.h` 的 OnPetPvpKill 注释)。
// 旧 `Unit.cpp:16879-16899`: 击杀者是有主单位 + 主人是玩家 + 死者是玩家 + 主人 != 死者
// ⇒ 以主人当 killer 触发 OnPVPKill。四个条件逐字重建 —— 少一个就是"功能扩大"
// (所有野怪击杀玩家都会被误当 PVP)。
void PlayerLoot::OnPetPvpKill(Creature* killer, Player* victim)
{
    if (!killer || !victim)
        return;

    Unit* owner = killer->GetOwner();
    if (!owner)
        return;

    Player* ownerPlayer = owner->ToPlayer();
    if (!ownerPlayer || ownerPlayer == victim)
        return;

    OnPvpKill(ownerPlayer, victim);
}

// 替代旧核心两处内部消费: `Player.cpp:9853`(拷贝) + `LootMgr.cpp:480-487`(逐条 AddItem)。
// 旧核心等价判据"仅 GO_READY 时注入"的论证见 `PlayerLoot.h` 的 InjectChestLoot 注释。
void PlayerLoot::InjectChestLoot(Player* looter, ObjectGuid chestGuid, Loot* loot)
{
    if (!looter || !loot)
        return;

    std::lock_guard<std::mutex> guard(m_mutex);

    auto const itr = m_chestLoot.find(chestGuid);
    if (itr == m_chestLoot.end())
        return;

    GameObject* chest = looter->GetMap()->GetGameObject(chestGuid);
    if (!chest)
    {
        // 惰性清理: 箱子存活 120 秒后自灭, 核心不会通知模块 ⇒ 首个发现"箱子已不在"的
        // 开箱请求顺手摘除条目, 避免 m_chestLoot 随时间无界增长。
        m_chestLoot.erase(itr);
        return;
    }

    // 旧核心 `Player.cpp:9853` 的拷贝位于 `if (go->getLootState() == GO_READY)` 分支内 ——
    // 即只在核心刚做完 `loot->clear() + FillLoot()` 的那一次注入; 半途关窗重开
    // (状态已是 GO_ACTIVATED, 走"续拾"路径)不注入, 与旧核心一致。
    if (chest->getLootState() != GO_READY)
        return;

    for (auto const& [entry, count] : itr->second)
    {
        // 与旧核心 `LootMgr.cpp:480-487` 同参: (物品, 0 引用, 100% 几率, 非任务物,
        // LOOT_MODE_DEFAULT, 0 组, mincount = maxcount = 数量) ⇒ AddItem 内部不再掷点。
        //
        // ⚠️ 新核心 `LootStoreItem::maxcount` 收窄为 uint8(旧核心是 int32) ⇒ 数量 > 255 时
        //    直接传会静默截断。按 255 一段拆分等价注入: AddItem 对 mincount == maxcount 是
        //    确定性的(urand 退化为常量), 且本来就会按堆叠上限拆成多个 LootItem ——
        //    拆分只是把这个拆分提前到了构造参数上, 客户端可见结果一致。
        uint32 remaining = count;

        while (remaining > 0)
        {
            uint32 const chunk = std::min<uint32>(remaining, 255);
            loot->AddItem(LootStoreItem(entry, 0, 100.0f, false, LOOT_MODE_DEFAULT, 0, chunk, chunk));
            remaining -= chunk;
        }
    }
}
