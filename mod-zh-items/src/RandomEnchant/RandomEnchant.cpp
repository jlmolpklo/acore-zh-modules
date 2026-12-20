#include "RandomEnchant.h"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "DBCStores.h"
#include "DBCStructure.h"
#include "DatabaseEnv.h"
#include "DisableMgr.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "Player.h"
#include "Random.h"
#include "ScriptMgr.h"
#include "SpellAuras.h"
#include "SpellScript.h"
#include "Switch.h"
#include "Unit.h"

#include "ItemMod.h"
#include "NoPatchItem.h"

// ==================================================================================================
// 随机附魔 / 附魔提取与覆盖 (RandomEnchant) —— 序位 19
// 数据表与旧行为说明见 RandomEnchant.h 顶部。
//
// 与旧核心的接口替换(语义不变):
//   WorldDatabase.PQuery(...)                     -> WorldDatabase.Query(...)
//   fields[i].GetUInt32() / GetBool() / GetString() -> fields[i].Get<uint32>() / Get<bool>() ...
//   atoi(sSwitch->GetFlagByIndex(T, i).c_str())   -> sSwitch->GetValueByIndex(T, i)
//     (B0 的 Switch::GetValueByIndex 就是 atoi(GetFlagByIndex(...).c_str()), 完全等价)
//   PlayerScript::OnUpdateZone                    -> PlayerScript::OnPlayerUpdateZone
//   SpellScriptLoader 子类 + GetSpellScript()     -> RegisterSpellScript(类名) 直接注册 SpellScript
//
// 修掉的一处旧核心内存越界(见 EnchantSpellDisable 内注释):
//   遍历 SpellItemEnchantmentEntry 的数组时, 旧核心用了 MAX_ITEM_ENCHANTMENT_EFFECTS(=5),
//   而该结构体的 type/amount/spellid 长度是 MAX_SPELL_ITEM_ENCHANTMENT_EFFECTS(=3)。
// ==================================================================================================

// ==================================================================================================
// ★★ 2026-09-28: 两张配置表 —— RCU-lite 双缓冲("原子换指针 + 旧表永不释放")
//
//   原实现: 本文件顶层的两个 `extern` 裸全局(`RandomEnchantVec` / `ExtractEnchantMap`,
//   声明在 RandomEnchant.h), **无锁**。其安全前提是"只有一个装载阶段, 且它在所有地图线程
//   起来之前"; 本序位补回 `OnAfterConfigLoad(bool reload)` 后该前提失效:
//     * 写者: `Load()`(世界更新线程, `.reload config` 时可在地图线程运行期跑)
//     * 读者: **地图线程**的施法路径 —— `ExtractEnchantMap` 的 3 个读者都在
//       `SpellScript::CheckCast`(`spell_extract_enchant` / `spell_extract_enchant_all` /
//       `spell_override_enchant`), 而 `RandomEnchantVec` 的读者在 `Enchant()` ←
//       `spell_random_enchant::CheckCast`。施法在 `Spell::prepare()` 里跑, 由地图线程驱动。
//   ⇒ 运行期 `clear()` = 在别的线程遍历/查找时销毁容器 = **UB**。
//
//   ★ 为什么用双缓冲而不是加锁: 读者在**每次施法**上(高频), 持锁会把地图线程串起来;
//     双缓冲让读者只做一次 `acquire` load ⇒ **零阻塞**。
//   ★ 旧表进"墓地"**永不释放** —— 理由同 combat 各序位(读者可能持有表内引用/迭代器跨越 swap)。
//   ★ 两张表**都**转双缓冲, 尽管 `RandomEnchantVec` 当前恒为空(见 RandomEnchant.h 的"旧行为说明"):
//     它们由同一个 `Load()` 装载、被同一批施法路径读, 保持成对可避免"一张原子、一张裸全局"的
//     混乱写法; 且日后按 .h 里写的"启用方式"打开被注释的查询时, 重载**自动**是安全的。
//   ★ 两张表的读者**全部在本文件内** ⇒ 走局部名遮蔽即可, 无需类静态访问器。
// ==================================================================================================
namespace
{
    using RandomEnchantTable = std::vector<RandomEnchantTemplate>;
    using ExtractEnchantTable = std::unordered_map<uint32, ExtractEnchantTemplate>;

    std::atomic<RandomEnchantTable*>                  g_randomEnchantTable{ nullptr };
    std::atomic<ExtractEnchantTable*>                 g_extractEnchantTable{ nullptr };
    std::vector<std::unique_ptr<RandomEnchantTable>>  g_randomEnchantGraveyard;   // ★ 旧表永不释放
    std::vector<std::unique_ptr<ExtractEnchantTable>> g_extractEnchantGraveyard;  // ★ 旧表永不释放
    std::mutex                                        g_randomEnchantLoadMutex;   // 只串行化 Load() 自身
    RandomEnchantTable const                          g_randomEnchantEmpty;       // 兜底(尚未装载时)
    ExtractEnchantTable const                         g_extractEnchantEmpty;      // 兜底(尚未装载时)

    // 取当前表引用。**每个函数只取一次**并存入局部名(原裸全局的替身) ——
    // 否则 `find()` 与 `end()` 可能来自**不同**的表(swap 恰好发生在两次取值之间)。
    RandomEnchantTable const& RandomEnchantTableRef()
    {
        RandomEnchantTable const* table = g_randomEnchantTable.load(std::memory_order_acquire);
        return table ? *table : g_randomEnchantEmpty;
    }

    ExtractEnchantTable const& ExtractEnchantTableRef()
    {
        ExtractEnchantTable const* table = g_extractEnchantTable.load(std::memory_order_acquire);
        return table ? *table : g_extractEnchantEmpty;
    }
}

// ==================================================================================================
// 数据加载
// ==================================================================================================
void RandomEnchant::Load()
{
    // ★ 2026-09-28: 本函数现已可在运行期重跑(补回了 `OnAfterConfigLoad(bool reload)` 钩子),
    //   故改为"**先在私有表上填满 → 最后一步原子发布**" —— 不再就地 `clear()` 旧表。
    //   好处之一: 重载期间地图线程读到的是**上一版完整配置**, 而不是"空表窗口"
    //   (空表窗口在本序位是**可感知的**: `ExtractEnchantMap` 一空, 提取/覆盖附魔的 3 个法术
    //    就会从"可用"变成恒返回 SPELL_FAILED_BAD_TARGETS)。
    std::lock_guard<std::mutex> guard(g_randomEnchantLoadMutex);

    auto randomEnchant = std::make_unique<RandomEnchantTable>();
    auto extractEnchant = std::make_unique<ExtractEnchantTable>();

    // 旧核心此处的 `_random_enchant` 查询被整段注释掉, RandomEnchantVec 因此恒为空。
    // 忠实保留该状态: 一旦在此加载, spell_random_enchant 会从"必然失败"变成"可能成功",
    // 属于对玩家可感知行为的改变。启用方式见 RandomEnchant.h 顶部说明。
    // (⇒ 本表当前恒为空表; 转双缓冲只为与 ExtractEnchantMap 成对 + 为将来启用兜底, 见文件头。)

    if (QueryResult result = WorldDatabase.Query(
            "SELECT 物品ID, 是否可以提取附魔, 是否可以覆盖附魔 FROM _物品_附魔提取与覆盖"))
    {
        do
        {
            Field* fields = result->Fetch();
            ExtractEnchantTemplate temp;
            temp.CanExtract = fields[1].Get<bool>();
            temp.CanEnchant = fields[2].Get<bool>();
            extractEnchant->insert(std::make_pair(fields[0].Get<uint32>(), temp));
        } while (result->NextRow());
    }

    uint32 const extractCount = uint32(extractEnchant->size());

    // ★ `store(release)` 必须是最后一步, 且**先填满再发布** —— 发布后该表即不可变(读者只 acquire load)。
    g_randomEnchantTable.store(randomEnchant.get(), std::memory_order_release);
    g_randomEnchantGraveyard.emplace_back(std::move(randomEnchant));    // 交给墓地, 永不释放
    g_extractEnchantTable.store(extractEnchant.get(), std::memory_order_release);
    g_extractEnchantGraveyard.emplace_back(std::move(extractEnchant));  // 交给墓地, 永不释放

    LOG_INFO("module.zhitems",
        "RandomEnchant: 附魔提取与覆盖已装载 {} 条 (随机附魔表恒空, 见 .h 说明).", extractCount);
}

// ==================================================================================================
// 旧核心死代码: OnCreate 全仓无调用点, 保留签名以备日后启用
// ==================================================================================================
void RandomEnchant::OnCreate(Item* item)
{
    if (item->GetTemplate()->Class != ITEM_CLASS_WEAPON && item->GetTemplate()->Class != ITEM_CLASS_ARMOR)
        return;

    if (sSpellItemEnchantmentStore.LookupEntry(ON_CREATE_ENCHANT_ID))
        item->SetEnchantment(PROP_ENCHANTMENT_SLOT_4, ON_CREATE_ENCHANT_ID, 0, 0);
}

bool RandomEnchant::Enchant(Player* owner, Item* castItem, Item* targetItem)
{
    if (targetItem->GetOwner() != owner)
        return false;

    if (ON_CREATE_ENCHANT_ID != targetItem->GetEnchantmentId(PROP_ENCHANTMENT_SLOT_4))
        return false;

    // ★ 热重载(2026-09-28): 表已收为匿名命名空间的双缓冲 ⇒ 走局部名遮蔽, **只取一次**引用。
    //   读者无锁 ⇒ 不把地图线程串起来(本函数在施法路径上, 由地图线程驱动)。
    RandomEnchantTable const& RandomEnchantVec = RandomEnchantTableRef();

    if (RandomEnchantVec.empty())
        return false;

    std::vector<uint32> vec;
    for (RandomEnchantTemplate const& randomEnchant : RandomEnchantVec)
    {
        if (castItem->GetEntry() != randomEnchant.entry)
            continue;

        if (sSpellItemEnchantmentStore.LookupEntry(randomEnchant.enchantId))
            vec.push_back(randomEnchant.enchantId);
    }

    if (vec.empty())
        return false;

    owner->ApplyEnchantment(targetItem, PROP_ENCHANTMENT_SLOT_4, false);
    targetItem->SetEnchantment(PROP_ENCHANTMENT_SLOT_4, vec[urand(0, vec.size() - 1)], 0, 0);
    owner->ApplyEnchantment(targetItem, PROP_ENCHANTMENT_SLOT_4, true);

    return true;
}

// ==================================================================================================
// 附魔卷轴的物品 ID 取自 __通用配置 (ST_ENCHANT_SCROLL), 索引 1=单条覆盖卷轴, 2=全部覆盖卷轴
// ==================================================================================================
namespace
{
    uint32 GetEnchantScrollItemId(uint32 index)
    {
        return uint32(sSwitch->GetValueByIndex(ST_ENCHANT_SCROLL, index));
    }

    // 收集物品上所有"有效"的附魔 ID (槽位 PROP_ENCHANTMENT_SLOT_0 .. MAX_ENCHANTMENT_SLOT-1)
    void CollectEnchantIds(Item* item, std::vector<uint32>& enchantIdVec)
    {
        for (uint8 i = PROP_ENCHANTMENT_SLOT_0; i < MAX_ENCHANTMENT_SLOT; ++i)
        {
            uint32 enchantId = item->GetEnchantmentId(EnchantmentSlot(i));
            if (sSpellItemEnchantmentStore.LookupEntry(enchantId))
                enchantIdVec.push_back(enchantId);
        }
    }
}

// ==================================================================================================
// 随机附魔: 把随机附魔词条上的附魔写到目标物品
// RandomEnchantVec 恒为空 ⇒ 当前恒返回 SPELL_FAILED_BAD_TARGETS, 与旧核心一致
// ==================================================================================================
class spell_random_enchant : public SpellScript
{
    PrepareSpellScript(spell_random_enchant);

    SpellCastResult CheckCast()
    {
        Player* owner = GetCaster()->ToPlayer();
        Item* targetItem = GetExplTargetItem();
        Item* castItem = GetCastItem();

        if (!owner || !targetItem || !castItem)
            return SPELL_FAILED_BAD_TARGETS;

        if (!sRandomEnchant->Enchant(owner, castItem, targetItem))
            return SPELL_FAILED_BAD_TARGETS;

        return SPELL_CAST_OK;
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_random_enchant::CheckCast);
    }
};

// ==================================================================================================
// 提取附魔(单条): 从目标物品随机抽一条附魔, 生成一张带该附魔的卷轴, 目标物品销毁
// ==================================================================================================
class spell_extract_enchant : public SpellScript
{
    PrepareSpellScript(spell_extract_enchant);

    SpellCastResult CheckCast()
    {
        Player* owner = GetCaster()->ToPlayer();
        Item* targetItem = GetExplTargetItem();
        Item* castItem = GetCastItem();

        if (!owner || !targetItem || !castItem)
            return SPELL_FAILED_BAD_TARGETS;

        uint32 scrollItemId = GetEnchantScrollItemId(1);
        if (targetItem->GetEntry() == scrollItemId)
            return SPELL_FAILED_BAD_TARGETS;

        // ★ 热重载(2026-09-28): 双缓冲 + 局部名遮蔽, **只取一次**引用(否则 find/end 可能来自不同表)
        ExtractEnchantTable const& ExtractEnchantMap = ExtractEnchantTableRef();

        auto itr = ExtractEnchantMap.find(targetItem->GetEntry());
        if (itr == ExtractEnchantMap.end())
            return SPELL_FAILED_BAD_TARGETS;

        if (!itr->second.CanExtract)
            return SPELL_FAILED_BAD_TARGETS;

        std::vector<uint32> enchantIdVec;
        CollectEnchantIds(targetItem, enchantIdVec);

        if (enchantIdVec.empty())
            return SPELL_FAILED_BAD_TARGETS;

        uint32 enchantId = enchantIdVec[urand(0, enchantIdVec.size() - 1)];

        if (Item* item = sItemMod->AddItem(owner, scrollItemId, 1))
            item->SetEnchantment(PROP_ENCHANTMENT_SLOT_0, enchantId, 0, 0);
        else
            return SPELL_FAILED_ITEM_NOT_READY;

        owner->DestroyItem(targetItem->GetBagSlot(), targetItem->GetSlot(), true);

        return SPELL_CAST_OK;
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_extract_enchant::CheckCast);
    }
};

// ==================================================================================================
// 提取附魔(全部): 把目标物品的全部附魔依次搬到一张卷轴上, 目标物品销毁
// ==================================================================================================
class spell_extract_enchant_all : public SpellScript
{
    PrepareSpellScript(spell_extract_enchant_all);

    SpellCastResult CheckCast()
    {
        Player* owner = GetCaster()->ToPlayer();
        Item* targetItem = GetExplTargetItem();
        Item* castItem = GetCastItem();

        if (!owner || !targetItem || !castItem)
            return SPELL_FAILED_BAD_TARGETS;

        uint32 scrollItemId = GetEnchantScrollItemId(2);
        if (targetItem->GetEntry() == scrollItemId)
            return SPELL_FAILED_BAD_TARGETS;

        // ★ 热重载(2026-09-28): 双缓冲 + 局部名遮蔽, **只取一次**引用(否则 find/end 可能来自不同表)
        ExtractEnchantTable const& ExtractEnchantMap = ExtractEnchantTableRef();

        auto itr = ExtractEnchantMap.find(targetItem->GetEntry());
        if (itr == ExtractEnchantMap.end())
            return SPELL_FAILED_BAD_TARGETS;

        if (!itr->second.CanExtract)
            return SPELL_FAILED_BAD_TARGETS;

        std::vector<uint32> enchantIdVec;
        CollectEnchantIds(targetItem, enchantIdVec);

        if (enchantIdVec.empty())
            return SPELL_FAILED_BAD_TARGETS;

        if (Item* item = sItemMod->AddItem(owner, scrollItemId, 1))
        {
            // enchantIdVec 最多 MAX_ENCHANTMENT_SLOT - PROP_ENCHANTMENT_SLOT_0 (=5) 条,
            // 卷轴槽位同样是 PROP_ENCHANTMENT_SLOT_0 .. MAX_ENCHANTMENT_SLOT-1, 不会越界。
            for (uint32 i = 0; i < enchantIdVec.size(); ++i)
                item->SetEnchantment(EnchantmentSlot(PROP_ENCHANTMENT_SLOT_0 + i), enchantIdVec[i], 0, 0);
        }
        else
            return SPELL_FAILED_ITEM_NOT_READY;

        owner->DestroyItem(targetItem->GetBagSlot(), targetItem->GetSlot(), true);

        return SPELL_CAST_OK;
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_extract_enchant_all::CheckCast);
    }
};

// ==================================================================================================
// 覆盖附魔: 把卷轴上的附魔盖到目标物品上
//   单条卷轴(ST_ENCHANT_SCROLL,1): 随机挑一个已有附魔位覆盖
//   全部卷轴(ST_ENCHANT_SCROLL,2): 清空目标全部附魔位后整批写入
// ==================================================================================================
class spell_override_enchant : public SpellScript
{
    PrepareSpellScript(spell_override_enchant);

    SpellCastResult CheckCast()
    {
        Player* owner = GetCaster()->ToPlayer();
        Item* targetItem = GetExplTargetItem();
        Item* castItem = GetCastItem();

        if (!owner || !targetItem || !castItem)
            return SPELL_FAILED_BAD_TARGETS;

        // ★ 热重载(2026-09-28): 双缓冲 + 局部名遮蔽, **只取一次**引用(否则 find/end 可能来自不同表)
        ExtractEnchantTable const& ExtractEnchantMap = ExtractEnchantTableRef();

        auto itr = ExtractEnchantMap.find(targetItem->GetEntry());
        if (itr == ExtractEnchantMap.end())
            return SPELL_FAILED_BAD_TARGETS;

        if (!itr->second.CanEnchant)
            return SPELL_FAILED_BAD_TARGETS;

        // 卷轴(来源)上的附魔
        std::vector<uint32> enchantIdVec;
        CollectEnchantIds(castItem, enchantIdVec);

        if (enchantIdVec.empty())
            return SPELL_FAILED_ITEM_NOT_READY;

        // 目标物品上"已被占用"的附魔位
        std::vector<uint8> slotVec;
        for (uint8 i = PROP_ENCHANTMENT_SLOT_0; i < MAX_ENCHANTMENT_SLOT; ++i)
            if (sSpellItemEnchantmentStore.LookupEntry(targetItem->GetEnchantmentId(EnchantmentSlot(i))))
                slotVec.push_back(i);

        if (slotVec.empty())
            return SPELL_FAILED_ITEM_NOT_READY;

        owner->ApplyEnchantment(targetItem, false);

        if (castItem->GetEntry() == GetEnchantScrollItemId(1))
        {
            // 一条属性, 随机覆盖
            uint8 slot = slotVec[urand(0, slotVec.size() - 1)];
            targetItem->SetEnchantment(EnchantmentSlot(slot), enchantIdVec[0], 0, 0);
        }

        if (castItem->GetEntry() == GetEnchantScrollItemId(2))
        {
            // 全部属性, 全部覆盖
            for (uint8 i = PROP_ENCHANTMENT_SLOT_0; i < MAX_ENCHANTMENT_SLOT; ++i)
                targetItem->SetEnchantment(EnchantmentSlot(i), 0, 0, 0);

            // enchantIdVec 与 slotVec 同源, 长度上限一致(5), 不会越界。
            for (uint32 i = 0; i < enchantIdVec.size(); ++i)
                targetItem->SetEnchantment(EnchantmentSlot(i + PROP_ENCHANTMENT_SLOT_0), enchantIdVec[i], 0, 0);
        }

        owner->ApplyEnchantment(targetItem, true);
        return SPELL_CAST_OK;
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_override_enchant::CheckCast);
    }
};

// ==================================================================================================
// 刷新自带附魔: 清掉目标物品已有的自带附魔位, 再按 _物品_自带附魔 / _模板_附魔组 重掷一遍
// ==================================================================================================
class spell_refresh_create_enchant : public SpellScript
{
    PrepareSpellScript(spell_refresh_create_enchant);

    SpellCastResult CheckCast()
    {
        Player* owner = GetCaster()->ToPlayer();
        Item* targetItem = GetExplTargetItem();
        Item* castItem = GetCastItem();

        if (!owner || !targetItem || !castItem)
            return SPELL_FAILED_BAD_TARGETS;

        // ★ 局部名遮蔽(批 2): `CreateEnchantVec` 已改为 RCU-lite 双缓冲(见 ItemMod.cpp),
        //   走公开访问器。本函数内下方**两处**读同一张表 ⇒ 只在此取一次引用。
        auto const& CreateEnchantVec = ItemMod::GetCreateEnchantTable();

        bool exist = false;
        for (CreateEnchantTemplate const& create : CreateEnchantVec)
            if (create.entry == targetItem->GetEntry())
            {
                exist = true;
                break;
            }

        if (!exist)
            return SPELL_FAILED_BAD_TARGETS;

        owner->ApplyEnchantment(targetItem, false);

        for (CreateEnchantTemplate const& create : CreateEnchantVec)
            if (create.entry == targetItem->GetEntry())
                targetItem->SetEnchantment(EnchantmentSlot(create.slot), 0, 0, 0);

        for (uint8 slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
        {
            uint32 enchantId = sItemMod->GenerateEnchantId(targetItem->GetEntry(), slot);
            if (sSpellItemEnchantmentStore.LookupEntry(enchantId))
                targetItem->SetEnchantment(EnchantmentSlot(slot), enchantId, 0, 0);
        }

        owner->ApplyEnchantment(targetItem, true);

        return SPELL_CAST_OK;
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_refresh_create_enchant::CheckCast);
    }
};

// ==================================================================================================
// 换区域时: 清掉被禁用的光环; 并把装备上"装备时施法"型附魔的光环补齐
//
// 旧核心此处的两处数组越界已修:
//   * 遍历 SpellItemEnchantmentEntry 必须用 MAX_SPELL_ITEM_ENCHANTMENT_EFFECTS(=3),
//     type/amount/spellid 三个数组的长度都是 3。旧核心用了 MAX_ITEM_ENCHANTMENT_EFFECTS(=5),
//     s=3 时 type[3] 读到 amount[0], amount[3]/amount[4] 读到 spellid[0]/spellid[1],
//     spellid[3]/spellid[4] 读到 description[0]/description[1] —— 后者是 char const*,
//     在 64 位下被截断成 uint32 当 spellId 传给 AddAura/CastSpell, 属真实越界。
//   * 遍历 ItemRandomSuffixEntry 用 MAX_ITEM_ENCHANTMENT_EFFECTS(=5) 是**正确**的,
//     该结构体的 Enchantment / AllocationPct 长度就是 5。两处边界值不同, 不要统一。
// ==================================================================================================
class EnchantSpellDisable : public PlayerScript
{
public:
    EnchantSpellDisable() : PlayerScript("EnchantSpellDisable", {
        PLAYERHOOK_ON_UPDATE_ZONE
    }) { }

    void OnPlayerUpdateZone(Player* player, uint32 /*newZone*/, uint32 /*newArea*/) override
    {
        Unit::AuraApplicationMap& myAuras = player->GetAppliedAuras();
        for (Unit::AuraApplicationMap::iterator i = myAuras.begin(); i != myAuras.end();)
        {
            Aura const* aura = i->second->GetBase();

            if (aura && DisableMgr::IsDisabledFor(DISABLE_TYPE_SPELL, aura->GetId(), player))
                player->RemoveAura(i);
            else
                ++i;
        }

        for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
        {
            Item* pItem = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i);
            if (!pItem)
                continue;

            for (uint8 slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
            {
                uint32 enchantId = pItem->GetEnchantmentId(EnchantmentSlot(slot));

                SpellItemEnchantmentEntry const* pEnchant = sSpellItemEnchantmentStore.LookupEntry(enchantId);
                if (!pEnchant)
                    continue;

                for (int s = 0; s < MAX_SPELL_ITEM_ENCHANTMENT_EFFECTS; ++s)
                {
                    if (pEnchant->type[s] != ITEM_ENCHANTMENT_TYPE_EQUIP_SPELL)
                        continue;

                    uint32 enchantSpellId = pEnchant->spellid[s];
                    if (!enchantSpellId)
                        continue;

                    bool hasAura = player->HasAura(enchantSpellId);
                    bool disable = DisableMgr::IsDisabledFor(DISABLE_TYPE_SPELL, enchantSpellId, player);

                    if (hasAura && disable)
                    {
                        player->RemoveAurasDueToItemSpell(enchantSpellId, pItem->GetGUID());
                        continue;
                    }

                    if (hasAura || disable)
                        continue;

                    int32 basepoints = 0;

                    // 随机词缀物品: 附魔的实际数值取决于物品的 suffix factor, 需要反查
                    if (pItem->GetItemRandomPropertyId())
                    {
                        if (ItemRandomSuffixEntry const* itemRand =
                                sItemRandomSuffixStore.LookupEntry(abs(pItem->GetItemRandomPropertyId())))
                        {
                            for (int k = 0; k < MAX_ITEM_ENCHANTMENT_EFFECTS; ++k)
                            {
                                if (itemRand->Enchantment[k] == enchantId)
                                {
                                    // 与旧核心同序: 先做 uint32 乘法, 再除 10000, 最后转 int32
                                    uint32 scaled = itemRand->AllocationPct[k] * pItem->GetItemSuffixFactor();
                                    basepoints = int32(scaled / 10000);
                                    break;
                                }
                            }
                        }
                    }

                    if (basepoints)
                        player->CastCustomSpell(player, enchantSpellId, &basepoints, &basepoints,
                                                &basepoints, true, pItem);
                    else
                        player->CastSpell(player, enchantSpellId, true, pItem);
                }
            }
        }
    }
};

// ==================================================================================================
// 挂载
// 数据加载挂 OnLoadCustomDatabaseTable; 需在物品模板加载完成后执行, 与 ItemSet 一致。
// 注意: sItemMod->Load() 已随序位 20 迁至 ItemMod 自身的 WorldScript
// (ItemModHooks.cpp: ZhItemsItemMod_WorldScript), 此处不再重复加载。
// ==================================================================================================
class ZhItemsRandomEnchant_WorldScript : public WorldScript
{
public:
    ZhItemsRandomEnchant_WorldScript() : WorldScript("ZhItemsRandomEnchant_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sRandomEnchant->Load();
    }

    // ★ 2026-09-28 补回 —— 旧核心把自定义表装载统一挂在
    //   `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad`(启动 + `.reload config` 都跑),
    //   本序位原先只挂启动钩子 ⇒ 相对旧核心**少了手工重载**。现已补齐。
    //   ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //     `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会把表白读一遍(打两遍 INFO)。
    //   ★ 两张表已改为双缓冲(见本文件顶部同名块), 读者在**地图线程**施法路径上 ⇒ 运行期重跑安全。
    //   ⚠️ 本类钩子列表**是显式的** ⇒ 不登记 `WORLDHOOK_ON_AFTER_CONFIG_LOAD` 就静默不触发。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sRandomEnchant->Load();
    }
};

// ==================================================================================================
// 无补丁物品"合成"技能触发器 (旧 RandomEnchant.cpp:496-548, 原类名 spell_np_to_level)
//
// ⚠️ 旧核心那个 `CheckCast()` 里**除一行外全部被注释掉**(开发期残留): 真正活着的只有
//        sNoPatchItem->Compound(owner, targetItem);
//    其余(`casterItem` / `IsNoPatch()` / `NpToLevelMap` / `roll_chance_f` / `LevelUp(owner, item, level)`)
//    全是死注释, 而且 `LevelUp` 的三参重载在新旧核心都**不存在** —— 印证那一段确实是废弃草稿。
//    按本项目"死代码不顺手修好、但也不把死代码搬成活代码"的纪律: 只落地活着的那一行。
//
// 注册名: 旧核心 `ScriptLoader.cpp` 里 `new spell_np_to_level();` ⇒ 现在 `RegisterSpellScript(spell_np_to_level)`。
// ==================================================================================================
class spell_np_to_level : public SpellScript
{
    PrepareSpellScript(spell_np_to_level);

    SpellCastResult CheckCast()
    {
        Player* owner = GetCaster()->ToPlayer();
        Item* targetItem = GetExplTargetItem();

        sNoPatchItem->Compound(owner, targetItem);

        return SPELL_CAST_OK;
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_np_to_level::CheckCast);
    }
};

void AddSC_zh_items_randomenchant()
{
    RegisterSpellScript(spell_random_enchant);
    RegisterSpellScript(spell_extract_enchant);
    RegisterSpellScript(spell_extract_enchant_all);
    RegisterSpellScript(spell_override_enchant);
    RegisterSpellScript(spell_refresh_create_enchant);
    RegisterSpellScript(spell_np_to_level);

    new EnchantSpellDisable();
    new ZhItemsRandomEnchant_WorldScript();
}
