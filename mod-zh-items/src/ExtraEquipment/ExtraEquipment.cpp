#include "ExtraEquipment.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Bag.h"
#include "Chat.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "DBCEnums.h"
#include "DBCStores.h"
#include "DBCStructure.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemMod.h"
#include "ItemTemplate.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptedGossip.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 模块内玩家状态表 (替代旧核心 Player 上的 6 个自定义字段)
// ==================================================================================================
namespace
{
    std::unordered_map<ObjectGuid, ExtraEquipmentPlayerState> g_extraEquipmentState;

    // 提示文本统一走 std::string_view 重载, 原因有二:
    //   1) 避免 fmt 去解析中文文案 (文案里若出现花括号会被当成占位符);
    //   2) WorldSession::SendAreaTriggerMessage 的模板重载内部带 m_playerLoading 守卫,
    //      而旧核心的同名接口没有该守卫 —— 直接走 string_view 重载可保持"总是发送"的语义。
    void SendNotify(Player* player, std::string_view text)
    {
        ChatHandler(player->GetSession()).SendNotification(text);
    }

    // 注: 序位 18 时此处曾内联一份 sItemMod->AddItem 的等价实现(AddItemToPlayer), 因为当时
    //     ItemMod 尚未迁移。序位 20 落地后已删除副本, 统一改调 ItemMod::AddItem —— 与旧核心
    //     (ExtraEquipment.cpp:499 `sItemMod->AddItem(player, entry, 1)`) 完全一致。
}

ExtraEquipmentPlayerState* GetExtraEquipmentState(Player* player, bool create)
{
    if (!player)
        return nullptr;

    ObjectGuid guid = player->GetGUID();
    auto itr = g_extraEquipmentState.find(guid);
    if (itr != g_extraEquipmentState.end())
        return &itr->second;

    if (!create)
        return nullptr;

    return &g_extraEquipmentState[guid];
}

void EraseExtraEquipmentState(Player* player)
{
    if (player)
        g_extraEquipmentState.erase(player->GetGUID());
}

// ==================================================================================================
// 数据加载
//
// 旧核心按 sWorld->getBoolConfig(CONFIG_ZHCN_DB) 在中/英两套表名间切换:
//   中文: _物品_双甲 / _物品_双甲列表      英文: _itemmod_extra_equipments / ..._enable
// 新核心没有 CONFIG_ZHCN_DB 这个自定义配置项, 统一采用**中文表名**(即线上库真实表名,
// 列名也是中文), 约定见 modules/mod-zh-base/CONVENTIONS.md。
// 存量英文表由 sql/base/mod_zh_items_characters_extraequipment.sql 顶部的迁移块改名, 无需手工处理。
//
// 注意: 旧核心对配置表只取第一行(不调用 NextRow), 此处保持同样的取法。
// ==================================================================================================
// ★★ 2026-09-28: 本函数已补回 `.reload config` 路径(见 ExtraEquipmentNpc.cpp 的 `OnAfterConfigLoad`)。
//   这里**刻意不做双缓冲** —— 因为本模块的读者**全在世界线程**, 与 `.reload config`
//   (同样跑在世界线程) **天然串行**, 不存在并发窗口。逐条核实(读者 = `_statMuil` /
//   `_enchantStatMuil` / `_originItemBack` / `_entryVec` 的全部引用点):
//     · `Apply()`(`:193` / `:474` / `:624`) ← `LoadPlayerData` / `UnloadPlayerData`
//       ← `PLAYERHOOK_ON_LOGIN` / `_LOGOUT` ⇒ `CharacterHandler.cpp:1121` / `WorldSession.cpp:822`(**世界线程**)
//     · `GiveItemBack()`(`:789`) ← `Action()` ← `OnGossipSelect` ⇒ `MiscHandler.cpp:200`(**世界线程**)
//     · `IsForSlot()`(`:324` / `:326`) ← `AddNextMenuList()` ← `OnGossipSelect` / `OnGossipHello`
//       ⇒ `NPCHandler.cpp:188`(**世界线程**)
//   本模块**没有**任何地图线程钩子(未注册 `PLAYERHOOK_ON_EQUIP` / `ON_UPDATE` / SpellScript 等),
//   且 `sExtraEquipment->` 的全部 8 个调用点都在 `ExtraEquipmentNpc.cpp`(已逐条核过)。
//   ⇒ 判据: **"读者是否与 `.reload config` 同线程"** —— 同线程 ⇒ 就地重填即可, 无需双缓冲
//     (双缓冲在这里只是无谓的复杂度)。
//   ⚠️ **前提条件(将来若被打破必须改)** : 一旦新增**地图线程**读者(例如把 `IsForSlot` 挂到
//      `PLAYERHOOK_ON_EQUIP` / 物品创建钩子上), `_entryVec` 与 3 个标量就必须改为双缓冲
//      (`_entryVec` 是 `std::find` 线性扫描, 遍历中被 `clear()` = UB), 且标量要纳入同步。
//   ⚠️ 语义提示(非安全问题): 重载**不会**重算已在线玩家已施加的属性 —— 他们身上是旧倍率算出来的
//     数值, 直到下次登录/重新施加。这与旧核心一致(旧核心的全局变量同样不会回算)。
// ==================================================================================================
void ExtraEquipment::Load()
{
    _statMuil = 1.0f;
    _enchantStatMuil = 1.0f;
    _originItemBack = false;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT 属性倍率, 附魔属性倍率, 是否可以取回 FROM _物品_双甲"))
    {
        Field* fields = result->Fetch();
        _statMuil = fields[0].Get<float>();
        _enchantStatMuil = fields[1].Get<float>();
        _originItemBack = fields[2].Get<bool>();
    }

    _entryVec.clear();
    if (QueryResult result = WorldDatabase.Query("SELECT 物品ID FROM _物品_双甲列表"))
    {
        do
        {
            _entryVec.push_back(result->Fetch()[0].Get<uint32>());
        } while (result->NextRow());
    }

    LOG_INFO("module.zhitems",
        "ExtraEquipment: stat_muil={}, enchant_muil={}, originItemBack={}, enableEntry={}",
        _statMuil, _enchantStatMuil, _originItemBack, _entryVec.size());
}

// ==================================================================================================
// 图标 / 文本
// ==================================================================================================
std::string ExtraEquipment::GetItemName(uint32 entry, uint32 width, uint32 height, int x, int y)
{
    // 旧核心原文为:
    //     if (!temp && !dispInfo) ss << "/InventoryItems/WoWUnknownItem01";
    //     ss << temp->Name1;
    // 当物品不存在时 temp 为空指针, 紧接着的 temp->Name1 会解引用空指针。这里改为
    // 仅在 proto 有效时追加名字 (图标部分直接复用 mod-zh-base 的 GetItemIcon, 其空值判定正确)。
    std::string text = sCF->GetItemIcon(entry, width, height, x, y);
    if (ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry))
        text += proto->Name1;

    return text;
}

std::string ExtraEquipment::GetSlotDefaultText(EquipmentSlots slot, uint32 width, uint32 height, int x, int y)
{
    std::ostringstream ss;
    ss << "|TInterface/PaperDoll/";
    switch (slot)
    {
        case EQUIPMENT_SLOT_HEAD:     ss << "UI-PaperDoll-Slot-Head";        break;
        case EQUIPMENT_SLOT_SHOULDERS: ss << "UI-PaperDoll-Slot-Shoulder";   break;
        case EQUIPMENT_SLOT_NECK:     ss << "UI-PaperDoll-Slot-Neck";        break;
        case EQUIPMENT_SLOT_BODY:     ss << "UI-PaperDoll-Slot-Shirt";       break;
        case EQUIPMENT_SLOT_CHEST:    ss << "UI-PaperDoll-Slot-Chest";       break;
        case EQUIPMENT_SLOT_WAIST:    ss << "UI-PaperDoll-Slot-Waist";       break;
        case EQUIPMENT_SLOT_LEGS:     ss << "UI-PaperDoll-Slot-Legs";        break;
        case EQUIPMENT_SLOT_FEET:     ss << "UI-PaperDoll-Slot-Feet";        break;
        case EQUIPMENT_SLOT_WRISTS:   ss << "UI-PaperDoll-Slot-Wrists";      break;
        case EQUIPMENT_SLOT_HANDS:    ss << "UI-PaperDoll-Slot-Hands";       break;
        case EQUIPMENT_SLOT_FINGER1:  ss << "UI-PaperDoll-Slot-Finger";      break;
        case EQUIPMENT_SLOT_FINGER2:  ss << "UI-PaperDoll-Slot-Finger";      break;
        case EQUIPMENT_SLOT_TRINKET1: ss << "UI-PaperDoll-Slot-Trinket";     break;
        case EQUIPMENT_SLOT_TRINKET2: ss << "UI-PaperDoll-Slot-Trinket";     break;
        case EQUIPMENT_SLOT_BACK:     ss << "UI-PaperDoll-Slot-Chest";       break;
        case EQUIPMENT_SLOT_MAINHAND: ss << "UI-PaperDoll-Slot-MainHand";    break;
        case EQUIPMENT_SLOT_OFFHAND:  ss << "UI-PaperDoll-Slot-SecondaryHand"; break;
        case EQUIPMENT_SLOT_RANGED:   ss << "UI-PaperDoll-Slot-Ranged";      break;
        case EQUIPMENT_SLOT_TABARD:   ss << "UI-PaperDoll-Slot-Tabard";      break;
        default:                      ss << "UI-Backpack-EmptySlot";         break;
    }
    ss << ":" << width << ":" << height << ":" << x << ":" << y << "|t";

    ss << "未装备";

    return ss.str();
}

std::string ExtraEquipment::GetSlotText(Player* player, EquipmentSlots slot)
{
    ExtraEquipmentPlayerState const* state = GetExtraEquipmentState(player);
    if (state)
        for (ExtraEquipments const& extra : state->items)
            if (slot == extra.slot)
                return GetItemName(extra.itemEntry, 30, 30, 0, 0) + GetDes(player, slot);

    return GetSlotDefaultText(slot, 30, 30, 0, 0);
}

// --------------------------------------------------------------------------------------------------
// 属性说明文本。文案与旧核心逐字一致, 包括:
//   - 大量 ITEM_MOD_* 分支输出空串 (旧核心即如此, 迁移不"顺手补全");
//   - ITEM_MOD_EXPERTISE_RATING 输出 "韧性等级" —— 旧核心的文案误标(韧性实为 resilience),
//     属显示层历史遗留。为保持线上文本不变, 此处原样保留; 如需修正请单独确认后再改。
// --------------------------------------------------------------------------------------------------
std::string ExtraEquipment::GetStatDes(uint32 entry)
{
    ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);
    if (!proto)
        return "";

    std::ostringstream oss;

    for (uint8 k = 0; k < MAX_ITEM_PROTO_STATS; ++k)
    {
        if (k >= proto->StatsCount)
            break;

        uint32 statType = proto->ItemStat[k].ItemStatType;
        int32 val = int32(proto->ItemStat[k].ItemStatValue * _statMuil);

        if (val == 0)
            continue;

        switch (statType)
        {
            case ITEM_MOD_MANA:                    oss << "\n              +" << val << "法力值"; break;
            case ITEM_MOD_HEALTH:                  oss << "\n              +" << val << "生命值"; break;
            case ITEM_MOD_AGILITY:                 oss << "\n              +" << val << "敏捷"; break;
            case ITEM_MOD_STRENGTH:                oss << "\n              +" << val << "力量"; break;
            case ITEM_MOD_INTELLECT:               oss << "\n              +" << val << "智力"; break;
            case ITEM_MOD_SPIRIT:                  oss << "\n              +" << val << "精神"; break;
            case ITEM_MOD_STAMINA:                 oss << "\n              +" << val << "耐力"; break;
            case ITEM_MOD_DEFENSE_SKILL_RATING:    oss << "\n              +" << val << "防御等级"; break;
            case ITEM_MOD_DODGE_RATING:            oss << "\n              +" << val << "躲闪等级"; break;
            case ITEM_MOD_PARRY_RATING:            oss << "\n              +" << val << "招架等级"; break;
            case ITEM_MOD_BLOCK_RATING:            oss << "\n              +" << val << "格挡等级"; break;
            case ITEM_MOD_HIT_MELEE_RATING:        oss << "\n              +" << val << "命中等级"; break;
            case ITEM_MOD_HIT_RANGED_RATING:       oss << "\n              +" << val << "远程命中等级"; break;
            case ITEM_MOD_HIT_SPELL_RATING:        oss << "\n              +" << val << "法术命中等级"; break;
            case ITEM_MOD_CRIT_MELEE_RATING:       oss << "\n              +" << val << "暴击等级"; break;
            case ITEM_MOD_CRIT_RANGED_RATING:      oss << "\n              +" << val << "远程暴击等级"; break;
            case ITEM_MOD_CRIT_SPELL_RATING:       oss << "\n              +" << val << "法术暴击等级"; break;
            case ITEM_MOD_HIT_TAKEN_MELEE_RATING:  oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HIT_TAKEN_RANGED_RATING: oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HIT_TAKEN_SPELL_RATING:  oss << "\n              +" << val << ""; break;
            case ITEM_MOD_CRIT_TAKEN_MELEE_RATING: oss << "\n              +" << val << ""; break;
            case ITEM_MOD_CRIT_TAKEN_RANGED_RATING: oss << "\n              +" << val << ""; break;
            case ITEM_MOD_CRIT_TAKEN_SPELL_RATING: oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HASTE_MELEE_RATING:      oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HASTE_RANGED_RATING:     oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HASTE_SPELL_RATING:      oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HIT_RATING:              oss << "\n              +" << val << ""; break;
            case ITEM_MOD_CRIT_RATING:             oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HIT_TAKEN_RATING:        oss << "\n              +" << val << ""; break;
            case ITEM_MOD_CRIT_TAKEN_RATING:       oss << "\n              +" << val << ""; break;
            case ITEM_MOD_RESILIENCE_RATING:       oss << "\n              +" << val << ""; break;
            case ITEM_MOD_HASTE_RATING:            oss << "\n              +" << val << "急速等级"; break;
            case ITEM_MOD_EXPERTISE_RATING:        oss << "\n              +" << val << "韧性等级"; break;
            case ITEM_MOD_ATTACK_POWER:            oss << "\n              +" << val << "攻击强度"; break;
            case ITEM_MOD_RANGED_ATTACK_POWER:     oss << "\n              +" << val << ""; break;
            case ITEM_MOD_MANA_REGENERATION:       oss << "\n              +" << val << ""; break;
            case ITEM_MOD_ARMOR_PENETRATION_RATING: oss << "\n              +" << val << ""; break;
            case ITEM_MOD_SPELL_POWER:             oss << "\n              +" << val << "法术强度"; break;
            case ITEM_MOD_HEALTH_REGEN:            oss << "\n              +" << val << ""; break;
            case ITEM_MOD_SPELL_PENETRATION:       oss << "\n              +" << val << ""; break;
            case ITEM_MOD_BLOCK_VALUE:             oss << "\n              +" << val << ""; break;
            // deprecated item mods
            case ITEM_MOD_SPELL_HEALING_DONE:
            case ITEM_MOD_SPELL_DAMAGE_DONE:
                break;
            default:
                break;
        }
    }

    return oss.str();
}

std::string ExtraEquipment::GetDes(Player* player, EquipmentSlots slot)
{
    std::ostringstream oss;

    oss << GetStatDes(GetItemEntry(player, slot));

    ExtraEquipmentPlayerState const* state = GetExtraEquipmentState(player);
    if (state)
        for (ExtraEquipments const& extra : state->items)
        {
            if (slot != extra.slot)
                continue;

            // 旧核心此循环上界为 PROP_ENCHANTMENT_SLOT_4(=11), 即只展示永久/宝石/奖励附魔,
            // 不含 PROP_ENCHANTMENT_SLOT_4 本身。保持原样。
            for (uint8 enchantSlot = PERM_ENCHANTMENT_SLOT; enchantSlot < PROP_ENCHANTMENT_SLOT_4; ++enchantSlot)
            {
                uint32 enchantId = extra.enchant[enchantSlot];
                if (SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(enchantId))
                    oss << "\n              " << enchantEntry->description[4];
            }
        }

    return oss.str();
}

std::string ExtraEquipment::GetDes(Item* item)
{
    std::ostringstream oss;

    if (!item)
        return oss.str();

    oss << GetStatDes(item->GetEntry());

    for (uint8 enchantSlot = PERM_ENCHANTMENT_SLOT; enchantSlot < MAX_ENCHANTMENT_SLOT; ++enchantSlot)
    {
        uint32 enchantId = item->GetEnchantmentId(EnchantmentSlot(enchantSlot));
        if (SpellItemEnchantmentEntry const* enchantEntry = sSpellItemEnchantmentStore.LookupEntry(enchantId))
            oss << "\n              " << enchantEntry->description[4];
    }

    return oss.str();
}

uint32 ExtraEquipment::GetItemEntry(Player* player, EquipmentSlots slot)
{
    ExtraEquipmentPlayerState const* state = GetExtraEquipmentState(player);
    if (state)
        for (ExtraEquipments const& extra : state->items)
            if (slot == extra.slot)
                return extra.itemEntry;

    return 0;
}

// ==================================================================================================
// 槽位匹配
// ==================================================================================================
bool ExtraEquipment::IsForSlot(Item* item, EquipmentSlots slot)
{
    if (!item)
        return false;

    ItemTemplate const* proto = item->GetTemplate();
    if (!proto)
        return false;

    if (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON)
        return false;

    bool isInEntryVec = std::find(_entryVec.begin(), _entryVec.end(), proto->ItemId) != _entryVec.end();

    if (!isInEntryVec && !_entryVec.empty())
        return false;

    switch (slot)
    {
        case EQUIPMENT_SLOT_HEAD:     return proto->InventoryType == INVTYPE_HEAD;
        case EQUIPMENT_SLOT_NECK:     return proto->InventoryType == INVTYPE_NECK;
        case EQUIPMENT_SLOT_SHOULDERS: return proto->InventoryType == INVTYPE_SHOULDERS;
        case EQUIPMENT_SLOT_BODY:     return proto->InventoryType == INVTYPE_BODY;
        case EQUIPMENT_SLOT_CHEST:
            return proto->InventoryType == INVTYPE_CHEST || proto->InventoryType == INVTYPE_ROBE;
        case EQUIPMENT_SLOT_WAIST:    return proto->InventoryType == INVTYPE_WAIST;
        case EQUIPMENT_SLOT_LEGS:     return proto->InventoryType == INVTYPE_LEGS;
        case EQUIPMENT_SLOT_FEET:     return proto->InventoryType == INVTYPE_FEET;
        case EQUIPMENT_SLOT_WRISTS:   return proto->InventoryType == INVTYPE_WRISTS;
        case EQUIPMENT_SLOT_HANDS:    return proto->InventoryType == INVTYPE_HANDS;
        case EQUIPMENT_SLOT_FINGER1:  return proto->InventoryType == INVTYPE_FINGER;
        case EQUIPMENT_SLOT_FINGER2:  return proto->InventoryType == INVTYPE_FINGER;
        case EQUIPMENT_SLOT_TRINKET1: return proto->InventoryType == INVTYPE_TRINKET;
        case EQUIPMENT_SLOT_TRINKET2: return proto->InventoryType == INVTYPE_TRINKET;
        case EQUIPMENT_SLOT_BACK:     return proto->InventoryType == INVTYPE_CLOAK;
        case EQUIPMENT_SLOT_MAINHAND:
            return proto->InventoryType == INVTYPE_2HWEAPON
                || proto->InventoryType == INVTYPE_WEAPONMAINHAND
                || proto->InventoryType == INVTYPE_WEAPON;
        case EQUIPMENT_SLOT_OFFHAND:
            return proto->InventoryType == INVTYPE_WEAPONOFFHAND
                || proto->InventoryType == INVTYPE_SHIELD
                || proto->InventoryType == INVTYPE_HOLDABLE;
        case EQUIPMENT_SLOT_RANGED:
            return proto->InventoryType == INVTYPE_THROWN
                || proto->InventoryType == INVTYPE_RANGED
                || proto->InventoryType == INVTYPE_RANGEDRIGHT
                || proto->InventoryType == INVTYPE_RELIC;
        case EQUIPMENT_SLOT_TABARD:   return proto->InventoryType == INVTYPE_TABARD;
        default:                      return false;
    }
}

// ==================================================================================================
// 玩家生命周期
// ==================================================================================================
void ExtraEquipment::LoadPlayerData(Player* player)
{
    if (!player)
        return;

    ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player, true);
    // 旧核心直接 push_back, 依赖 Player 对象的生命周期保证 vec 为空。这里显式清空,
    // 使同一 Player 对象二次登录(对象复用)时不会累加出重复条目。
    // 若上一次施加的效果仍挂在身上(理论上不该出现, 但登出钩子未触发时会), 先摘干净再重载,
    // 否则 Apply(true) 会与残留值叠加。
    if (state->applied)
        Apply(player, false);

    state->items.clear();
    state->applied = false;

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT 物品ID, 装备位, 附魔列表 FROM _双甲 WHERE 角色GUID = {}",
            player->GetGUID().GetCounter()))
    {
        do
        {
            Field* fields = result->Fetch();

            ExtraEquipments temp;
            temp.itemEntry = fields[0].Get<uint32>();
            temp.slot = EquipmentSlots(fields[1].Get<uint8>());

            std::vector<std::string> strVec = SplitStr(fields[2].Get<std::string>(), " ");
            // 旧核心按 str_vec.size() 无上限写入 enchant[MAX_ENCHANTMENT_SLOT], 脏数据
            // (空格分隔段数 > 12) 会越界写。这里夹取上界。
            size_t count = std::min(strVec.size(), size_t(MAX_ENCHANTMENT_SLOT));
            for (size_t i = 0; i < count; ++i)
                temp.enchant[i] = uint32(std::atoi(strVec[i].c_str()));

            state->items.push_back(temp);
        } while (result->NextRow());
    }

    Apply(player, true);
}

void ExtraEquipment::UnloadPlayerData(Player* player)
{
    if (!player)
        return;

    if (ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player))
    {
        // 只有已施加过才需要摘除, 避免在未登录/未加载的玩家上误摘他人光环
        if (state->applied)
            Apply(player, false);
    }

    EraseExtraEquipmentState(player);
}

// ==================================================================================================
// 效果施加
//
// 旧核心 -> 新核心 的属性/附魔接口对照 (均为新核心官方等价物, 逐条核对过):
//   HandleStatModifier(unitMod, type, v, apply)      -> HandleStatFlatModifier(unitMod, type, v, apply)
//   ApplyStatBuffMod(STAT_X, v, apply)               -> UpdateStatBuffMod(STAT_X)   [新核心按当前值重算]
//   HandleBaseModValue(group, FLAT_MOD, v, apply)    -> HandleBaseModFlatValue(group, v, apply)
//   ApplyRatingMod / ApplyManaRegenBonus / ApplySpellPowerBonus /
//   ApplyHealthRegenBonus / ApplySpellPenetrationBonus  -> 签名不变
// BASE_VALUE / TOTAL_VALUE 的枚举值在新旧核心均为 0 / 1, 语义一致 (新核心 Unit::UpdateUnitMod
// 与旧核心 HandleStatModifier 的后续分派分支相同)。
//
// 另注意两处"看似不一致但属旧核心/上游原生行为", 迁移刻意保持:
//   1) 附魔分支的 5 项主属性用 TOTAL_VALUE, 而装备属性分支用 BASE_VALUE。
//      这与新核心 Player::ApplyEnchantment / ApplyEquipBonus 的写法完全对应, 不是笔误。
//   2) 附魔分支不处理 ITEM_MOD_HIT_TAKEN_*_RATING / ITEM_MOD_CRIT_TAKEN_*_RATING
//      (旧核心该段被注释掉), 而装备属性分支处理。同样保持原样。
// ==================================================================================================
void ExtraEquipment::Apply(Player* player, bool apply)
{
    if (!player)
        return;

    ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player, true);

    for (ExtraEquipments const& extra : state->items)
    {
        ItemTemplate const* proto = sObjectMgr->GetItemTemplate(extra.itemEntry);
        if (!proto)
            continue;

        // ---------------- 附魔部分 ----------------
        for (uint8 j = 0; j < MAX_ENCHANTMENT_SLOT; ++j)
        {
            uint32 enchantId = extra.enchant[j];

            SpellItemEnchantmentEntry const* pEnchant = sSpellItemEnchantmentStore.LookupEntry(enchantId);
            if (!pEnchant)
                continue;

            // 旧核心此处上界误用 MAX_ITEM_ENCHANTMENT_EFFECTS(=5), 而
            // SpellItemEnchantmentEntry::type/amount/spellid 的实际长度是
            // MAX_SPELL_ITEM_ENCHANTMENT_EFFECTS(=3) —— s=3/4 时会越界读到
            // amount[] / spellid[] / description[] 的内存, 属未定义行为
            // (最坏情况会把 description 指针截断成 spellId 去 AddAura)。
            // 新核心 Player::ApplyEnchantment 同样使用 3, 这里对齐修正。
            for (uint8 s = 0; s < MAX_SPELL_ITEM_ENCHANTMENT_EFFECTS; ++s)
            {
                uint32 enchantDisplayType = pEnchant->type[s];
                uint32 enchantAmount = uint32(pEnchant->amount[s] * _enchantStatMuil);
                uint32 enchantSpellId = pEnchant->spellid[s];

                if (enchantDisplayType == ITEM_ENCHANTMENT_TYPE_EQUIP_SPELL)
                {
                    if (enchantSpellId)
                    {
                        if (apply)
                            player->AddAura(enchantSpellId, player);
                        else
                            player->RemoveAura(enchantSpellId);
                    }
                }

                if (enchantDisplayType == ITEM_ENCHANTMENT_TYPE_STAT && enchantAmount != 0)
                {
                    // 提前换算: 本分支缩进很深, 每行都写 float(enchantAmount) 会超出 120 列
                    float const amount = float(enchantAmount);

                    switch (enchantSpellId)
                    {
                        case ITEM_MOD_MANA:
                            player->HandleStatFlatModifier(UNIT_MOD_MANA, BASE_VALUE, amount, apply);
                            break;
                        case ITEM_MOD_HEALTH:
                            player->HandleStatFlatModifier(UNIT_MOD_HEALTH, BASE_VALUE, amount, apply);
                            break;
                        case ITEM_MOD_AGILITY:
                            player->HandleStatFlatModifier(UNIT_MOD_STAT_AGILITY, TOTAL_VALUE, amount, apply);
                            player->UpdateStatBuffMod(STAT_AGILITY);
                            break;
                        case ITEM_MOD_STRENGTH:
                            player->HandleStatFlatModifier(UNIT_MOD_STAT_STRENGTH, TOTAL_VALUE, amount, apply);
                            player->UpdateStatBuffMod(STAT_STRENGTH);
                            break;
                        case ITEM_MOD_INTELLECT:
                            player->HandleStatFlatModifier(UNIT_MOD_STAT_INTELLECT, TOTAL_VALUE, amount, apply);
                            player->UpdateStatBuffMod(STAT_INTELLECT);
                            break;
                        case ITEM_MOD_SPIRIT:
                            player->HandleStatFlatModifier(UNIT_MOD_STAT_SPIRIT, TOTAL_VALUE, amount, apply);
                            player->UpdateStatBuffMod(STAT_SPIRIT);
                            break;
                        case ITEM_MOD_STAMINA:
                            player->HandleStatFlatModifier(UNIT_MOD_STAT_STAMINA, TOTAL_VALUE, amount, apply);
                            player->UpdateStatBuffMod(STAT_STAMINA);
                            break;
                        case ITEM_MOD_DEFENSE_SKILL_RATING:
                            player->ApplyRatingMod(CR_DEFENSE_SKILL, enchantAmount, apply);
                            break;
                        case ITEM_MOD_DODGE_RATING:
                            player->ApplyRatingMod(CR_DODGE, enchantAmount, apply);
                            break;
                        case ITEM_MOD_PARRY_RATING:
                            player->ApplyRatingMod(CR_PARRY, enchantAmount, apply);
                            break;
                        case ITEM_MOD_BLOCK_RATING:
                            player->ApplyRatingMod(CR_BLOCK, enchantAmount, apply);
                            break;
                        case ITEM_MOD_HIT_MELEE_RATING:
                            player->ApplyRatingMod(CR_HIT_MELEE, enchantAmount, apply);
                            break;
                        case ITEM_MOD_HIT_RANGED_RATING:
                            player->ApplyRatingMod(CR_HIT_RANGED, enchantAmount, apply);
                            break;
                        case ITEM_MOD_HIT_SPELL_RATING:
                            player->ApplyRatingMod(CR_HIT_SPELL, enchantAmount, apply);
                            break;
                        case ITEM_MOD_CRIT_MELEE_RATING:
                            player->ApplyRatingMod(CR_CRIT_MELEE, enchantAmount, apply);
                            break;
                        case ITEM_MOD_CRIT_RANGED_RATING:
                            player->ApplyRatingMod(CR_CRIT_RANGED, enchantAmount, apply);
                            break;
                        case ITEM_MOD_CRIT_SPELL_RATING:
                            player->ApplyRatingMod(CR_CRIT_SPELL, enchantAmount, apply);
                            break;
                        case ITEM_MOD_HASTE_RANGED_RATING:
                            player->ApplyRatingMod(CR_HASTE_RANGED, enchantAmount, apply);
                            break;
                        case ITEM_MOD_HASTE_SPELL_RATING:
                            player->ApplyRatingMod(CR_HASTE_SPELL, enchantAmount, apply);
                            break;
                        case ITEM_MOD_HIT_RATING:
                            player->ApplyRatingMod(CR_HIT_MELEE, enchantAmount, apply);
                            player->ApplyRatingMod(CR_HIT_RANGED, enchantAmount, apply);
                            player->ApplyRatingMod(CR_HIT_SPELL, enchantAmount, apply);
                            break;
                        case ITEM_MOD_CRIT_RATING:
                            player->ApplyRatingMod(CR_CRIT_MELEE, enchantAmount, apply);
                            player->ApplyRatingMod(CR_CRIT_RANGED, enchantAmount, apply);
                            player->ApplyRatingMod(CR_CRIT_SPELL, enchantAmount, apply);
                            break;
                        // 旧核心此处的 ITEM_MOD_HIT_TAKEN_RATING / ITEM_MOD_CRIT_TAKEN_RATING
                        // 分支被注释掉(注释理由: 附魔从不使用这两个值), 故落入 default 不处理。
                        case ITEM_MOD_RESILIENCE_RATING:
                            player->ApplyRatingMod(CR_CRIT_TAKEN_MELEE, enchantAmount, apply);
                            player->ApplyRatingMod(CR_CRIT_TAKEN_RANGED, enchantAmount, apply);
                            player->ApplyRatingMod(CR_CRIT_TAKEN_SPELL, enchantAmount, apply);
                            break;
                        case ITEM_MOD_HASTE_RATING:
                            player->ApplyRatingMod(CR_HASTE_MELEE, enchantAmount, apply);
                            player->ApplyRatingMod(CR_HASTE_RANGED, enchantAmount, apply);
                            player->ApplyRatingMod(CR_HASTE_SPELL, enchantAmount, apply);
                            break;
                        case ITEM_MOD_EXPERTISE_RATING:
                            player->ApplyRatingMod(CR_EXPERTISE, enchantAmount, apply);
                            break;
                        case ITEM_MOD_ATTACK_POWER:
                            player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER, TOTAL_VALUE, amount, apply);
                            player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER_RANGED, TOTAL_VALUE, amount, apply);
                            break;
                        case ITEM_MOD_RANGED_ATTACK_POWER:
                            player->HandleStatFlatModifier(UNIT_MOD_ATTACK_POWER_RANGED, TOTAL_VALUE, amount, apply);
                            break;
                        case ITEM_MOD_MANA_REGENERATION:
                            player->ApplyManaRegenBonus(enchantAmount, apply);
                            break;
                        case ITEM_MOD_ARMOR_PENETRATION_RATING:
                            player->ApplyRatingMod(CR_ARMOR_PENETRATION, enchantAmount, apply);
                            break;
                        case ITEM_MOD_SPELL_POWER:
                            player->ApplySpellPowerBonus(enchantAmount, apply);
                            break;
                        case ITEM_MOD_HEALTH_REGEN:
                            player->ApplyHealthRegenBonus(enchantAmount, apply);
                            break;
                        case ITEM_MOD_SPELL_PENETRATION:
                            player->ApplySpellPenetrationBonus(enchantAmount, apply);
                            break;
                        case ITEM_MOD_BLOCK_VALUE:
                            player->HandleBaseModFlatValue(SHIELD_BLOCK_VALUE, amount, apply);
                            break;
                        // deprecated item mods
                        case ITEM_MOD_SPELL_HEALING_DONE:
                        case ITEM_MOD_SPELL_DAMAGE_DONE:
                        default:
                            break;
                    }
                }
            }
        }

        // ---------------- 装备属性 ----------------
        for (uint8 k = 0; k < MAX_ITEM_PROTO_STATS; ++k)
        {
            if (k >= proto->StatsCount)
                break;

            uint32 statType = proto->ItemStat[k].ItemStatType;
            int32 val = int32(proto->ItemStat[k].ItemStatValue * _statMuil);

            if (val == 0)
                continue;

            switch (statType)
            {
                case ITEM_MOD_MANA:
                    player->HandleStatFlatModifier(UNIT_MOD_MANA, BASE_VALUE, float(val), apply);
                    break;
                case ITEM_MOD_HEALTH:
                    player->HandleStatFlatModifier(UNIT_MOD_HEALTH, BASE_VALUE, float(val), apply);
                    break;
                case ITEM_MOD_AGILITY:
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_AGILITY, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_AGILITY);
                    break;
                case ITEM_MOD_STRENGTH:
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_STRENGTH, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_STRENGTH);
                    break;
                case ITEM_MOD_INTELLECT:
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_INTELLECT, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_INTELLECT);
                    break;
                case ITEM_MOD_SPIRIT:
                    player->HandleStatFlatModifier(UNIT_MOD_STAT_SPIRIT, BASE_VALUE, float(val), apply);
                    player->UpdateStatBuffMod(STAT_SPIRIT);
                    break;
                case ITEM_MOD_STAMINA:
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
                    player->ApplyRatingMod(CR_CRIT_TAKEN_MELEE, int32(val), apply);
                    player->ApplyRatingMod(CR_CRIT_TAKEN_RANGED, int32(val), apply);
                    player->ApplyRatingMod(CR_CRIT_TAKEN_SPELL, int32(val), apply);
                    break;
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
                // deprecated item mods
                case ITEM_MOD_SPELL_HEALING_DONE:
                case ITEM_MOD_SPELL_DAMAGE_DONE:
                default:
                    break;
            }
        }
    }

    state->applied = apply;
}

// ==================================================================================================
// 取回原物品 (旧核心 sItemMod->AddItem + 逐附魔位还原)
// ==================================================================================================
void ExtraEquipment::GiveItemBack(Player* player, EquipmentSlots slot)
{
    if (!player || !_originItemBack)
        return;

    ExtraEquipmentPlayerState const* state = GetExtraEquipmentState(player);
    if (!state)
        return;

    for (ExtraEquipments const& extra : state->items)
    {
        if (slot != extra.slot)
            continue;

        ItemTemplate const* pProto = sObjectMgr->GetItemTemplate(extra.itemEntry);
        if (!pProto)
            continue;

        if (Item* item = sItemMod->AddItem(player, extra.itemEntry, 1))
            for (uint8 enchantSlot = PERM_ENCHANTMENT_SLOT; enchantSlot < MAX_ENCHANTMENT_SLOT; ++enchantSlot)
                // 新核心 Item::SetEnchantment 只有 5 个参数
                // (旧核心多一个 bool 尾参, 已移除)
                item->SetEnchantment(EnchantmentSlot(enchantSlot), extra.enchant[enchantSlot], 0, 0);
    }
}

// ==================================================================================================
// 吸收新物品
// ==================================================================================================
void ExtraEquipment::Update(Player* player, Item* item, EquipmentSlots slot)
{
    if (!player || !item)
        return;

    ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player, true);

    uint32 guid = player->GetGUID().GetCounter();
    uint32 itemEntry = item->GetEntry();

    std::ostringstream ssEnchants;
    for (uint8 i = PERM_ENCHANTMENT_SLOT; i < MAX_ENCHANTMENT_SLOT; ++i)
        ssEnchants << item->GetEnchantmentId(EnchantmentSlot(i)) << ' ';

    // 旧核心为 SELECT + UPDATE/INSERT 两步写, 这里保持同一写法:
    // 线上表可能已存在且主键形态未知, 用 INSERT 而非 REPLACE 可避免依赖唯一键。
    QueryResult result = CharacterDatabase.Query(
        "SELECT * FROM _双甲 WHERE 角色GUID = {} AND 装备位 = {}", guid, uint32(slot));

    if (result)
        CharacterDatabase.Execute(
            "UPDATE _双甲 SET 附魔列表 = '{}', 物品ID = {} "
            "WHERE 角色GUID = {} AND 装备位 = {}",
            ssEnchants.str(), itemEntry, guid, uint32(slot));
    else
        CharacterDatabase.Execute(
            "INSERT INTO _双甲 (角色GUID, 物品ID, 装备位, 附魔列表) "
            "VALUES ({}, {}, {}, '{}')",
            guid, itemEntry, uint32(slot), ssEnchants.str());

    // 先摘除旧效果
    Apply(player, false);

    // 更新条目 (同槽位覆盖)
    for (auto itr = state->items.begin(); itr != state->items.end();)
        if (itr->slot == slot)
            itr = state->items.erase(itr);
        else
            ++itr;

    ExtraEquipments temp;
    temp.itemEntry = itemEntry;
    temp.slot = slot;
    for (uint8 i = PERM_ENCHANTMENT_SLOT; i < MAX_ENCHANTMENT_SLOT; ++i)
        temp.enchant[i] = item->GetEnchantmentId(EnchantmentSlot(i));
    state->items.push_back(temp);

    // 重新施加
    Apply(player, true);
}

// ==================================================================================================
// gossip 菜单
//
// 菜单结构与旧核心一致:
//   第一层: 19 个装备位各一项 (sender = 槽位号, action = EXTRA_EQUIPMENT_NEXT_MENULIST)
//   第二层: 该槽位在背包中可吸收的物品 (sender = 物品 GUID 低位, action = EXTRA_EQUIPMENT_UPDATE)
//           + 下页 / 上页 / 返回
//
// 旧核心分页用 Player 上的 flag_i / rowId / pageId 三个字段互相补偿(如 prev 分支做
// flag_i -= 2 * MAX_ROWS), 逻辑脆弱且存在死角: 当候选数恰为 25 的整数倍时会翻到一个
// 只有"返回"的空页。此处改为按 0 基页码直接切片, 正常情况下的可见行为
// (每页 25 条、下页/上页/返回的出现时机) 与旧核心一致, 同时消除空页死角。
// ==================================================================================================
void ExtraEquipment::AddMenuList(Player* player, Creature* creature)
{
    if (!player || !creature)
        return;

    ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player, true);
    state->selectedSlot = EQUIPMENT_SLOT_START;
    state->page = 0;
    state->rows.clear();

    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, GetSlotText(player, EquipmentSlots(slot)),
            slot, EXTRA_EQUIPMENT_NEXT_MENULIST);

    // 旧核心此层用 obj->GetEntry() 作为标题文本 (需要 npc_text 有对应行);
    // 第二层统一用 DEFAULT_GOSSIP_MESSAGE。保持原样。
    SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
}

void ExtraEquipment::AddNextMenuList(Player* player, Creature* creature, EquipmentSlots slot, uint32 page, bool rebuild)
{
    if (!player || !creature)
        return;

    ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player, true);

    state->selectedSlot = uint8(slot);
    state->page = page;

    if (rebuild)
    {
        state->rows.clear();

        // 主背包
        for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
                if (IsForSlot(item, slot))
                {
                    ExtraEquipmentGossipRow row;
                    row.icon = GOSSIP_ICON_CHAT;
                    row.text = GetItemName(item->GetEntry(), 30, 30, 0, 0) + GetDes(item);
                    row.sender = item->GetGUID().GetCounter();
                    row.action = EXTRA_EQUIPMENT_UPDATE;
                    state->rows.push_back(row);
                }

        // 额外四个背包
        for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
            if (Bag* pBag = player->GetBagByPos(i))
                for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                    if (Item* item = player->GetItemByPos(i, uint8(j)))
                        if (IsForSlot(item, slot))
                        {
                            ExtraEquipmentGossipRow row;
                            row.icon = GOSSIP_ICON_CHAT;
                            row.text = GetItemName(item->GetEntry(), 30, 30, 0, 0) + GetDes(item);
                            row.sender = item->GetGUID().GetCounter();
                            row.action = EXTRA_EQUIPMENT_UPDATE;
                            state->rows.push_back(row);
                        }
    }

    uint32 total = uint32(state->rows.size());
    uint32 start = state->page * MAX_EXTRA_EQUIPMENT_ROWS_COUNT;
    if (start >= total)
    {
        // 页码越界(例如物品被移走后重进): 回退到最后一页, 避免空白页
        state->page = total ? (total - 1) / MAX_EXTRA_EQUIPMENT_ROWS_COUNT : 0;
        start = state->page * MAX_EXTRA_EQUIPMENT_ROWS_COUNT;
    }

    uint32 end = std::min(start + MAX_EXTRA_EQUIPMENT_ROWS_COUNT, total);

    for (uint32 i = start; i < end; ++i)
        AddGossipItemFor(player, state->rows[i].icon, state->rows[i].text,
            state->rows[i].sender, state->rows[i].action);

    if (end < total)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "下页", GOSSIP_SENDER_MAIN, EXTRA_EQUIPMENT_NEXT_PAGE);

    if (state->page > 0)
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "上页", GOSSIP_SENDER_MAIN, EXTRA_EQUIPMENT_PREV_PAGE);

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "返回", GOSSIP_SENDER_MAIN, EXTRA_EQUIPMENT_BACK);

    SendGossipMenuFor(player, DEFAULT_GOSSIP_MESSAGE, creature->GetGUID());
}

void ExtraEquipment::Action(Player* player, Creature* creature, uint32 sender)
{
    if (!player)
        return;

    ExtraEquipmentPlayerState* state = GetExtraEquipmentState(player, true);

    // sender 是物品 GUID 低位
    if (Item* item = player->GetItemByGuid(ObjectGuid(HighGuid::Item, 0, sender)))
    {
        if (item->GetTemplate() && item->GetTemplate()->Stackable > 1 && item->GetCount() > 1)
        {
            SendNotify(player, "更新失败，该物品叠加数量应小于2，请分离该物品！");
            ClearGossipMenuFor(player);
            CloseGossipMenuFor(player);
            return;
        }

        GiveItemBack(player, EquipmentSlots(state->selectedSlot));
        Update(player, item, EquipmentSlots(state->selectedSlot));
        player->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
        player->GetSession()->SendAreaTriggerMessage(std::string_view("更新完成！"));
    }

    ClearGossipMenuFor(player);
    CloseGossipMenuFor(player);
}
