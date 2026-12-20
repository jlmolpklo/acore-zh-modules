#include "Talisman.h"

#include <cstdlib>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Chat.h"
#include "CommonFunc.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MainFunc.h"
#include "Object.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Reward.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "Switch.h"
#include "Unit.h"

// ==================================================================================================
// 序位 36 Talisman —— 数据层 + 业务层
//
// 与旧核心 Custom/Talisman/Talisman.cpp 逐函数对应。替换只有以下几类(其余逐字照抄):
//
//   [API] 旧核心 -> 新核心
//     WorldDatabase.PQuery(sql)                  -> WorldDatabase.Query(sql)
//     CharacterDatabase.PQuery(sql)              -> CharacterDatabase.Query(sql)
//     CharacterDatabase.DirectPExecute(sql, ...) -> CharacterDatabase.Execute(sql, ...)  ({} 占位)
//     fields[i].GetUInt32()                      -> fields[i].Get<uint32>()
//     player->GetGUIDLow()                       -> player->GetGUID().GetCounter()
//     CharacterDatabase.GetPreparedStatement(CHAR_REP_TALISMAN) -> 直接 REPLACE INTO 新表
//     HandleStatModifier(UNIT_MOD_X, ...)        -> HandleStatFlatModifier(...)      (Unit.h:1076)
//     ApplyStatBuffMod(STAT_X, val, apply)       -> UpdateStatBuffMod(STAT_X)        (Unit.h:1101)
//     HandleBaseModValue(g, FLAT_MOD, v, apply)  -> HandleBaseModFlatValue(g, v, apply)(Player.h:2222)
//     UnitModifierType                           -> UnitModifierFlatType             (Unit.h:126)
//     sLog->outString("...%u...", n)             -> LOG_INFO/LOG_DEBUG("...{}...", n)
//     PSendSysMessage(格式串, 多余实参)          -> PSendSysMessage(std::string)     (见 [已知差异 C])
//
//   [状态] 旧核心的两个 Player 字段 + 两个存储位置 -> 类内私有成员 + 两张模块自管表:
//     player->TalismanMap  -> _equipped(ObjectGuid -> 7 个槽位)
//     player->TalismanValue-> _values(ObjectGuid -> uint32)
//     character_talisman   -> 角色库 `_法宝_装备记录`
//     characters.TalismanValue -> 角色库 `_法宝_本命值`
//
//   [侵入] GCAddon 的两处硬编码 -> RegisterToGCAddon(); MainFunc 的 case -> RegisterToMainFunc();
//          CreatureMod 的两处直调 -> RegisterToReward()(framework 的 sRew 注册表, 见 .h)。
//
//   [刻意偏离] 4 处(全是修复)+ [已知差异] 3 条 + 死代码清单 —— 全部写在 Talisman.h 文件头。
//          本文件内对应位置都有 `★ 已修复的旧核心缺陷 (x):` 标记, 便于逐条回读。
// ==================================================================================================

// 注: 槽位常量(TALISMAN_SLOT_FIRST / _LAST / _MID)定义在 Talisman.h —— 头文件的
//     EnsureSlots 也要用, 因此不能放在本文件的匿名命名空间里。

// --------------------------------------------------------------------------------------------------
// 数据加载
// --------------------------------------------------------------------------------------------------
void Talisman::Load()
{
    std::unordered_map<uint32, uint32> loaded;

    // 旧核心: WorldDatabase.PQuery(sWorld->getBoolConfig(CONFIG_ZHCN_DB) ?
    //             "SELECT 法宝物品ID,分组ID FROM __法宝" : "SELECT entry,groupid FROM _talisman");
    //   线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 采用**中文分支**(线上真实表名), 沿用、零迁移。
    //   英文分支 `_talisman` 不迁移(见 Talisman.h 的死代码清单)。
    if (QueryResult result = WorldDatabase.Query("SELECT `法宝物品ID`, `分组ID` FROM `__法宝`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 const entry = fields[0].Get<uint32>();

            // 旧核心的过滤: 只收"物品模板存在"的条目。
            // ⚠️ 正是这个过滤决定了 `Load()` **必须晚于** `sObjectMgr->LoadItemTemplates()` ——
            //    旧核心挂 OnAfterConfigLoad(在物品模板之前)⇒ 每次开服后这里恒为空表,
            //    整个法宝功能都是死的。见 Talisman.h 的刻意偏离 (a) 与 TalismanHooks.cpp。
            if (sObjectMgr->GetItemTemplate(entry))
                loaded.emplace(entry, fields[1].Get<uint32>());
        } while (result->NextRow());
    }

    size_t const count = loaded.size();

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        // 旧核心是 `TalismanMap.clear()` 后逐条 insert ⇒ 重载时整表替换(等价于 swap)。
        _map.swap(loaded);
    }

    LOG_INFO("modules.mod-zh-chars", "法宝: 装载配置 {} 条", count);
}

// --------------------------------------------------------------------------------------------------
// 查询
// --------------------------------------------------------------------------------------------------
bool Talisman::HasTalismanEquiped(Player* player, uint32 entry)
{
    if (!player)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto const itr = _equipped.find(player->GetGUID());
    if (itr == _equipped.end())
        return false;

    for (auto const& slot : itr->second)
        if (entry == slot.second)
            return true;

    return false;
}

uint32 Talisman::GetEntryByID(Player* player, uint32 ID)
{
    if (!player)
        return 0;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto const itr = _equipped.find(player->GetGUID());
    return itr != _equipped.end() ? GetSlotEntry(itr->second, ID) : 0;
}

std::string Talisman::GetIcon(uint32 entry)
{
    // 旧核心: 取物品模板的 DisplayInfoID, 再查 ItemDisplayInfo.dbc 的 inventoryIcon;
    //   任一步失败都返回 "TALISMAN_DEFAULT"(客户端的内置占位图标)。
    //   本函数**不碰模块状态**, 因此不加锁(也正因如此它可以从任何线程被调用)。
    //
    // ★ 2026-09-20 改为委托 base 的中立接缝 `sCF->GetItemInventoryIcon`:
    //   旧核心里**三处**下发物品图标调的都是本函数(LuckDraw.cpp:73 / Player.cpp:2367 /
    //   本文件 :197)。迁到新架构后 LuckDraw 落在 mod-zh-economy、本类在 mod-zh-chars,
    //   若各写一份就成了两处实现(而旧核心只有一处) ⇒ 唯一实现挪到 base 的中立接缝,
    //   本函数保留为 mod-zh-chars 的公开 API(本文件 :197 法宝槽位列表仍在用),
    //   **语义与兜底串均不变**(兜底仍为 "TALISMAN_DEFAULT")。
    return sCF->GetItemInventoryIcon(entry, "TALISMAN_DEFAULT");
}

std::string Talisman::GetName(uint32 entry)
{
    // 旧核心逐字: 取物品链接, 空则回 "[未炼化]"。
    // ⚠️ 死代码 —— 全仓(含旧核心)没有任何调用点, 保留实现备将来使用, 见 Talisman.h。
    std::string name = sCF->GetItemLink(entry);

    if (name.empty())
        return "[未炼化]";

    return name;
}

uint32 Talisman::GetGroupId(uint32 entry)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    auto const itr = _map.find(entry);
    return itr != _map.end() ? itr->second : 0;
}

bool Talisman::IsMidItem(uint32 entry)
{
    std::lock_guard<std::recursive_mutex> guard(_mutex);

    // 旧核心: 在 TalismanMap 里找 entry, 找不到返回 false; 找到则"分组ID == 0"即本命法宝。
    auto const itr = _map.find(entry);
    return itr != _map.end() && itr->second == 0;
}

void Talisman::SendPacket(Player* player)
{
    if (!player)
        return;

    std::ostringstream oss;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        // 旧核心遍历的是 `player->TalismanMap`(unordered_map, 键 1..7) ⇒ 输出顺序本身
        // 就是"未指定"的; 客户端按字段解析, 不依赖顺序。这里保持同样的容器类型与遍历方式。
        auto const itr = _equipped.find(player->GetGUID());

        if (itr != _equipped.end())
            for (auto const& slot : itr->second)
                oss << slot.first << "-" << GetIcon(slot.second) << "-" << slot.second << "#";
    }

    sGCAddon->SendPacketTo(player, "GC_S_TALISMAM", oss.str());
}

// --------------------------------------------------------------------------------------------------
// 属性施加 / 移除
// --------------------------------------------------------------------------------------------------
void Talisman::ApplyOnEquip(Player* player, uint32 entry, bool apply)
{
    if (!player)
        return;

    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);
    if (!proto)
        return;

    // ---- 装备属性 ------------------------------------------------------------------------------
    // 逐项照抄新核心 `Player::ApplyItemMods`(Player.cpp:6794-7042) —— 旧核心这一段是它的
    // **过期拷贝**, 三处 API 已改名(见文件头 [API] 表)。
    // 与旧核心的差异只有 1 处, 见下方 `★ 已修复的旧核心缺陷 (d)`。
    // 注: 新核心还有 `sScriptMgr->OnPlayerApplyItemModsBefore(...)`(按装备槽位改 statType/val),
    //     法宝没有"装备槽位"概念, 且全项目**没有任何模块注册该钩子** ⇒ 不调用(见 .h 的说明)。
    for (uint8 k = 0; k < MAX_ITEM_PROTO_STATS; ++k)
    {
        if (k >= proto->StatsCount)
            break;

        uint32 const statType = proto->ItemStat[k].ItemStatType;
        int32 const  val      = proto->ItemStat[k].ItemStatValue;

        if (val == 0)
            continue;

        switch (statType)
        {
            case ITEM_MOD_MANA:
                player->HandleStatFlatModifier(UNIT_MOD_MANA, BASE_VALUE, float(val), apply);
                break;
            case ITEM_MOD_HEALTH:                           // modify HP
                player->HandleStatFlatModifier(UNIT_MOD_HEALTH, BASE_VALUE, float(val), apply);
                break;
            case ITEM_MOD_AGILITY:                          // modify agility
                player->HandleStatFlatModifier(UNIT_MOD_STAT_AGILITY, BASE_VALUE, float(val), apply);
                player->UpdateStatBuffMod(STAT_AGILITY);
                break;
            case ITEM_MOD_STRENGTH:                         // modify strength
                player->HandleStatFlatModifier(UNIT_MOD_STAT_STRENGTH, BASE_VALUE, float(val), apply);
                player->UpdateStatBuffMod(STAT_STRENGTH);
                break;
            case ITEM_MOD_INTELLECT:                        // modify intellect
                player->HandleStatFlatModifier(UNIT_MOD_STAT_INTELLECT, BASE_VALUE, float(val), apply);
                player->UpdateStatBuffMod(STAT_INTELLECT);
                break;
            case ITEM_MOD_SPIRIT:                           // modify spirit
                player->HandleStatFlatModifier(UNIT_MOD_STAT_SPIRIT, BASE_VALUE, float(val), apply);
                player->UpdateStatBuffMod(STAT_SPIRIT);
                break;
            case ITEM_MOD_STAMINA:                          // modify stamina
                player->HandleStatFlatModifier(UNIT_MOD_STAT_STAMINA, BASE_VALUE, float(val), apply);
                player->UpdateStatBuffMod(STAT_STAMINA);
                break;
            case ITEM_MOD_DEFENSE_SKILL_RATING:
                player->ApplyRatingMod(CR_DEFENSE_SKILL, int32(val), apply);
                break;
            case ITEM_MOD_DODGE_RATING:
                player->ApplyRatingMod(CR_DODGE, int32(val), apply);
                break;
            case ITEM_MOD_PARRY_RATING:
                player->ApplyRatingMod(CR_PARRY, int32(val), apply);
                break;
            case ITEM_MOD_BLOCK_RATING:
                player->ApplyRatingMod(CR_BLOCK, int32(val), apply);
                break;
            case ITEM_MOD_HIT_MELEE_RATING:
                player->ApplyRatingMod(CR_HIT_MELEE, int32(val), apply);
                break;
            case ITEM_MOD_HIT_RANGED_RATING:
                player->ApplyRatingMod(CR_HIT_RANGED, int32(val), apply);
                break;
            case ITEM_MOD_HIT_SPELL_RATING:
                player->ApplyRatingMod(CR_HIT_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_CRIT_MELEE_RATING:
                player->ApplyRatingMod(CR_CRIT_MELEE, int32(val), apply);
                break;
            case ITEM_MOD_CRIT_RANGED_RATING:
                player->ApplyRatingMod(CR_CRIT_RANGED, int32(val), apply);
                break;
            case ITEM_MOD_CRIT_SPELL_RATING:
                player->ApplyRatingMod(CR_CRIT_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_HIT_TAKEN_MELEE_RATING:
                player->ApplyRatingMod(CR_HIT_TAKEN_MELEE, int32(val), apply);
                break;
            case ITEM_MOD_HIT_TAKEN_RANGED_RATING:
                player->ApplyRatingMod(CR_HIT_TAKEN_RANGED, int32(val), apply);
                break;
            case ITEM_MOD_HIT_TAKEN_SPELL_RATING:
                player->ApplyRatingMod(CR_HIT_TAKEN_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_CRIT_TAKEN_MELEE_RATING:
                player->ApplyRatingMod(CR_CRIT_TAKEN_MELEE, int32(val), apply);
                break;
            case ITEM_MOD_CRIT_TAKEN_RANGED_RATING:
                player->ApplyRatingMod(CR_CRIT_TAKEN_RANGED, int32(val), apply);
                break;
            case ITEM_MOD_CRIT_TAKEN_SPELL_RATING:
                player->ApplyRatingMod(CR_CRIT_TAKEN_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_HASTE_MELEE_RATING:
                player->ApplyRatingMod(CR_HASTE_MELEE, int32(val), apply);
                break;
            case ITEM_MOD_HASTE_RANGED_RATING:
                player->ApplyRatingMod(CR_HASTE_RANGED, int32(val), apply);
                break;
            case ITEM_MOD_HASTE_SPELL_RATING:
                player->ApplyRatingMod(CR_HASTE_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_HIT_RATING:
                player->ApplyRatingMod(CR_HIT_MELEE, int32(val), apply);
                player->ApplyRatingMod(CR_HIT_RANGED, int32(val), apply);
                player->ApplyRatingMod(CR_HIT_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_CRIT_RATING:
                player->ApplyRatingMod(CR_CRIT_MELEE, int32(val), apply);
                player->ApplyRatingMod(CR_CRIT_RANGED, int32(val), apply);
                player->ApplyRatingMod(CR_CRIT_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_HIT_TAKEN_RATING:
                player->ApplyRatingMod(CR_HIT_TAKEN_MELEE, int32(val), apply);
                player->ApplyRatingMod(CR_HIT_TAKEN_RANGED, int32(val), apply);
                player->ApplyRatingMod(CR_HIT_TAKEN_SPELL, int32(val), apply);
                break;
            // 新核心把这两项合并成一个 case(旧核心分成两个 case, 但两支的代码逐字相同)。
            case ITEM_MOD_CRIT_TAKEN_RATING:
            case ITEM_MOD_RESILIENCE_RATING:
                player->ApplyRatingMod(CR_CRIT_TAKEN_MELEE, int32(val), apply);
                player->ApplyRatingMod(CR_CRIT_TAKEN_RANGED, int32(val), apply);
                player->ApplyRatingMod(CR_CRIT_TAKEN_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_HASTE_RATING:
                player->ApplyRatingMod(CR_HASTE_MELEE, int32(val), apply);
                player->ApplyRatingMod(CR_HASTE_RANGED, int32(val), apply);
                player->ApplyRatingMod(CR_HASTE_SPELL, int32(val), apply);
                break;
            case ITEM_MOD_EXPERTISE_RATING:
                player->ApplyRatingMod(CR_EXPERTISE, int32(val), apply);
                break;
            case ITEM_MOD_ATTACK_POWER:
                player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER, TOTAL_VALUE, float(val), apply);
                player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER_RANGED, TOTAL_VALUE, float(val), apply);
                break;
            case ITEM_MOD_RANGED_ATTACK_POWER:
                player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER_RANGED, TOTAL_VALUE, float(val), apply);
                break;
            //            case ITEM_MOD_FERAL_ATTACK_POWER:
            //                ApplyFeralAPBonus(int32(val), apply);
            //                break;
            case ITEM_MOD_MANA_REGENERATION:
                player->ApplyManaRegenBonus(int32(val), apply);
                break;
            case ITEM_MOD_ARMOR_PENETRATION_RATING:
                player->ApplyRatingMod(CR_ARMOR_PENETRATION, int32(val), apply);
                break;
            case ITEM_MOD_SPELL_POWER:
                player->ApplySpellPowerBonus(int32(val), apply);
                break;
            case ITEM_MOD_HEALTH_REGEN:
                player->ApplyHealthRegenBonus(int32(val), apply);
                break;
            case ITEM_MOD_SPELL_PENETRATION:
                player->ApplySpellPenetrationBonus(val, apply);
                break;
            case ITEM_MOD_BLOCK_VALUE:
                player->HandleBaseModFlatValue(SHIELD_BLOCK_VALUE, float(val), apply);
                break;
            /// @deprecated item mods
            // ★ 已修复的旧核心缺陷 (d): 旧核心这两项是 no-op(`case A: case B: break;`),
            //   这里按新核心 Player::ApplyItemMods 的现行写法改为真正施加加成。
            //   理由: 法宝的语义是"不占装备栏的装备", 属性口径应与"真装备上同一件物品"一致。
            case ITEM_MOD_SPELL_HEALING_DONE:
                player->ApplySpellHealingBonus(int32(val), apply);
                break;
            case ITEM_MOD_SPELL_DAMAGE_DONE:
                player->ApplySpellDamageBonus(int32(val), apply);
                break;
        }
    }

    uint32 armor = proto->Armor;

    if (armor && proto->ArmorDamageModifier)
        armor -= uint32(proto->ArmorDamageModifier);

    if (armor)
    {
        UnitModifierFlatType modType = TOTAL_VALUE;
        if (proto->Class == ITEM_CLASS_ARMOR)
        {
            switch (proto->SubClass)
            {
                case ITEM_SUBCLASS_ARMOR_CLOTH:
                case ITEM_SUBCLASS_ARMOR_LEATHER:
                case ITEM_SUBCLASS_ARMOR_MAIL:
                case ITEM_SUBCLASS_ARMOR_PLATE:
                case ITEM_SUBCLASS_ARMOR_SHIELD:
                    modType = BASE_VALUE;
                    break;
            }
        }
        player->HandleStatFlatModifier(UNIT_MOD_ARMOR, modType, float(armor), apply);
    }

    // Add armor bonus from ArmorDamageModifier if > 0
    // (新核心多一道 `OnPlayerCanArmorDamageModifier` 脚本否决; 当前无模块注册它,
    //  默认返回 true ⇒ 与旧核心行为一致, 但保留这道检查以便将来脚本能统一控制。)
    if (proto->ArmorDamageModifier > 0 && sScriptMgr->OnPlayerCanArmorDamageModifier(player))
        player->HandleStatFlatModifier(UNIT_MOD_ARMOR, TOTAL_VALUE, float(proto->ArmorDamageModifier), apply);

    if (proto->Block)
        player->HandleBaseModFlatValue(SHIELD_BLOCK_VALUE, float(proto->Block), apply);

    if (proto->HolyRes)
        player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_HOLY, BASE_VALUE, float(proto->HolyRes), apply);

    if (proto->FireRes)
        player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_FIRE, BASE_VALUE, float(proto->FireRes), apply);

    if (proto->NatureRes)
        player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_NATURE, BASE_VALUE, float(proto->NatureRes), apply);

    if (proto->FrostRes)
        player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_FROST, BASE_VALUE, float(proto->FrostRes), apply);

    if (proto->ShadowRes)
        player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_SHADOW, BASE_VALUE, float(proto->ShadowRes), apply);

    if (proto->ArcaneRes)
        player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_ARCANE, BASE_VALUE, float(proto->ArcaneRes), apply);

    // ---- 装备技能 ------------------------------------------------------------------------------
    // 旧核心独有的一段: 只有 `ApplyOnEquip` 处理物品自带的技能, `ApplyOnLogin` **不做**这一段
    // (旧核心的既有不对称, 逐字保留 —— 见 ApplyOnLogin 的注释)。
    for (uint8 k = 0; k < MAX_ITEM_PROTO_SPELLS; ++k)
    {
        uint32 const spellId = uint32(proto->Spells[k].SpellId);

        if (sSpellStore.LookupEntry(spellId))
        {
            if (apply)
                player->learnSpell(spellId);
            else
                player->removeSpell(spellId, SPEC_MASK_ALL, false);
        }
    }
}

void Talisman::ApplyOnLogin(Player* player)
{
    if (!player)
        return;

    // 先把 7 个槽位快照出来, 再在**锁外**做属性计算(ApplyOnEquip 不碰模块状态)。
    std::vector<std::pair<uint32, uint32>> slots;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        auto const itr = _equipped.find(player->GetGUID());
        if (itr == _equipped.end())
            return;

        slots.reserve(itr->second.size());
        for (auto const& slot : itr->second)
            slots.push_back(slot);
    }

    // 旧核心: `bool apply = true;`(整个循环里恒为 true) —— 保留这个局部变量,
    //   以保持与旧核心的对照关系: 登录只"加"不"减"。
    bool const apply = true;

    for (auto const& slot : slots)
    {
        ItemTemplate const* proto = sObjectMgr->GetItemTemplate(slot.second);
        if (!proto)
            continue;

        // ---- 装备属性 --------------------------------------------------------------------------
        // 与 ApplyOnEquip 的 switch **逐字相同**(旧核心就是两份拷贝), 见那里的说明。
        for (uint8 k = 0; k < MAX_ITEM_PROTO_STATS; ++k)
        {
            if (k >= proto->StatsCount)
                break;

            uint32 const statType = proto->ItemStat[k].ItemStatType;
            int32 const  val      = proto->ItemStat[k].ItemStatValue;

            if (val == 0)
                continue;

            switch (statType)
            {
                case ITEM_MOD_MANA:
                    player->HandleStatFlatModifier(UNIT_MOD_MANA, BASE_VALUE, float(val), apply);
                    break;
                case ITEM_MOD_HEALTH:                           // modify HP
                    player->HandleStatFlatModifier(UNIT_MOD_HEALTH, BASE_VALUE, float(val), apply);
                    break;
                case ITEM_MOD_AGILITY:                          // modify agility
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_AGILITY, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_AGILITY);
                    break;
                case ITEM_MOD_STRENGTH:                         // modify strength
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_STRENGTH, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_STRENGTH);
                    break;
                case ITEM_MOD_INTELLECT:                        // modify intellect
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_INTELLECT, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_INTELLECT);
                    break;
                case ITEM_MOD_SPIRIT:                           // modify spirit
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_SPIRIT, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_SPIRIT);
                    break;
                case ITEM_MOD_STAMINA:                          // modify stamina
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_STAMINA, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_STAMINA);
                    break;
                case ITEM_MOD_DEFENSE_SKILL_RATING:
                    player->ApplyRatingMod(CR_DEFENSE_SKILL, int32(val), apply);
                    break;
                case ITEM_MOD_DODGE_RATING:
                    player->ApplyRatingMod(CR_DODGE, int32(val), apply);
                    break;
                case ITEM_MOD_PARRY_RATING:
                    player->ApplyRatingMod(CR_PARRY, int32(val), apply);
                    break;
                case ITEM_MOD_BLOCK_RATING:
                    player->ApplyRatingMod(CR_BLOCK, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_MELEE_RATING:
                    player->ApplyRatingMod(CR_HIT_MELEE, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_RANGED_RATING:
                    player->ApplyRatingMod(CR_HIT_RANGED, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_SPELL_RATING:
                    player->ApplyRatingMod(CR_HIT_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_MELEE_RATING:
                    player->ApplyRatingMod(CR_CRIT_MELEE, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_RANGED_RATING:
                    player->ApplyRatingMod(CR_CRIT_RANGED, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_SPELL_RATING:
                    player->ApplyRatingMod(CR_CRIT_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_TAKEN_MELEE_RATING:
                    player->ApplyRatingMod(CR_HIT_TAKEN_MELEE, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_TAKEN_RANGED_RATING:
                    player->ApplyRatingMod(CR_HIT_TAKEN_RANGED, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_TAKEN_SPELL_RATING:
                    player->ApplyRatingMod(CR_HIT_TAKEN_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_TAKEN_MELEE_RATING:
                    player->ApplyRatingMod(CR_CRIT_TAKEN_MELEE, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_TAKEN_RANGED_RATING:
                    player->ApplyRatingMod(CR_CRIT_TAKEN_RANGED, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_TAKEN_SPELL_RATING:
                    player->ApplyRatingMod(CR_CRIT_TAKEN_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_HASTE_MELEE_RATING:
                    player->ApplyRatingMod(CR_HASTE_MELEE, int32(val), apply);
                    break;
                case ITEM_MOD_HASTE_RANGED_RATING:
                    player->ApplyRatingMod(CR_HASTE_RANGED, int32(val), apply);
                    break;
                case ITEM_MOD_HASTE_SPELL_RATING:
                    player->ApplyRatingMod(CR_HASTE_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_RATING:
                    player->ApplyRatingMod(CR_HIT_MELEE, int32(val), apply);
                    player->ApplyRatingMod(CR_HIT_RANGED, int32(val), apply);
                    player->ApplyRatingMod(CR_HIT_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_RATING:
                    player->ApplyRatingMod(CR_CRIT_MELEE, int32(val), apply);
                    player->ApplyRatingMod(CR_CRIT_RANGED, int32(val), apply);
                    player->ApplyRatingMod(CR_CRIT_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_HIT_TAKEN_RATING:
                    player->ApplyRatingMod(CR_HIT_TAKEN_MELEE, int32(val), apply);
                    player->ApplyRatingMod(CR_HIT_TAKEN_RANGED, int32(val), apply);
                    player->ApplyRatingMod(CR_HIT_TAKEN_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_CRIT_TAKEN_RATING:
                case ITEM_MOD_RESILIENCE_RATING:
                    player->ApplyRatingMod(CR_CRIT_TAKEN_MELEE, int32(val), apply);
                    player->ApplyRatingMod(CR_CRIT_TAKEN_RANGED, int32(val), apply);
                    player->ApplyRatingMod(CR_CRIT_TAKEN_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_HASTE_RATING:
                    player->ApplyRatingMod(CR_HASTE_MELEE, int32(val), apply);
                    player->ApplyRatingMod(CR_HASTE_RANGED, int32(val), apply);
                    player->ApplyRatingMod(CR_HASTE_SPELL, int32(val), apply);
                    break;
                case ITEM_MOD_EXPERTISE_RATING:
                    player->ApplyRatingMod(CR_EXPERTISE, int32(val), apply);
                    break;
                case ITEM_MOD_ATTACK_POWER:
                    player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER, TOTAL_VALUE, float(val), apply);
                    player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER_RANGED, TOTAL_VALUE, float(val), apply);
                    break;
                case ITEM_MOD_RANGED_ATTACK_POWER:
                    player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER_RANGED, TOTAL_VALUE, float(val), apply);
                    break;
                //            case ITEM_MOD_FERAL_ATTACK_POWER:
                //                ApplyFeralAPBonus(int32(val), apply);
                //                break;
                case ITEM_MOD_MANA_REGENERATION:
                    player->ApplyManaRegenBonus(int32(val), apply);
                    break;
                case ITEM_MOD_ARMOR_PENETRATION_RATING:
                    player->ApplyRatingMod(CR_ARMOR_PENETRATION, int32(val), apply);
                    break;
                case ITEM_MOD_SPELL_POWER:
                    player->ApplySpellPowerBonus(int32(val), apply);
                    break;
                case ITEM_MOD_HEALTH_REGEN:
                    player->ApplyHealthRegenBonus(int32(val), apply);
                    break;
                case ITEM_MOD_SPELL_PENETRATION:
                    player->ApplySpellPenetrationBonus(val, apply);
                    break;
                case ITEM_MOD_BLOCK_VALUE:
                    player->HandleBaseModFlatValue(SHIELD_BLOCK_VALUE, float(val), apply);
                    break;
                /// @deprecated item mods
                // ★ 已修复的旧核心缺陷 (d) —— 同 ApplyOnEquip。
                case ITEM_MOD_SPELL_HEALING_DONE:
                    player->ApplySpellHealingBonus(int32(val), apply);
                    break;
                case ITEM_MOD_SPELL_DAMAGE_DONE:
                    player->ApplySpellDamageBonus(int32(val), apply);
                    break;
            }
        }

        uint32 armor = proto->Armor;

        if (armor && proto->ArmorDamageModifier)
            armor -= uint32(proto->ArmorDamageModifier);

        if (armor)
        {
            UnitModifierFlatType modType = TOTAL_VALUE;
            if (proto->Class == ITEM_CLASS_ARMOR)
            {
                switch (proto->SubClass)
                {
                    case ITEM_SUBCLASS_ARMOR_CLOTH:
                    case ITEM_SUBCLASS_ARMOR_LEATHER:
                    case ITEM_SUBCLASS_ARMOR_MAIL:
                    case ITEM_SUBCLASS_ARMOR_PLATE:
                    case ITEM_SUBCLASS_ARMOR_SHIELD:
                        modType = BASE_VALUE;
                        break;
                }
            }
            player->HandleStatFlatModifier(UNIT_MOD_ARMOR, modType, float(armor), apply);
        }

        // Add armor bonus from ArmorDamageModifier if > 0
        if (proto->ArmorDamageModifier > 0 && sScriptMgr->OnPlayerCanArmorDamageModifier(player))
            player->HandleStatFlatModifier(UNIT_MOD_ARMOR, TOTAL_VALUE, float(proto->ArmorDamageModifier), apply);

        if (proto->Block)
            player->HandleBaseModFlatValue(SHIELD_BLOCK_VALUE, float(proto->Block), apply);

        if (proto->HolyRes)
            player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_HOLY, BASE_VALUE, float(proto->HolyRes), apply);

        if (proto->FireRes)
            player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_FIRE, BASE_VALUE, float(proto->FireRes), apply);

        if (proto->NatureRes)
            player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_NATURE, BASE_VALUE, float(proto->NatureRes), apply);

        if (proto->FrostRes)
            player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_FROST, BASE_VALUE, float(proto->FrostRes), apply);

        if (proto->ShadowRes)
            player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_SHADOW, BASE_VALUE, float(proto->ShadowRes), apply);

        if (proto->ArcaneRes)
            player->HandleStatFlatModifier(UNIT_MOD_RESISTANCE_ARCANE, BASE_VALUE, float(proto->ArcaneRes), apply);
    }
}

// --------------------------------------------------------------------------------------------------
// 装备 / 取下
// --------------------------------------------------------------------------------------------------
void Talisman::EquipTalisman(Player* player, uint32 ID, uint32 entry)
{
    if (!player)
        return;

    // ★ 已修复的旧核心缺陷 (b): 客户端可控的 ID 越界
    //   旧核心只做 `player->TalismanMap.find(ID)`, ID 越界(0 / 99 / atoi 负数转出的巨大值)时
    //   find 返回 end() ⇒ 占用检查被跳过, 但物品照样被销毁、属性照样被加上、且**不写进任何槽位**
    //   ⇒ 玩家可反复"装备"同一法宝, 每次永久叠加一遍属性。
    //   ID 来自客户端 addon 协议 `GC_C_TALISMAN#0#ID#entry`(旧 GCAddon.cpp:261)。
    if (ID < TALISMAN_SLOT_FIRST || ID > TALISMAN_SLOT_LAST)
        return;

    std::lock_guard<std::recursive_mutex> guard(_mutex);

    ObjectGuid const guid = player->GetGUID();

    // ⚠️ 顺序: 旧核心把"战斗中"与"能否使用"这两道检查放在 `entry == 0` 判断**之前**
    //    ⇒ 连"取下法宝"也要先过这两关。逐字保持同样的顺序。
    if (player->IsInCombat())
    {
        // 旧核心: PSendSysMessage("你正处在战斗中，更新法宝失败！", sCF->GetItemLink(entry).c_str());
        //   格式串里**没有** `%s` ⇒ 多传的实参被忽略(旧核心笔误, 见 .h 的 [已知差异 C])。
        ChatHandler(player->GetSession()).PSendSysMessage(std::string("你正处在战斗中，更新法宝失败！"));
        return;
    }

    if (ItemTemplate const* t = sObjectMgr->GetItemTemplate(entry))
    {
        InventoryResult msg = player->CanUseItem(t);

        if (msg != EQUIP_ERR_OK)
        {
            player->SendEquipError(msg, nullptr, nullptr);
            return;
        }
    }

    SlotMap& slots = EnsureSlots(guid);

    // 取下法宝
    if (entry == 0)
    {
        auto const iter = slots.find(ID);

        if (iter != slots.end())
        {
            uint32 const ori = iter->second;
            iter->second = 0;

            // 获得原法宝
            if (ItemTemplate const* temp = sObjectMgr->GetItemTemplate(ori))
            {
                // 去除装备属性及技能
                ApplyOnEquip(player, temp->ItemId, false);
                player->AddItem(temp->ItemId, 1);

                // 移除本命法宝属性
                if (IsMidItem(ori))
                    UpdateTalismanValueOnEquip(player, false);
            }
        }
    }
    else
    {
        // 判断该位置是否已经装备法宝
        auto const occupied = slots.find(ID);
        if (occupied != slots.end() && occupied->second != 0)
        {
            ChatHandler(player->GetSession()).PSendSysMessage(
                Acore::StringFormat("请先右键取下该位置法宝{}！", sCF->GetItemLink(occupied->second)));
            return;
        }

        // 判断是否是法宝
        auto const itr = _map.find(entry);

        if (itr == _map.end())
        {
            ChatHandler(player->GetSession()).PSendSysMessage(
                Acore::StringFormat("{}不是法宝！", sCF->GetItemLink(entry)));
            return;
        }

        // 同组互斥(groupid == 0 是本命法宝, 不参与互斥 —— 旧核心的既有写法)
        if (itr->second != 0)
        {
            for (auto const& slot : slots)
            {
                if (itr->second == GetGroupId(slot.second))
                {
                    ChatHandler(player->GetSession()).PSendSysMessage(Acore::StringFormat(
                        "你已经装备一个同一类型的法宝{}！", sCF->GetItemLink(slot.second)));
                    return;
                }
            }
        }

        // 判断是否拥有该法宝
        if (!player->HasItemCount(entry, 1))
            return;

        // 判断是否已装备该法宝
        for (auto const& slot : slots)
        {
            if (entry == slot.second)
            {
                ChatHandler(player->GetSession()).PSendSysMessage(
                    Acore::StringFormat("你已经装备法宝{}！", sCF->GetItemLink(entry)));
                return;
            }
        }

        // 判断是否本命法宝
        if (IsMidItem(entry) && ID != TALISMAN_SLOT_MID)
        {
            ChatHandler(player->GetSession()).PSendSysMessage(
                Acore::StringFormat("本命法宝只能装备在中间位置！", sCF->GetItemLink(entry)));
            return;
        }

        if (!IsMidItem(entry) && ID == TALISMAN_SLOT_MID)
        {
            ChatHandler(player->GetSession()).PSendSysMessage(
                Acore::StringFormat("中间位置只能装备本命法宝！", sCF->GetItemLink(entry)));
            return;
        }

        // 摧毁该法宝
        player->DestroyItemCount(entry, 1, true, false);

        // 装备该法宝
        // (旧核心这里有一句"完成法宝炼化任务 91146"的注释块 —— 保留注释, 见 .h 的死代码清单)
        // EnsureSlots 保证 1..7 七个键都存在 ⇒ 下面两行不会插入新键。
        uint32 const ori = slots[ID];
        slots[ID] = entry;

        // 获得原法宝
        if (ItemTemplate const* temp = sObjectMgr->GetItemTemplate(ori))
        {
            // 去除装备属性及技能
            ApplyOnEquip(player, temp->ItemId, false);
            player->AddItem(temp->ItemId, 1);
        }

        // 添加装备属性及技能
        ApplyOnEquip(player, entry, true);

        // 增加本命法宝属性
        if (IsMidItem(entry))
        {
            UpdateTalismanValueOnEquip(player, true);
            SendTalisManValue(player);
        }
    }

    // 更新客户端显示
    SendPacket(player);

    // 更新数据库
    // 旧核心: `CharacterDatabase.GetPreparedStatement(CHAR_REP_TALISMAN)` =
    //   REPLACE INTO character_talisman (guid, ID_1..ID_7) VALUES (?, ...)
    // ⇒ 新表 `_法宝_装备记录`。列序必须与 OnLogin 的 SELECT 一致(校验脚本第 [6] 项会核对)。
    // 参数值取自刚维护过的 slots —— 等价于旧核心那句 `GetEntryByID(player, i)`。
    CharacterDatabase.Execute(
        "REPLACE INTO `_法宝_装备记录` "
        "(`角色GUID`, `位置1`, `位置2`, `位置3`, `位置4`, `位置5`, `位置6`, `位置7`) "
        "VALUES ({}, {}, {}, {}, {}, {}, {}, {})",
        player->GetGUID().GetCounter(),
        GetSlotEntry(slots, 1), GetSlotEntry(slots, 2), GetSlotEntry(slots, 3),
        GetSlotEntry(slots, 4), GetSlotEntry(slots, 5), GetSlotEntry(slots, 6),
        GetSlotEntry(slots, 7));

    // 掌天瓶(旧核心的注释块, 依赖 SpiritPower 的 Player 字段 —— 保留注释, 见 .h 的死代码清单)
    // if (player->HasSpell(120003))
    //     player->SpiritPowerInterval = player->SpiritPowerInterval / 2;
    // else if (player->HasSpell(120004))
    //     player->SpiritPowerInterval = player->SpiritPowerInterval / 4;
    // else
    //     player->SpiritPowerInterval = 2000;
}

// --------------------------------------------------------------------------------------------------
// 本命法宝值
// --------------------------------------------------------------------------------------------------
void Talisman::UpdateTalismanValueOnEquip(Player* player, bool equip)
{
    if (!player)
        return;

    uint32 value = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        value = GetValue(player->GetGUID());
    }

    // 旧核心逐字: 5 项基础属性各按**本命值**加/减一次, 注意用的是 TOTAL_VALUE(不是 BASE_VALUE)。
    // API 改名: ApplyStatBuffMod(STAT_X, val, apply) -> UpdateStatBuffMod(STAT_X)(无数值、无 apply,
    // 按当前修正值重算), 因此这里紧跟在对对应的 HandleStatFlatModifier 之后调用。
    player->HandleStatFlatModifier(UNIT_MOD_STAT_STAMINA, TOTAL_VALUE, float(value), equip);
    player->UpdateStatBuffMod(STAT_STAMINA);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_STRENGTH, TOTAL_VALUE, float(value), equip);
    player->UpdateStatBuffMod(STAT_STRENGTH);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_AGILITY, TOTAL_VALUE, float(value), equip);
    player->UpdateStatBuffMod(STAT_AGILITY);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_INTELLECT, TOTAL_VALUE, float(value), equip);
    player->UpdateStatBuffMod(STAT_INTELLECT);
    player->HandleStatFlatModifier(UNIT_MOD_STAT_SPIRIT, TOTAL_VALUE, float(value), equip);
    player->UpdateStatBuffMod(STAT_SPIRIT);
    player->UpdateAllStats();
}

void Talisman::SendTalisManValue(Player* player)
{
    if (!player)
        return;

    uint32 value = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        value = GetValue(player->GetGUID());
    }

    sGCAddon->SendPacketTo(player, "GC_S_TALISMAN_VALUE", std::to_string(value));
}

void Talisman::AddTalismanValue(Player* player, uint32 value, bool kill)
{
    if (!player)
        return;

    ObjectGuid const guid = player->GetGUID();
    bool equiped = false;
    uint32 applied = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);

        // 旧核心: `bool equiped = GetEntryByID(player, 7) != 0;`
        //   (注释里那句 `HasTalismanEquiped(player, TALISMAN_VALUE_ITEM)` 是作者自己划掉的旧写法)
        auto const itr = _equipped.find(guid);
        equiped = (itr != _equipped.end()) && GetSlotEntry(itr->second, TALISMAN_SLOT_MID) != 0;

        if (kill && !equiped)
            return;

        // 旧核心: `int32 gap = sSwitch->GetValue(ST_TALISMAN) - player->TalismanValue;`
        //   (int32 - uint32 走无符号运算再截回 int32; 本命值恒被夹取在 [0, 上限] ⇒ 数学差即正确结果)
        //   `ST_TALISMAN` = `__通用配置` 的 ID = 4「法宝」= 本命法宝值的**上限**。
        int32 const gap = sSwitch->GetValue(ST_TALISMAN) - int32(GetValue(guid));

        if (gap <= 0)
            return;

        applied = value;
        if (applied > uint32(gap))
            applied = uint32(gap);

        _values[guid] = GetValue(guid) + applied;
    }

    SendTalisManValue(player);

    if (equiped)
    {
        // 旧核心逐字: 这里加的是**本次增量**(applied), 而 UpdateTalismanValueOnEquip 加的是**全量**。
        player->HandleStatFlatModifier(UNIT_MOD_STAT_STAMINA, TOTAL_VALUE, float(applied), true);
        player->UpdateStatBuffMod(STAT_STAMINA);
        player->HandleStatFlatModifier(UNIT_MOD_STAT_STRENGTH, TOTAL_VALUE, float(applied), true);
        player->UpdateStatBuffMod(STAT_STRENGTH);
        player->HandleStatFlatModifier(UNIT_MOD_STAT_AGILITY, TOTAL_VALUE, float(applied), true);
        player->UpdateStatBuffMod(STAT_AGILITY);
        player->HandleStatFlatModifier(UNIT_MOD_STAT_INTELLECT, TOTAL_VALUE, float(applied), true);
        player->UpdateStatBuffMod(STAT_INTELLECT);
        player->HandleStatFlatModifier(UNIT_MOD_STAT_SPIRIT, TOTAL_VALUE, float(applied), true);
        player->UpdateStatBuffMod(STAT_SPIRIT);
        player->UpdateAllStats();
    }
}

void Talisman::SaveTalisManValue(Player* player, bool logout)
{
    if (!player)
        return;

    uint32 value = 0;

    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        value = GetValue(player->GetGUID());
    }

    // 旧核心: `CharacterDatabase.DirectPExecute("UPDATE characters SET TalismanValue = '%u' WHERE guid = '%u'")`
    //   新表 `_法宝_本命值`(主键 = 角色GUID) ⇒ 用 REPLACE INTO 一步 upsert
    //   (与旧 `CHAR_REP_TALISMAN` 写 character_talisman 的写法同款)。
    if (logout)
    {
        CharacterDatabase.Execute(
            "REPLACE INTO `_法宝_本命值` (`角色GUID`, `本命值`) VALUES ({}, {})",
            player->GetGUID().GetCounter(), value);
        return;
    }

    // ★ 已修复的旧核心缺陷 (c): 原守卫是 `sSwitch->GetValue(ST_TALISMAN) > value`。
    //   当本命值**刚好涨到上限**时(这一击的增量恰恰把它顶满)该条件为假 ⇒ 这次增量不落库
    //   (要等登出才写), 服务器崩溃即丢失。紧跟着的提示文案是"本命法宝信息已保存",
    //   说明作者意图就是"保存"; 改成 `>=` 后该条件恒真(本命值恒被夹取到 [0, 上限])。
    if (sSwitch->GetValue(ST_TALISMAN) >= int32(value))
    {
        CharacterDatabase.Execute(
            "REPLACE INTO `_法宝_本命值` (`角色GUID`, `本命值`) VALUES ({}, {})",
            player->GetGUID().GetCounter(), value);

        ChatHandler(player->GetSession()).PSendSysMessage(std::string("本命法宝信息已保存"));
    }
}

// --------------------------------------------------------------------------------------------------
// 状态生命周期(新架构新增 —— 旧核心挂在 Player 字段上, 无需显式管理)
// --------------------------------------------------------------------------------------------------
void Talisman::OnLogin(Player* player)
{
    if (!player)
        return;

    ObjectGuid const guid = player->GetGUID();

    // 旧核心 OnLogin 第 1 步: `for (size_t i = 1; i <= 7; i++) player->TalismanMap.insert(...)`
    {
        std::lock_guard<std::recursive_mutex> guard(_mutex);
        EnsureSlots(guid);
    }

    // 旧核心: `SELECT ID_1,ID_2,ID_3,ID_4,ID_5,ID_6,ID_7 FROM character_talisman WHERE guid = %u`
    //   ⇒ 新表 `_法宝_装备记录`(列序必须与建表脚本一致)。
    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `位置1`, `位置2`, `位置3`, `位置4`, `位置5`, `位置6`, `位置7` "
            "FROM `_法宝_装备记录` WHERE `角色GUID` = {}", guid.GetCounter()))
    {
        Field* fields = result->Fetch();

        {
            std::lock_guard<std::recursive_mutex> guard(_mutex);

            SlotMap& slots = EnsureSlots(guid);

            // 旧核心: `iter->second = fields[iter->first - 1].GetUInt32();`
            //   —— 键是槽位 ID(1..7), 列下标 = 键 - 1。用下标赋值(= 覆盖)而不是 insert。
            for (uint32 id = TALISMAN_SLOT_FIRST; id <= TALISMAN_SLOT_LAST; ++id)
                slots[id] = fields[id - 1].Get<uint32>();
        }

        ApplyOnLogin(player);
    }

    // 旧核心: `SELECT TalismanValue FROM characters WHERE guid = '%u'`(用 do/while 取最后一行)
    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `本命值` FROM `_法宝_本命值` WHERE `角色GUID` = {}", guid.GetCounter()))
    {
        uint32 value = 0;

        do
        {
            Field* fields = result->Fetch();
            value = fields[0].Get<uint32>();
        } while (result->NextRow());

        // 旧核心传 kill = false ⇒ 未装本命法宝也会把值写进内存(但不加属性)。
        AddTalismanValue(player, value, false);
    }
}

void Talisman::OnLogout(Player* player)
{
    if (!player)
        return;

    // 旧核心 TalismanPlayerScript::OnLogout 只有这一句。
    SaveTalisManValue(player, true);

    // 新架构新增: 新核心没有 Player 字段, 必须显式清理 —— 否则 ObjectGuid 复用(删号重建)
    // 时会读到上一个角色的残留槽位。
    std::lock_guard<std::recursive_mutex> guard(_mutex);
    _equipped.erase(player->GetGUID());
    _values.erase(player->GetGUID());
}

// --------------------------------------------------------------------------------------------------
// 击杀奖励(旧 UnitMod/CreatureMod.cpp:181-208 的直调, 经 framework 的 sRew 注册表进来)
// --------------------------------------------------------------------------------------------------
void Talisman::OnKillReward(Player* player, int32 value, bool saveNow)
{
    if (!player || value <= 0)
        return;

    // 旧核心 CreatureMod 的两个分支:
    //   正数 -> 给击杀者; 负数 -> 给 200 码内的队友(由 CreatureMod 侧遍历决定"给谁"),
    //   两处都是 `AddTalismanValue(x, abs(value), true)`, 且 `IsDungeonBoss()` 时再
    //   `SaveTalisManValue(x)`。
    //   ⇒ 这里只负责"给多少 + 是否立刻落库", 遍历逻辑留在 CreatureMod。
    //   kill = true ⇒ 只有装了本命法宝(7 号槽非空)的玩家才吃得到。
    AddTalismanValue(player, uint32(value), true);

    if (saveNow)
        SaveTalisManValue(player);
}

// --------------------------------------------------------------------------------------------------
// 注册到 framework
// --------------------------------------------------------------------------------------------------
void Talisman::RegisterToGCAddon()
{
    // 旧 GCAddon.cpp:256-268 的 `GC_C_TALISMAN` 分支, 逐行对应。
    // ⚠️ 旧分支**没有 `return true`** ⇒ 落到 OnRecv 末尾的 `return false`(消息不被拦截,
    //    继续走正常聊天转发) —— 与序位 34/35 一样**照抄旧返回值**(见 .h 的 [已知差异 B])。
    // GCAddon::SplitStr 自带越界保护(`index >= vec.size()` 时回落到 index 0), 段数不足是安全的。
    sGCAddon->RegisterHandler("GC_C_TALISMAN", [](Player* player, std::string const& msg) -> bool
    {
        uint32 const action = uint32(atoi(sGCAddon->SplitStr(msg, 1).c_str()));

        if (action == 0)
        {
            uint32 const ID    = uint32(atoi(sGCAddon->SplitStr(msg, 2).c_str()));
            uint32 const entry = uint32(atoi(sGCAddon->SplitStr(msg, 3).c_str()));

            sTalisman->EquipTalisman(player, ID, entry);
        }
        else if (action == 1)
            sTalisman->SendPacket(player);

        return false;
    }, "法宝");

    // 旧 GCAddon.cpp:693 `GCAddon::SendAllData` 里顺序调用的 `sTalisman->SendTalisManValue(player);`
    sGCAddon->RegisterDataSender("TALISMAN_VALUE", [](Player* player)
    {
        sTalisman->SendTalisManValue(player);
    });
}

void Talisman::RegisterToMainFunc()
{
    // 旧 MainFunc.cpp:549 `case MF_TALISMAN: sTalisman->SendPacket(pl); CloseMenu(pl); break;`
    //   新 MainFunc::DoAction 的 FuncType 分发走 `default:` -> m_handlers 注册表, 语义一致。
    sMF->RegisterHandler(MF_TALISMAN,
        [](Player* pl, Object* /*obj*/, uint32 /*sender*/, uint32 /*action*/)
        {
            sTalisman->SendPacket(pl);
            sMF->CloseMenu(pl);
        }, "法宝");
}

void Talisman::RegisterToReward()
{
    // 旧 UnitMod/CreatureMod.cpp:181-208 直调 `sTalisman->AddTalismanValue` / `SaveTalisManValue`。
    //   本项目禁止领域模块互相 `#include`(见 Talisman.h 的"依赖倒挂")⇒ 改为向 framework 的
    //   `sRew` 注册一个回调, 由 CreatureMod 在 `击杀奖励法宝值` 处调用
    //   `sRew->AddKillTalismanValue(...)`。
    //   (同一批还给 `自定义等级值` 留了 `RegisterKillRankValueFn`, 由序位 40 Rank 注册。)
    sRew->RegisterKillTalismanValueFn([](Player* player, int32 value, bool saveNow)
    {
        sTalisman->OnKillReward(player, value, saveNow);
    });
}
