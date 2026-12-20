/*
 * mod-zh-items / 序位 20 ItemMod: NoPatchItem(无补丁物品) —— 服务端实现
 *
 * 源: xiaohuaiazcore/src/server/scripts/Custom/ItemMod/NoPatchItem.cpp (1930 行, GBK)
 * 设计契约与字段映射表见同目录 NoPatchItem.h 顶部注释。
 *
 * ==================================================================================================
 * 旧核心调用点 -> 本模块落点 对照表
 * ==================================================================================================
 *  旧核心调用点                                        本文件
 *  ------------------------------------------------------------------------------------------
 *  Item.cpp        Item::SaveToDB/LoadFromDB 的 9 列    -> 状态层(_stateMap + `_物品_无补丁实例`)
 *  Item.cpp:23112  sNoPatchItem->SetItemFlag(item)      -> SetItemFlag()
 *  Item.cpp:23170  sNoPatchItem->GetQueryId(item)       -> GetQueryId()
 *  Player.cpp:24984/24993/25030  UpdateAuras(player)    -> UpdateAuras()
 *  Group.cpp:25643 / LootMgr.cpp:30657/30666  Create(map, item)  -> Create(Map*, Item*)
 *  ItemHandler.cpp:32329  Create(owner, item)           -> Create(Player*, Item*)
 *  ItemHandler.cpp:32345  ItemQuery(player, item)       -> ItemQuery()   ★ 见文件末尾的 [未决]
 *  SpellHandler.cpp:33553 CanOpenItem(player)           -> CanOpenItem()
 *  ItemModMenu.cpp:64747  GetExchange(item)             -> GetExchange()
 *  ItemModMenu.cpp:64756  CanCompound(item)             -> CanCompound()
 *  ItemModMenu.cpp:65659  LevelUp(owner, item)          -> LevelUp()
 *  ItemModMenu.cpp:65665 / 78467  Compound(owner, item) -> Compound()
 *  ItemModMenu.cpp:65725  UpdateAuras(player)           -> UpdateAuras()
 *  economy 85146/85167    GetSellRewId(item)            -> GetSellRewId()
 *
 * ==================================================================================================
 * 逐项替换清单(旧 -> 新, 全部已核对存在性)
 * ==================================================================================================
 *   item->IsNoPatch()               -> GetState(item) != nullptr
 *   item->Name / LevelData / MapData / TempIndex / NpDelay / Spells / Stats / Damages
 *                                   -> GetState(item)->同名小写字段
 *   item->GetGUIDLow()              -> item->GetGUID().GetCounter()   (新核心无 GetGUIDLow)
 *   owner->AddItemById(id, n)       -> sItemMod->AddItem(owner, id, n) (新核心无 AddItemById)
 *   owner->GetSession()->SendNotification(s) -> ChatHandler(owner->GetSession()).SendNotification(std::string_view(s))
 *   sReq->Check(owner, reqId)       -> 同名 (Req::Check)
 *   sReq->Des(owner, reqId)         -> 同名 (Req::Des) ★ 语义是"扣减消耗", 不是"校验"
 *   sReq->GetDescription(id, pl)    -> 同名 (Req::GetDescription)
 *   sRew->Rew(owner, rewId)         -> 同名 (Reward::Rew)
 *   map->challengeLv                -> sCF->GetMapChallengeLevel(map)  (B5 序位 46 的中立接缝)
 *   EnchantGroupVec                 -> ItemMod::GetEnchantGroupTable() (已改 RCU-lite 双缓冲)
 *   sLog->outString("x")            -> LOG_DEBUG("modules.mod-zh-items", "x")
 *   owner->CLOSE_GOSSIP_MENU()      -> CloseGossipMenuFor(owner)       (ScriptedGossip.h)
 *   item->SetUInt32Value(ITEM_FIELD_PROPERTY_SEED, ...)  -> 同名(两个字段在新核心仍是 UF_FLAG_PUBLIC)
 *   sGCAddon->SendItemEnchantData(...)  -> 删除; 该接口是 fork 加的, 显示层单独一轮处理
 *
 * ★ DB / 分词 / 转义的 API 改名(新核心全仓已核对, 旧写法在新核心里**根本不存在**):
 *   WorldDatabase.PQuery(sql)       -> WorldDatabase.Query(sql)        (全仓零 PQuery, 只剩注释里出现过)
 *   CharacterDatabase.PQuery(sql)   -> CharacterDatabase.Query(sql)
 *   Tokenizer(s, sep)               -> Acore::Tokenize(s, sep, false)  (返回 std::string_view, 见下)
 *   Database::EscapeString(s)       -> 同名, 但**原地改写** void EscapeString(std::string&), 不返回字符串
 *
 * ==================================================================================================
 * [已知差异] 相对旧核心的行为变化(全部是有意的, 逐条给出理由)
 * ==================================================================================================
 *  D1. 状态载体: Item 自定义字段 -> 模块 map + 角色库表。语义等价, 但**物品销毁后状态才会清**,
 *      而旧核心随 Item 对象一起释放。已由 RemoveState() 在 Create/Compound/LevelUp 的销毁点补上;
 *      ItemScript::OnRemove 的兜底清理在 hooks 文件里补(下一轮)。
 *  D2. 旧 `std::unordered_map<uint32, Item*> ItemQueryMap` **不沿用** —— 它存裸 Item*,
 *      物品销毁后即悬空(旧核心是靠 Item 析构里没有清理来"侥幸"不崩)。本文件不保留该表。
 *  D3. `urand` / `frand` 加了 min>max 的兜底(NpUrand/NpFrand)。新核心这两个函数的实现里有
 *      `ASSERT(max >= min)`, 而 Release 下 ASSERT 被编译掉、`uniform_int_distribution(min>max)`
 *      是 UB。旧核心 `_itemmod_nopatch_map_weapon` 的装载处就专门写过 min/max 守卫, 说明线上
 *      确实出现过脏数据 ⇒ 这里统一兜一层。
 *  D4. `sItemMod->AddItem` 在背包满时会发一条提示(旧 `AddItemById` 静默返回 nullptr)。
 *      这是本模块既有的用户可见文案, 与序位 20 的其它路径保持一致, 刻意不另写一份静默版本。
 *  D5. `ItemQuery()` 暂为占位(返回 false)。原因见文件末尾 [未决]。
 *  D6. `UpdateAuras()` 里 `pl->RemoveAura(itr->Auras[i])` 加了 `if (itr->Auras[i])` 守卫。
 *      旧核心对光环数组里为 0 的槽位也发一次 RemoveAura(0) —— 那是空转(spellId 0 查不到任何
 *      aura, 无副作用), 加守卫只为少走一次查找。**无可观测行为差异**。
 *  D7. `GetPrefix()` 的 `max` 由 `uint32` 改为 `int32`。旧核心 `uint32 max` 与 `int32 ItemStatValue`
 *      比较时发生"负数转无符号" ⇒ 一旦出现负属性值, "取最大属性"这趟逻辑整个失效。新写法是原意。
 *      **在"属性值恒非负"的正常数据下两者结果相同**。
 *  D8. `Load()` 补了 `NpToLevelMap.clear()`。旧核心 9 张表都 clear 了, 唯独漏了这张 ⇒
 *      `.reload config` 时旧行残留, 且同 key 的 `insert` 不覆盖 ⇒ 改过的升级等级**永远不生效**。
 *      属旧核心缺陷, 直接修。
 *  D9. `GetCreateEnchantId` / `GetRandomTempIndex` 的权重比较器统一走具名 `PairWeightSort`
 *      (返回 `bool`)。旧核心写的是内联 lambda 且返回 `int`(bool 表达式提升) —— 语义相同,
 *      只是顺手规范化, 免得 `int` 当比较器踩 `-Werror`。
 *
 * ★ 本轮(fix pass)修正的两个**真 bug** —— 都是移植时我自己写错, 不是旧核心的问题:
 *   1) 全部 `WorldDatabase.PQuery` -> `Query`。新核心**没有** PQuery, 原样会直接编译失败;
 *   2) `LevelUp()` 里两处 `sReq->Check` 改回 `sReq->Des` —— 失败分支与成功分支都要**扣材料**,
 *      误用 Check 会变成"升级不消耗材料"(白嫖)。另: 失败分支旧核心只提示"升级失败"一行,
 *      移植时多写了一行 GetDescription 提示, 已删回原样。
 */

#include "NoPatchItem.h"

#include <algorithm>
#include <cmath>      // std::abs(float)
#include <cstdio>     // snprintf (GetItemFlag)
#include <cstdlib>    // atoi / atof / std::abs(int)
#include <cstring>    // strcmp (ParseLevelType)
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Bag.h"
#include "Chat.h"
#include "CommonFunc.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemMod.h"
#include "Log.h"
#include "Map.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"
#include "Tokenize.h"
#include "WorldSession.h"

// ==================================================================================================
// 配置表全局容器(与旧核心同名同形)
// ==================================================================================================
std::unordered_map<uint32, NpTemplate> NpMap;
std::unordered_map<uint32, std::string> NpPrefixMap;
std::vector<NpStatTemplate> NpStatVec;
std::vector<NpSpellTemplate> NpSpellVec;
std::vector<NpSrcTemplate> NpSrcVec;
std::vector<_NpItemLevel> NpLevelVec;
std::vector<_NpItemLevelStatModTemplate> NpLevelStatModVec;
std::unordered_map<uint32, NpToLevelTemplate> NpToLevelMap;

std::vector<MapNpTemplate> MapNpVector;
std::unordered_map<uint32, MapNpTempTemplate> MapNpTempMap;
std::vector<MapNpStatModTemplate> MapNpStatModVector;
std::vector<MapNpEnchantTemplate> MapNpEnchantVector;
std::vector<MapNpWeaponTemplate> MapNpWeaponVector;

std::vector<NpAuraTemplate> NpAuraVector;
std::vector<NpSameTemplate> NpSameTempIndexVector;

namespace
{
    // D3: 脏数据兜底(旧核心直接 urand/frand, Release 下 min>max 是 UB)
    uint32 NpUrand(uint32 min, uint32 max) { return min > max ? min : urand(min, max); }
    float  NpFrand(float min, float max) { return min > max ? min : frand(min, max); }

    // 旧核心 `strcmp("加值", f[8].GetCString()) == 0`。字面量是 UTF-8(源码 UTF-8 + utf8mb4 库)。
    constexpr char const* NP_TYPE_ADD_VALUE_TEXT = "加值";

    NpLevelTypes ParseLevelType(char const* text)
    {
        return (text && strcmp(NP_TYPE_ADD_VALUE_TEXT, text) == 0) ? TYPE_ADD_VALUE : TYPE_MUI_VALUE;
    }

    // 新核心**没有** `Tokenizer`(旧核心的 `Tokenizer` 已被 `Acore::Tokenize` 取代, 返回 string_view),
    // 而 string_view 不是 null-terminated, 不能直接喂 atoi/atof。这两个小助手把转换收敛到一处。
    int32 NpAtoi(std::string_view sv) { return atoi(std::string(sv).c_str()); }
    float NpAtof(std::string_view sv) { return float(atof(std::string(sv).c_str())); }

    // 旧 `Tokenizer` 默认 keepEmptyStrings = false; `Acore::Tokenize` 要求显式传, 统一传 false。
    std::vector<std::string_view> NpTokenize(std::string const& src, char sep)
    {
        return Acore::Tokenize(src, sep, false);
    }
}

// ==================================================================================================
// 串行化 —— 格式与旧核心 item_instance 的 spells / stats / damages 三列**完全一致**
//   (旧核心写: Item.cpp:400-430; 读: Item.cpp:603-627)
//   技能: 5 组, 空格分隔; 每组 7 项逗号分隔: 类别,类别冷却,充能,冷却,技能ID,PPM,触发类型,
//   属性: 10 组, 空格分隔; 每组 2 项逗号分隔: 类型,数值,
//   伤害: 2 组, 空格分隔; 每组 3 项逗号分隔: 最大,最小,类型,
//   注: 每组末尾那个逗号是旧核心写出来的, 反序列化时被 atoi 吃掉(空串 -> 0), 这里原样保留,
//       以免存量数据串与新建数据串格式不一致。
// ==================================================================================================
std::string NoPatchItem::SerializeSpells(_Spell const (&spells)[MAX_ITEM_PROTO_SPELLS])
{
    std::ostringstream oss;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        oss << spells[i].SpellCategory << ',';
        oss << spells[i].SpellCategoryCooldown << ',';
        oss << spells[i].SpellCharges << ',';
        oss << spells[i].SpellCooldown << ',';
        oss << spells[i].SpellId << ',';
        oss << spells[i].SpellPPMRate << ',';
        oss << spells[i].SpellTrigger << ',';
        oss << ' ';
    }
    return oss.str();
}

std::string NoPatchItem::SerializeStats(_ItemStat const (&stats)[MAX_ITEM_PROTO_STATS])
{
    std::ostringstream oss;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
    {
        oss << stats[i].ItemStatType << ',';
        oss << stats[i].ItemStatValue << ',';
        oss << ' ';
    }
    return oss.str();
}

std::string NoPatchItem::SerializeDamages(_Damage const (&damages)[MAX_ITEM_PROTO_DAMAGES])
{
    std::ostringstream oss;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_DAMAGES; ++i)
    {
        oss << uint32(damages[i].DamageMax) << ',';
        oss << uint32(damages[i].DamageMin) << ',';
        oss << damages[i].DamageType << ',';
        oss << ' ';
    }
    return oss.str();
}

void NoPatchItem::DeserializeSpells(std::string const& text, _Spell (&spells)[MAX_ITEM_PROTO_SPELLS])
{
    std::vector<std::string_view> const groups = NpTokenize(text, ' ');
    if (groups.size() != MAX_ITEM_PROTO_SPELLS)
        return;

    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        std::string const group(groups[i]);
        std::vector<std::string_view> const t = NpTokenize(group, ',');
        if (t.size() != 7)
            continue;

        spells[i].SpellCategory         = uint32(NpAtoi(t[0]));
        spells[i].SpellCategoryCooldown = NpAtoi(t[1]);
        spells[i].SpellCharges          = NpAtoi(t[2]);
        spells[i].SpellCooldown         = NpAtoi(t[3]);
        spells[i].SpellId               = NpAtoi(t[4]);
        spells[i].SpellPPMRate          = NpAtof(t[5]);
        spells[i].SpellTrigger          = uint32(NpAtoi(t[6]));
    }
}

void NoPatchItem::DeserializeStats(std::string const& text, _ItemStat (&stats)[MAX_ITEM_PROTO_STATS])
{
    std::vector<std::string_view> const groups = NpTokenize(text, ' ');
    if (groups.size() != MAX_ITEM_PROTO_STATS)
        return;

    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
    {
        std::string const group(groups[i]);
        std::vector<std::string_view> const t = NpTokenize(group, ',');
        if (t.size() != 2)
            continue;

        stats[i].ItemStatType  = uint32(NpAtoi(t[0]));
        stats[i].ItemStatValue = NpAtoi(t[1]);
    }
}

void NoPatchItem::DeserializeDamages(std::string const& text, _Damage (&damages)[MAX_ITEM_PROTO_DAMAGES])
{
    std::vector<std::string_view> const groups = NpTokenize(text, ' ');
    if (groups.size() != MAX_ITEM_PROTO_DAMAGES)
        return;

    for (uint8 i = 0; i < MAX_ITEM_PROTO_DAMAGES; ++i)
    {
        std::string const group(groups[i]);
        std::vector<std::string_view> const t = NpTokenize(group, ',');
        if (t.size() != 3)
            continue;

        damages[i].DamageMax  = float(uint32(NpAtoi(t[0])));
        damages[i].DamageMin  = float(uint32(NpAtoi(t[1])));
        damages[i].DamageType = uint32(NpAtoi(t[2]));
    }
}

// ==================================================================================================
// 状态层
// ==================================================================================================
NpItemState* NoPatchItem::GetState(Item* item)
{
    if (!item)
        return nullptr;

    return GetStateByGuidLow(item->GetGUID().GetCounter());
}

NpItemState* NoPatchItem::GetStateByGuidLow(uint32 guidLow)
{
    auto itr = _stateMap.find(guidLow);
    return itr == _stateMap.end() ? nullptr : &itr->second;
}

NpItemState& NoPatchItem::CreateState(uint32 guidLow, uint32 entry)
{
    NpItemState& state = _stateMap[guidLow];
    state = NpItemState();
    state.entry = entry;
    return state;
}

void NoPatchItem::SaveState(uint32 guidLow)
{
    NpItemState* state = GetStateByGuidLow(guidLow);
    if (!state)
        return;

    // 新核心 `Database::EscapeString` 是**原地改写**(void EscapeString(std::string&)), 不返回字符串
    std::string name = state->name;
    std::string spells = SerializeSpells(state->spells);
    std::string stats = SerializeStats(state->stats);
    std::string damages = SerializeDamages(state->damages);

    CharacterDatabase.EscapeString(name);
    CharacterDatabase.EscapeString(spells);
    CharacterDatabase.EscapeString(stats);
    CharacterDatabase.EscapeString(damages);

    CharacterDatabase.Execute(
        "REPLACE INTO `_物品_无补丁实例` "
        "(`物品GUID`, `物品ID`, `名称`, `等级数据`, `地图数据`, `模板索引`, `攻速`, `技能`, `属性`, `伤害`) "
        "VALUES ({}, {}, '{}', {}, {}, {}, {}, '{}', '{}', '{}')",
        guidLow, state->entry, name, state->levelData, state->mapData,
        state->tempIndex, state->delay, spells, stats, damages);
}

void NoPatchItem::RemoveState(uint32 guidLow)
{
    _stateMap.erase(guidLow);
    CharacterDatabase.Execute("DELETE FROM `_物品_无补丁实例` WHERE `物品GUID` = {}", guidLow);
}

void NoPatchItem::LoadStateAll()
{
    _stateMap.clear();

    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `物品GUID`, `物品ID`, `名称`, `等级数据`, `地图数据`, `模板索引`, `攻速`, "
            "`技能`, `属性`, `伤害` FROM `_物品_无补丁实例`"))
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 const guidLow = fields[0].Get<uint32>();
            NpItemState& state = _stateMap[guidLow];
            state = NpItemState();
            state.entry = fields[1].Get<uint32>();
            state.name = fields[2].Get<std::string>();
            state.levelData = fields[3].Get<uint64>();
            state.mapData = fields[4].Get<uint64>();
            state.tempIndex = fields[5].Get<uint32>();
            state.delay = fields[6].Get<uint32>();
            DeserializeSpells(fields[7].Get<std::string>(), state.spells);
            DeserializeStats(fields[8].Get<std::string>(), state.stats);
            DeserializeDamages(fields[9].Get<std::string>(), state.damages);
        } while (result->NextRow());

        LOG_INFO("modules.mod-zh-items", "NoPatchItem: 载入 {} 条无补丁物品实例状态", _stateMap.size());
    }
}

// ==================================================================================================
// 配置表装载
// ==================================================================================================
void NoPatchItem::Load()
{
    NpMap.clear();
    NpPrefixMap.clear();
    NpSrcVec.clear();
    NpStatVec.clear();
    NpSpellVec.clear();
    NpLevelVec.clear();
    NpLevelStatModVec.clear();
    NpAuraVector.clear();
    NpSameTempIndexVector.clear();
    // ★ 修旧核心缺陷: 旧核心漏了这一句(其余 9 张表都 clear 了, 只有它没有)。
    //   后果是 `.reload config` 时旧行残留 + 同 key 的 `insert` 不覆盖 ⇒ 改过的升级等级**永远不生效**。
    NpToLevelMap.clear();

    QueryResult result;

    if (result = WorldDatabase.Query("SELECT `源组索引`, `源物品ID`, `概率` FROM `_物品_无补丁源物品`"))
    {
        do
        {
            Field* fields = result->Fetch();
            NpSrcTemplate Temp;
            Temp.SrcIndex  = fields[0].Get<uint32>();
            Temp.SrcEntry  = fields[1].Get<uint32>();
            Temp.SrcChance = fields[2].Get<float>();
            NpSrcVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `技能组索引`, `技能ID`, `触发类型`, `充能次数`, `每分钟触发率`, `冷却`, `技能类别`, "
            "`类别冷却`, `概率` FROM `_物品_无补丁技能`"))
    {
        do
        {
            Field* fields = result->Fetch();
            NpSpellTemplate Temp;
            Temp.SpellIndex                     = fields[0].Get<uint32>();
            Temp.Spell.SpellId                  = fields[1].Get<int32>();
            Temp.Spell.SpellTrigger             = fields[2].Get<uint32>();
            Temp.Spell.SpellCharges             = fields[3].Get<int32>();
            Temp.Spell.SpellPPMRate             = fields[4].Get<float>();
            Temp.Spell.SpellCooldown            = fields[5].Get<int32>();
            Temp.Spell.SpellCategory            = fields[6].Get<uint32>();
            Temp.Spell.SpellCategoryCooldown    = fields[7].Get<int32>();
            Temp.SpellChance                    = fields[8].Get<float>();
            NpSpellVec.push_back(Temp);
        } while (result->NextRow());
    }

    // 修旧核心缺陷: 旧代码 `StatChance = fields[4].GetUInt32()` 把概率读进 float 字段(截成整数),
    // 以及 `ItemStatMinValue/MaxValue = GetUInt32()` 读进 int32 字段(负数溢出)。
    // 列类型已改为 FLOAT / INT(见 sql/base/mod_zh_items_world.sql 的建表段), 这里配套改读取方式。
    if (result = WorldDatabase.Query(
            "SELECT `属性组索引`, `属性类型`, `最小值`, `最大值`, `概率` FROM `_物品_无补丁属性`"))
    {
        do
        {
            Field* fields = result->Fetch();
            NpStatTemplate Temp;
            Temp.StatIndex              = fields[0].Get<uint32>();
            Temp.Stat.ItemStatType      = fields[1].Get<uint32>();
            Temp.Stat.ItemStatMinValue  = fields[2].Get<int32>();
            Temp.Stat.ItemStatMaxValue  = fields[3].Get<int32>();
            Temp.StatChance             = fields[4].Get<float>();
            NpStatVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `物品ID`, `属性数量`, `技能数量`, `最小伤害下限`, `最小伤害上限`, `最大伤害下限`, "
            "`最大伤害上限`, `最小攻速`, `最大攻速`, `源组索引`, `技能组索引`, `属性组索引`, `等级索引`, "
            "`品质`, `物品等级`, `后缀` FROM `_物品_无补丁主表`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 Entry = fields[0].Get<uint32>();
            NpTemplate Temp;
            Temp.StatCount = fields[1].Get<uint32>();
            if (Temp.StatCount > MAX_ITEM_PROTO_STATS)
                Temp.StatCount = MAX_ITEM_PROTO_STATS;
            Temp.SpellCount = fields[2].Get<uint32>();
            if (Temp.SpellCount > MAX_ITEM_PROTO_SPELLS)
                Temp.SpellCount = MAX_ITEM_PROTO_SPELLS;
            Temp.Damage.MinDamageMin = fields[3].Get<uint32>();
            Temp.Damage.MinDamageMax = fields[4].Get<uint32>();
            Temp.Damage.MaxDamageMin = fields[5].Get<uint32>();
            Temp.Damage.MaxDamageMax = fields[6].Get<uint32>();
            Temp.Delay.MinDelay      = fields[7].Get<uint32>();
            Temp.Delay.MaxDelay      = fields[8].Get<uint32>();
            Temp.SrcIndex            = fields[9].Get<uint32>();
            Temp.SpellIndex          = fields[10].Get<uint32>();
            Temp.StatIndex           = fields[11].Get<uint32>();
            Temp.LevelIndex          = fields[12].Get<uint32>();
            Temp.Quality             = fields[13].Get<int32>();
            Temp.ItemLevel           = fields[14].Get<uint32>();
            Temp.Suffix              = fields[15].Get<std::string>();

            NpMap.insert(std::make_pair(Entry, Temp));
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query("SELECT `属性类型`, `前缀` FROM `_物品_无补丁属性前缀`"))
    {
        do
        {
            Field* fields = result->Fetch();
            NpPrefixMap.insert(std::make_pair(fields[0].Get<uint32>(), fields[1].Get<std::string>()));
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `等级`, `需求模板ID`, `概率`, `技能组索引`, `追加技能数`, `属性组索引`, `追加属性数`, "
            "`等级属性修正索引`, `伤害计算方式`, `伤害数值`, `后缀`, `物品等级`, `品质`, `等级索引`, "
            "`附魔索引` FROM `_物品_无补丁等级`"))
    {
        do
        {
            Field* f = result->Fetch();
            _NpItemLevel Temp;
            Temp.Level             = f[0].Get<uint8>();
            Temp.ReqId             = f[1].Get<uint32>();
            Temp.Chance            = f[2].Get<float>();
            Temp.SpellIndex        = f[3].Get<uint32>();
            Temp.AddSpellCount     = f[4].Get<uint32>();
            Temp.StatIndex         = f[5].Get<uint32>();
            Temp.AddStatCount      = f[6].Get<uint32>();
            Temp.LevelStatModIndex = f[7].Get<uint8>();
            Temp.DamageLevelType   = ParseLevelType(f[8].Get<std::string>().c_str());
            Temp.DamageValue       = f[9].Get<float>();
            Temp.Suffix            = f[10].Get<std::string>();
            Temp.ItemLevel         = f[11].Get<uint32>();
            Temp.Quality           = f[12].Get<uint32>();
            Temp.LevelIndex        = f[13].Get<uint32>();
            Temp.EnchantIndex      = f[14].Get<uint32>();
            NpLevelVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `等级属性修正索引`, `属性类型`, `修正方式`, `数值` FROM `_物品_无补丁等级属性修正`"))
    {
        do
        {
            Field* fields = result->Fetch();
            _NpItemLevelStatModTemplate Temp;
            Temp.LevelStatModIndex = uint8(fields[0].Get<uint32>());
            Temp.StatType          = fields[1].Get<uint32>();
            Temp.ModType           = ParseLevelType(fields[2].Get<std::string>().c_str());
            Temp.StatValue         = fields[3].Get<float>();
            NpLevelStatModVec.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `等级索引`, `等级`, `数量`, `奖励模板ID`, `光环1`, `光环2`, `光环3`, `光环4`, `光环5` "
            "FROM `_物品_无补丁光环`"))
    {
        do
        {
            Field* fields = result->Fetch();
            NpAuraTemplate Temp;
            Temp.LevelIndex = fields[0].Get<uint32>();
            Temp.Level      = fields[1].Get<uint32>();
            Temp.Count      = fields[2].Get<uint32>();
            Temp.RewId      = fields[3].Get<uint32>();
            for (uint8 i = 0; i < 5; ++i)
                Temp.Auras[i] = fields[4 + i].Get<uint32>();
            NpAuraVector.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query("SELECT `物品ID`, `目标等级`, `概率` FROM `_物品_无补丁升级等级`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 Entry = fields[0].Get<uint32>();
            NpToLevelTemplate Temp;
            Temp.level  = fields[1].Get<uint32>();
            Temp.chance = fields[2].Get<float>();
            NpToLevelMap.insert(std::make_pair(Entry, Temp));
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `源模板索引`, `目标模板索引`, `需求等级`, `奖励模板ID` FROM `_物品_无补丁合成`"))
    {
        do
        {
            Field* fields = result->Fetch();
            NpSameTemplate Temp;
            Temp.SrcTempIndex    = fields[0].Get<uint32>();
            Temp.TargetTempIndex = fields[1].Get<uint32>();
            Temp.MeetLevel       = fields[2].Get<uint32>();
            Temp.RewId           = fields[3].Get<uint32>();
            NpSameTempIndexVector.push_back(Temp);
        } while (result->NextRow());
    }

    LoadMap();
}

void NoPatchItem::LoadMap()
{
    MapNpVector.clear();
    MapNpTempMap.clear();
    MapNpStatModVector.clear();
    MapNpEnchantVector.clear();
    MapNpWeaponVector.clear();

    QueryResult result;

    if (result = WorldDatabase.Query(
            "SELECT `地图ID`, `难度`, `挑战等级`, `模板索引`, `概率` FROM `_物品_无补丁地图`"))
    {
        do
        {
            Field* fields = result->Fetch();
            MapNpTemplate Temp;
            Temp.MapId       = fields[0].Get<uint32>();
            Temp.Diff        = Difficulty(fields[1].Get<uint8>());
            Temp.ChallengeLv = fields[2].Get<uint32>();
            Temp.TempIndex   = fields[3].Get<uint32>();
            Temp.Chance      = fields[4].Get<float>();
            MapNpVector.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `模板索引`, `品质`, `物品等级`, `附魔索引`, `后缀`, `等级索引`, `属性修正索引`, "
            "`属性追加数据`, `属性覆盖数据`, `技能组索引`, `技能数量`, `武器索引`, `出售奖励ID`, `前缀` "
            "FROM `_物品_无补丁地图模板`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 TempIndex = fields[0].Get<uint32>();
            MapNpTempTemplate Temp;
            Temp.Quality      = fields[1].Get<uint32>();
            Temp.ItemLevel    = fields[2].Get<uint32>();
            Temp.EnchantIndex = fields[3].Get<uint32>();
            Temp.Suffix       = fields[4].Get<std::string>();
            Temp.LevelIndex   = fields[5].Get<uint32>();
            Temp.StatModIndex = fields[6].Get<uint32>();

            // `属性追加数据` / `属性覆盖数据` 格式: `类型,值#类型,值` (旧核心用双层 Tokenizer 切)
            std::string const statAddText = fields[7].Get<std::string>();
            for (std::string_view const entry : NpTokenize(statAddText, '#'))
            {
                std::string const pairText(entry);
                std::vector<std::string_view> const data = NpTokenize(pairText, ',');
                if (data.size() > 1)
                    Temp.StatAddMap.insert(std::make_pair(uint32(NpAtoi(data[0])), uint32(NpAtoi(data[1]))));
            }

            std::string const statOverText = fields[8].Get<std::string>();
            for (std::string_view const entry : NpTokenize(statOverText, '#'))
            {
                std::string const pairText(entry);
                std::vector<std::string_view> const data = NpTokenize(pairText, ',');
                if (data.size() > 1)
                    Temp.StatOverMap.insert(std::make_pair(uint32(NpAtoi(data[0])), uint32(NpAtoi(data[1]))));
            }

            Temp.SpellIndex  = fields[9].Get<int32>();
            Temp.SpellCount  = fields[10].Get<uint32>();
            if (Temp.SpellCount > MAX_ITEM_PROTO_SPELLS)
                Temp.SpellCount = MAX_ITEM_PROTO_SPELLS;
            Temp.WeaponIndex = fields[11].Get<uint32>();
            Temp.SellRewId   = fields[12].Get<uint32>();
            Temp.Prefix      = fields[13].Get<std::string>();
            MapNpTempMap.insert(std::make_pair(TempIndex, Temp));
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `属性修正索引`, `属性类型`, `最小值`, `最大值` FROM `_物品_无补丁地图属性修正`"))
    {
        do
        {
            Field* fields = result->Fetch();
            MapNpStatModTemplate Temp;
            Temp.StatModIndex = fields[0].Get<uint32>();
            Temp.StatType     = fields[1].Get<uint32>();
            Temp.ModStatMin   = fields[2].Get<float>();
            Temp.ModStatMax   = fields[3].Get<float>();
            MapNpStatModVector.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `附魔索引`, `槽位`, `附魔组模板ID` FROM `_物品_无补丁地图附魔`"))
    {
        do
        {
            Field* fields = result->Fetch();
            MapNpEnchantTemplate Temp;
            Temp.EnchantIndex   = fields[0].Get<uint32>();
            Temp.Slot           = fields[1].Get<uint8>();
            Temp.EnchantGroupId = fields[2].Get<uint32>();
            MapNpEnchantVector.push_back(Temp);
        } while (result->NextRow());
    }

    if (result = WorldDatabase.Query(
            "SELECT `武器索引`, `子类别`, `最小伤害倍率`, `最大伤害倍率`, `最小伤害下限`, `最小伤害上限`, "
            "`最大伤害下限`, `最大伤害上限`, `最小攻速`, `最大攻速` FROM `_物品_无补丁地图武器`"))
    {
        do
        {
            Field* fields = result->Fetch();
            MapNpWeaponTemplate Temp;
            Temp.WeaponIndex    = fields[0].Get<uint32>();
            Temp.SubClass       = fields[1].Get<uint8>();
            Temp.MinDamageMod   = fields[2].Get<float>();
            Temp.MaxDamageMod   = fields[3].Get<float>();
            if (Temp.MaxDamageMod < Temp.MinDamageMod)
                Temp.MaxDamageMod = Temp.MinDamageMod;
            Temp.Damage.MinDamageMin = fields[4].Get<uint32>();
            Temp.Damage.MinDamageMax = fields[5].Get<uint32>();
            if (Temp.Damage.MinDamageMax < Temp.Damage.MinDamageMin)
                Temp.Damage.MinDamageMax = Temp.Damage.MinDamageMin;
            Temp.Damage.MaxDamageMin = fields[6].Get<uint32>();
            Temp.Damage.MaxDamageMax = fields[7].Get<uint32>();
            if (Temp.Damage.MaxDamageMax < Temp.Damage.MaxDamageMin)
                Temp.Damage.MaxDamageMax = Temp.Damage.MaxDamageMin;
            Temp.Delay.MinDelay = fields[8].Get<uint32>();
            Temp.Delay.MaxDelay = fields[9].Get<uint32>();
            if (Temp.Delay.MaxDelay < Temp.Delay.MinDelay)
                Temp.Delay.MaxDelay = Temp.Delay.MinDelay;
            MapNpWeaponVector.push_back(Temp);
        } while (result->NextRow());
    }
}

// ==================================================================================================
// 算法层
// ==================================================================================================
bool NoPatchItem::CalBase(uint32 entry, uint32& SrcIndex, uint32& SpellIndex, uint32& SpellCount,
                          uint32& StatIndex, uint32& StatCount, uint32& minDamage, uint32& maxDamage,
                          uint32& delay, std::string& Suffix, uint32& ItemLvel, int32& Quality)
{
    auto itr = NpMap.find(entry);

    if (itr != NpMap.end())
    {
        SrcIndex   = itr->second.SrcIndex;
        SpellIndex = itr->second.SpellIndex;
        SpellCount = itr->second.SpellCount;
        StatIndex  = itr->second.StatIndex;
        StatCount  = itr->second.StatCount;
        minDamage  = NpUrand(itr->second.Damage.MinDamageMin, itr->second.Damage.MinDamageMax);
        maxDamage  = NpUrand(itr->second.Damage.MaxDamageMin, itr->second.Damage.MaxDamageMax);
        delay      = NpUrand(itr->second.Delay.MinDelay, itr->second.Delay.MaxDelay);
        Suffix     = itr->second.Suffix;
        Quality    = itr->second.Quality;
        ItemLvel   = itr->second.ItemLevel;
        return true;
    }
    return false;
}

bool NoPatchItem::CalLevel(Item* item, uint32& L_ReqId, float& L_Chance, uint32& L_SpellIndex,
                           uint32& L_AddSpellCount, uint32& L_StatIndex, uint32& L_AddStatCount,
                           uint8& L_LevelStatModIndex, NpLevelTypes& L_DamageLevelType, float& L_DamageValue,
                           std::string& L_Suffix, uint32& L_ItemLvel, uint32& L_Quality, uint32& L_EnchantIndex)
{
    NpItemState* state = GetState(item);
    if (!state)
        return false;

    if (state->mapData > 0)
    {
        auto itr = MapNpTempMap.find(state->tempIndex);

        if (itr != MapNpTempMap.end())
        {
            for (auto i = NpLevelVec.begin(); i != NpLevelVec.end(); ++i)
            {
                if (itr->second.LevelIndex == i->LevelIndex && GetMapLevelNow(state->mapData) == i->Level)
                {
                    L_ReqId             = i->ReqId;
                    L_Chance            = i->Chance;
                    L_SpellIndex        = i->SpellIndex;
                    L_AddSpellCount     = i->AddSpellCount;
                    L_StatIndex         = i->StatIndex;
                    L_AddStatCount      = i->AddStatCount;
                    L_LevelStatModIndex = i->LevelStatModIndex;
                    L_DamageLevelType   = i->DamageLevelType;
                    L_DamageValue       = i->DamageValue;
                    L_Suffix            = i->Suffix;
                    L_ItemLvel          = i->ItemLevel;
                    L_Quality           = i->Quality;
                    L_EnchantIndex      = i->EnchantIndex;
                    return true;
                }
            }
        }
    }

    if (state->levelData > 0 && state->mapData == 0)
    {
        uint64 LevelData = state->levelData;
        uint32 LevelEntry = GetLevelEntry(LevelData);
        uint8  LevelNow   = GetLevelNow(LevelData);

        auto iter = NpMap.find(LevelEntry);

        if (iter != NpMap.end())
        {
            for (auto i = NpLevelVec.begin(); i != NpLevelVec.end(); ++i)
            {
                if (LevelNow == i->Level && iter->second.LevelIndex == i->LevelIndex)
                {
                    L_ReqId             = i->ReqId;
                    L_Chance            = i->Chance;
                    L_SpellIndex        = i->SpellIndex;
                    L_AddSpellCount     = i->AddSpellCount;
                    L_StatIndex         = i->StatIndex;
                    L_AddStatCount      = i->AddStatCount;
                    L_LevelStatModIndex = i->LevelStatModIndex;
                    L_DamageLevelType   = i->DamageLevelType;
                    L_DamageValue       = i->DamageValue;
                    L_Suffix            = i->Suffix;
                    L_ItemLvel          = i->ItemLevel;
                    L_Quality           = i->Quality;
                    L_EnchantIndex      = i->EnchantIndex;
                    return true;
                }
            }
        }
    }

    return false;
}

bool NoPatchItem::GetExchange(Item* item, uint32& L_ReqId, float& L_Chance)
{
    NpItemState* state = GetState(item);
    if (!state)
        return false;

    if (state->mapData > 0)
    {
        auto itr = MapNpTempMap.find(state->tempIndex);

        if (itr != MapNpTempMap.end())
        {
            for (auto i = NpLevelVec.begin(); i != NpLevelVec.end(); ++i)
            {
                if (itr->second.LevelIndex == i->LevelIndex && GetMapLevelNow(state->mapData) == i->Level)
                {
                    L_ReqId  = i->ReqId;
                    L_Chance = i->Chance;
                    return true;
                }
            }
        }
    }

    if (state->levelData > 0 && state->mapData == 0)
    {
        uint64 LevelData = state->levelData;
        uint32 LevelEntry = GetLevelEntry(LevelData);
        uint8  LevelNow   = GetLevelNow(LevelData);

        auto iter = NpMap.find(LevelEntry);

        if (iter != NpMap.end())
        {
            for (auto i = NpLevelVec.begin(); i != NpLevelVec.end(); ++i)
            {
                if (LevelNow == i->Level && iter->second.LevelIndex == i->LevelIndex)
                {
                    L_ReqId  = i->ReqId;
                    L_Chance = i->Chance;
                    return true;
                }
            }
        }
    }

    return false;
}

uint32 NoPatchItem::GetSellRewId(Item* item)
{
    NpItemState* state = GetState(item);
    if (!state)
        return 0;

    auto iter = MapNpTempMap.find(state->tempIndex);
    if (iter != MapNpTempMap.end())
        return iter->second.SellRewId;

    return 0;
}

std::string NoPatchItem::GetPrefix(Item* item)
{
    NpItemState* state = GetState(item);
    if (!state)
        return "";

    uint32 ItemStatType = MAX_ITEM_MOD;
    int32 max = 0;

    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        if (state->stats[i].ItemStatValue > max)
            max = state->stats[i].ItemStatValue;

    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        if (state->stats[i].ItemStatValue == max && state->stats[i].ItemStatValue != 0)
            ItemStatType = state->stats[i].ItemStatType;

    auto itr = NpPrefixMap.find(ItemStatType);

    if (itr != NpPrefixMap.end())
        return itr->second;

    return "";
}

namespace
{
    bool SrcSort(NpSrcTemplate const& a, NpSrcTemplate const& b) { return a.SrcChance < b.SrcChance; }
    bool StatSort(NpStatTemplate const& a, NpStatTemplate const& b) { return a.StatChance < b.StatChance; }
    bool SpellSort(NpSpellTemplate const& a, NpSpellTemplate const& b) { return a.SpellChance < b.SpellChance; }
    bool PairWeightSort(std::pair<int, float> const& x, std::pair<int, float> const& y) { return x.second < y.second; }
}

uint32 NoPatchItem::GetRandomSrcEntry(uint32 SrcIndex)
{
    if (NpSrcVec.empty())
        return 0;

    uint32 srcEntry = 0;
    std::vector<NpSrcTemplate> vtMap;

    for (size_t i = 0; i < NpSrcVec.size(); ++i)
        if (SrcIndex == NpSrcVec[i].SrcIndex)
            vtMap.push_back(NpSrcVec[i]);

    if (vtMap.empty())
        return srcEntry;

    std::sort(vtMap.begin(), vtMap.end(), SrcSort);

    float sum = 0;
    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
        sum += it->SrcChance;

    float rand = frand(0, sum);

    sum = 0;
    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
    {
        sum += it->SrcChance;
        if (rand < sum)
        {
            srcEntry = it->SrcEntry;
            break;
        }
    }

    return srcEntry;
}

uint32 NoPatchItem::GetRandomTempIndex(uint32 MapId, Difficulty Diff, uint32 ChallengeLv)
{
    if (MapNpVector.empty())
        return 0;

    uint32 TempIndex = 0;
    std::vector<std::pair<int, float>> vtMap;

    for (auto it = MapNpVector.begin(); it != MapNpVector.end(); ++it)
        if (it->MapId == MapId && it->Diff == Diff && it->ChallengeLv == ChallengeLv)
            vtMap.push_back(std::make_pair(int(it->TempIndex), it->Chance));

    std::sort(vtMap.begin(), vtMap.end(), PairWeightSort);

    float sum = 0;
    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
        sum += it->second;

    float rand = frand(0, sum);

    sum = 0;
    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
    {
        sum += it->second;
        if (rand <= sum)
        {
            TempIndex = uint32(it->first);
            break;
        }
    }

    return TempIndex;
}

_Spell NoPatchItem::GetRandomSpell(_Spell Spells[MAX_ITEM_PROTO_SPELLS], uint32 SpellIndex)
{
    _Spell Spell;
    Spell.SpellCategory         = 0;
    Spell.SpellCategoryCooldown = -1;
    Spell.SpellCharges          = 0;
    Spell.SpellCooldown         = -1;
    Spell.SpellId               = 0;
    Spell.SpellPPMRate          = 0;
    Spell.SpellTrigger          = 0;

    if (NpSpellVec.empty())
        return Spell;

    std::vector<NpSpellTemplate> vtMap;

    for (size_t i = 0; i < NpSpellVec.size(); ++i)
        if (SpellIndex == NpSpellVec[i].SpellIndex)
        {
            bool exsit = false;
            for (uint8 j = 0; j < MAX_ITEM_PROTO_SPELLS; ++j)
                if (NpSpellVec[i].Spell.SpellId == Spells[j].SpellId)
                    exsit = true;

            if (!exsit)
                vtMap.push_back(NpSpellVec[i]);
        }

    if (vtMap.empty())
        return Spell;

    std::sort(vtMap.begin(), vtMap.end(), SpellSort);

    float total = 0;
    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
        total += it->SpellChance;

    float rand = frand(0, total);
    float sum = 0;

    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
    {
        sum += it->SpellChance;
        if (rand < sum)
            return it->Spell;
    }

    return Spell;
}

_ItemStat NoPatchItem::GetRandomStat(uint32 StatIndex)
{
    _ItemStat Stat;
    Stat.ItemStatType  = 0;
    Stat.ItemStatValue = 0;

    if (NpStatVec.empty())
        return Stat;

    std::vector<NpStatTemplate> vtMap;

    for (size_t i = 0; i < NpStatVec.size(); ++i)
        if (StatIndex == NpStatVec[i].StatIndex)
            vtMap.push_back(NpStatVec[i]);

    if (vtMap.empty())
        return Stat;

    std::sort(vtMap.begin(), vtMap.end(), StatSort);

    float sum = 0;
    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
        sum += it->StatChance;

    float rand = frand(0, sum);
    sum = 0;

    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
    {
        sum += it->StatChance;
        if (rand < sum)
        {
            Stat.ItemStatType  = it->Stat.ItemStatType;
            Stat.ItemStatValue = int32(NpUrand(uint32(it->Stat.ItemStatMinValue), uint32(it->Stat.ItemStatMaxValue)));
            break;
        }
    }

    return Stat;
}

void NoPatchItem::MergeStat(_ItemStat (&Stats)[MAX_ITEM_PROTO_STATS])
{
    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
    {
        for (uint8 j = i + 1; j < MAX_ITEM_PROTO_STATS; ++j)
        {
            if (Stats[i].ItemStatType == Stats[j].ItemStatType)
            {
                Stats[i].ItemStatValue += Stats[j].ItemStatValue;
                Stats[j].ItemStatType  = 0;
                Stats[j].ItemStatValue = 0;
            }
        }
    }
}

uint32 NoPatchItem::GetCreateEnchantId(uint32 EnchantIndex, uint8 Slot)
{
    uint32 EnchantGroupId = 0;

    for (auto itr = MapNpEnchantVector.begin(); itr != MapNpEnchantVector.end(); ++itr)
        if (itr->EnchantIndex == EnchantIndex && itr->Slot == Slot)
            EnchantGroupId = itr->EnchantGroupId;

    if (EnchantGroupId == 0)
        return 0;

    // 旧核心读全局 `EnchantGroupVec`; 新核心该表已改 RCU-lite 双缓冲并移入 ItemMod.cpp 匿名命名空间,
    // 跨文件读者必须走公开访问器。★ 每个函数只取一次引用(find 与 end 必须来自同一张表)。
    std::vector<EnchantGroupTemplate> const& enchantGroups = ItemMod::GetEnchantGroupTable();

    std::unordered_map<uint32, float> EnchantIdMap;
    for (size_t i = 0; i < enchantGroups.size(); ++i)
        if (EnchantGroupId == enchantGroups[i].groupId)
            EnchantIdMap.insert(std::make_pair(enchantGroups[i].enchantId, enchantGroups[i].chance));

    std::vector<std::pair<int, float>> vtMap;
    for (auto it = EnchantIdMap.begin(); it != EnchantIdMap.end(); ++it)
        vtMap.push_back(std::make_pair(int(it->first), it->second));

    std::sort(vtMap.begin(), vtMap.end(), PairWeightSort);

    float sum = 0;
    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
        sum += it->second;

    float rand = frand(0, sum);
    sum = 0;

    for (auto it = vtMap.begin(); it != vtMap.end(); ++it)
    {
        sum += it->second;
        if (rand <= sum)
            return uint32(it->first);
    }

    return 0;
}

void NoPatchItem::GetMapPrefixSuffix(Item* item, std::string& prefix, std::string& suffix)
{
    NpItemState* state = GetState(item);
    if (!state)
        return;

    auto iter = MapNpTempMap.find(state->tempIndex);
    if (iter != MapNpTempMap.end())
    {
        prefix = iter->second.Prefix;
        suffix = iter->second.Suffix;
    }
}

int32 NoPatchItem::GetLevelStat(uint32 LevelStatModIndex, uint32 type, int32 value)
{
    for (auto itr = NpLevelStatModVec.begin(); itr != NpLevelStatModVec.end(); ++itr)
    {
        if (LevelStatModIndex == itr->LevelStatModIndex && type == itr->StatType)
        {
            if (itr->ModType == TYPE_MUI_VALUE)
                return int32(value * itr->StatValue);
            else
                return int32(value + itr->StatValue);
        }
    }

    return value;
}

uint32 NoPatchItem::GetLevelIndex(Item* item)
{
    NpItemState* state = GetState(item);
    if (!state)
        return 0;

    if (state->mapData > 0)
    {
        auto itr = MapNpTempMap.find(state->tempIndex);
        if (itr != MapNpTempMap.end())
            return itr->second.LevelIndex;
    }

    if (state->levelData > 0 && state->mapData == 0)
    {
        uint32 LevelEntry = GetLevelEntry(state->levelData);
        auto iter = NpMap.find(LevelEntry);
        if (iter != NpMap.end())
            return iter->second.LevelIndex;
    }

    return 0;
}

bool NoPatchItem::CanOpenItem(Player* player)
{
    if (!player)
        return true;

    Map* map = player->GetMap();
    if (!map)
        return true;

    uint32 challengeLv = sCF->GetMapChallengeLevel(map);

    for (auto itr = MapNpVector.begin(); itr != MapNpVector.end(); ++itr)
        if (map->GetId() == itr->MapId && map->GetDifficulty() == itr->Diff && challengeLv == itr->ChallengeLv)
            return false;

    return true;
}

// ==================================================================================================
// 动作层
// ==================================================================================================
bool NoPatchItem::Create(Player* owner, Item* item)
{
    if (GetState(item))
        return false;

    uint32 entry = item->GetEntry();

    uint32 SrcIndex = 0;
    uint32 SpellIndex = 0;
    uint32 SpellCount = 0;
    uint32 StatIndex = 0;
    uint32 StatCount = 0;
    uint32 MinDamage = 0;
    uint32 MaxDamage = 0;
    uint32 Delay = 0;
    std::string Suffix = "";
    int32 Quality = 0;
    uint32 ItemLevel = 300;

    if (!CalBase(entry, SrcIndex, SpellIndex, SpellCount, StatIndex, StatCount, MinDamage, MaxDamage, Delay,
                 Suffix, ItemLevel, Quality))
        return false;

    uint32 srcEntry = SrcIndex == 0 ? entry : GetRandomSrcEntry(SrcIndex);

    ItemTemplate const* srcTemp = sObjectMgr->GetItemTemplate(srcEntry);
    if (!srcTemp)
        return false;

    // 旧核心 `owner->AddItemById(...)`; 新核心无该方法, 走本模块既有的 ItemMod::AddItem
    // (它内部是 CanStoreNewItem + StoreNewItem, 背包满时发提示并返回 nullptr)。
    Item* pItem = (Quality < 0) ? sItemMod->AddItem(owner, entry, 1) : sItemMod->AddItem(owner, srcEntry, 1);
    if (!pItem)
        return false;

    uint32 const newGuidLow = pItem->GetGUID().GetCounter();
    NpItemState& state = CreateState(newGuidLow, entry);

    if (Quality < 0)
    {
        state.name      = srcTemp->Name1 + Suffix;
        state.levelData = GetLevelData(entry, 1, srcTemp->Quality, ItemLevel);

        _Spell NewSpells[MAX_ITEM_PROTO_SPELLS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            NewSpells[i] = srcTemp->Spells[i];

        uint32 count = 0;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            if (count >= SpellCount)
                continue;

            if (NewSpells[i].SpellId == 0)
            {
                NewSpells[i] = GetRandomSpell(NewSpells, SpellIndex);
                ++count;
            }
        }

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            state.spells[i] = NewSpells[i];

        // 旧核心这里写了两遍(先写 pItem->Stats 再写 NewStats), 前一遍是死写, 这里只保留后一遍
        _ItemStat NewStats[MAX_ITEM_PROTO_STATS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        {
            NewStats[i] = srcTemp->ItemStat[i];
            NewStats[i].ItemStatValue = srcTemp->ItemStat[i].ItemStatValue * std::abs(Quality);
        }

        count = 0;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        {
            if (count >= StatCount)
                continue;

            if (NewStats[i].ItemStatType == 0 && NewStats[i].ItemStatValue == 0)
            {
                NewStats[i] = GetRandomStat(StatIndex);
                ++count;
            }
        }

        MergeStat(NewStats);

        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
            state.stats[i] = NewStats[i];

        state.damages[0].DamageMin = float(srcTemp->Damage[0].DamageMin);
        state.damages[0].DamageMax = float(srcTemp->Damage[0].DamageMax);
        state.delay = srcTemp->Delay;
    }
    else
    {
        state.name      = srcTemp->Name1 + Suffix;
        state.levelData = GetLevelData(entry, 1, uint32(Quality), ItemLevel);

        for (uint32 i = 0; i < SpellCount; ++i)
            state.spells[i] = GetRandomSpell(state.spells, SpellIndex);

        for (uint32 i = 0; i < StatCount; ++i)
            state.stats[i] = GetRandomStat(StatIndex);

        MergeStat(state.stats);

        state.name = GetPrefix(pItem) + state.name;

        state.damages[0].DamageMin = float(MinDamage);
        state.damages[0].DamageMax = float(MaxDamage);
        state.delay = Delay;
    }

    // 走私通道 1: 让 item link 带上伪 entry(客户端据此单独缓存一份 item 信息)
    pItem->SetUInt32Value(ITEM_FIELD_PROPERTY_SEED, GetQueryId(pItem));
    pItem->SetState(ITEM_CHANGED, owner);

    SaveState(newGuidLow);

    // 摧毁原物品, 并清掉它的状态(若有)
    RemoveState(item->GetGUID().GetCounter());
    owner->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);

    return true;
}

bool NoPatchItem::Create(Map* map, Item* item)
{
    if (!map || !item)
        return false;

    if (GetState(item))
        return false;

    ItemTemplate const* proto = item->GetTemplate();
    if (!proto)
        return false;

    if (proto->Class != ITEM_CLASS_WEAPON && proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_CONTAINER)
        return false;

    uint32 const challengeLv = sCF->GetMapChallengeLevel(map);

    uint32 TempIndex = GetRandomTempIndex(map->GetId(), map->GetDifficulty(), challengeLv);

    auto itr = MapNpTempMap.find(TempIndex);

    if (itr == MapNpTempMap.end())
        return false;

    uint32 const guidLow = item->GetGUID().GetCounter();
    NpItemState& state = CreateState(guidLow, item->GetEntry());

    state.name      = proto->Name1 + itr->second.Suffix;
    if (itr->second.Quality > 0)
        state.levelData = GetLevelData(item->GetEntry(), 1, itr->second.Quality, itr->second.ItemLevel);
    else
        state.levelData = GetLevelData(item->GetEntry(), 1, proto->Quality, itr->second.ItemLevel);

    state.mapData   = GetMapData(map->GetId(), 1, uint8(map->GetDifficulty()), challengeLv);
    state.tempIndex = TempIndex;

    // 产生技能
    if (itr->second.SpellIndex > 0)
    {
        _Spell NewSpells[MAX_ITEM_PROTO_SPELLS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            NewSpells[i] = proto->Spells[i];

        uint32 count = 0;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            if (count >= itr->second.SpellCount)
                continue;

            if (NewSpells[i].SpellId == 0)
            {
                NewSpells[i] = GetRandomSpell(NewSpells, uint32(itr->second.SpellIndex));
                ++count;
            }
        }

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            state.spells[i] = NewSpells[i];
    }
    // 额外技能(负索引 = 追加到前 N 个槽位, 不避开已有)
    else if (itr->second.SpellIndex < 0)
    {
        for (uint32 i = 0; i < itr->second.SpellCount; ++i)
            state.spells[i] = GetRandomSpell(state.spells, uint32(std::abs(itr->second.SpellIndex)));
    }
    else
    {
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            state.spells[i] = proto->Spells[i];
    }

    // 原属性 × 地图属性修正倍率
    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        state.stats[i] = proto->ItemStat[i];

    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
    {
        uint32 StatType = state.stats[i].ItemStatType;

        for (auto it = MapNpStatModVector.begin(); it != MapNpStatModVector.end(); ++it)
        {
            if (it->StatModIndex == itr->second.StatModIndex && it->StatType == StatType &&
                state.stats[i].ItemStatValue > 0)
            {
                float mod = NpFrand(it->ModStatMin, it->ModStatMax);
                state.stats[i].ItemStatValue = int32(state.stats[i].ItemStatValue * mod);
                break;
            }
        }
    }

    // 附加额外属性 / 覆盖属性
    if (itr->second.StatOverMap.empty())
    {
        _ItemStat NewStats[MAX_ITEM_PROTO_STATS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
            NewStats[i] = state.stats[i];

        uint32 total = 0;

        for (auto it = itr->second.StatAddMap.begin(); it != itr->second.StatAddMap.end(); ++it)
        {
            if (total >= MAX_ITEM_PROTO_STATS)
                continue;

            uint32 count = 0;
            for (uint32 i = total; i < MAX_ITEM_PROTO_STATS; ++i)
            {
                if (count >= it->second)
                    continue;

                if (NewStats[i].ItemStatType == 0 && NewStats[i].ItemStatValue == 0)
                {
                    NewStats[i] = GetRandomStat(it->first);
                    ++count;
                    ++total;
                }
            }
        }

        MergeStat(NewStats);

        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
            state.stats[i] = NewStats[i];
    }
    else
    {
        _ItemStat NewStats[MAX_ITEM_PROTO_STATS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        {
            NewStats[i].ItemStatType  = 0;
            NewStats[i].ItemStatValue = 0;
        }

        uint32 total = 0;

        for (auto it = itr->second.StatOverMap.begin(); it != itr->second.StatOverMap.end(); ++it)
        {
            if (total >= MAX_ITEM_PROTO_STATS)
                continue;

            uint32 count = 0;
            for (uint32 i = total; i < MAX_ITEM_PROTO_STATS; ++i)
            {
                if (count >= it->second)
                    continue;

                if (NewStats[i].ItemStatType == 0 && NewStats[i].ItemStatValue == 0)
                {
                    NewStats[i] = GetRandomStat(it->first);
                    ++count;
                    ++total;
                }
            }
        }

        MergeStat(NewStats);

        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
            state.stats[i] = NewStats[i];
    }

    // 产生随机附魔
    for (uint8 slot = PROP_ENCHANTMENT_SLOT_0; slot < MAX_ENCHANTMENT_SLOT; ++slot)
    {
        uint32 enchant_id = GetCreateEnchantId(itr->second.EnchantIndex, uint8(slot - 6));

        if (enchant_id == 0)
            continue;

        if (sSpellItemEnchantmentStore.LookupEntry(enchant_id))
            item->SetEnchantment(EnchantmentSlot(slot), enchant_id, 0, 0);
    }

    state.damages[0].DamageMin = float(proto->Damage[0].DamageMin);
    state.damages[0].DamageMax = float(proto->Damage[0].DamageMax);
    state.delay = proto->Delay;

    if (proto->Class == ITEM_CLASS_WEAPON)
    {
        for (auto i = MapNpWeaponVector.begin(); i != MapNpWeaponVector.end(); ++i)
        {
            if (itr->second.WeaponIndex == i->WeaponIndex && proto->SubClass == i->SubClass)
            {
                state.damages[0].DamageMin *= i->MinDamageMod;
                state.damages[0].DamageMax *= i->MaxDamageMod;

                uint32 min = NpUrand(i->Damage.MinDamageMin, i->Damage.MinDamageMax);
                uint32 max = NpUrand(i->Damage.MaxDamageMin, i->Damage.MaxDamageMax);

                if (min != 0 && max != 0)
                {
                    if (max < min)
                        max = min;

                    state.damages[0].DamageMin = float(min);
                    state.damages[0].DamageMax = float(max);
                }

                uint32 delay = NpUrand(i->Delay.MinDelay, i->Delay.MaxDelay);

                if (delay != 0)
                    state.delay = delay;
                else
                    state.delay = proto->Delay;

                break;
            }
        }
    }

    item->SetUInt32Value(ITEM_FIELD_PROPERTY_SEED, GetQueryId(item));
    if (Player* itemOwner = item->GetOwner())
        item->SetState(ITEM_CHANGED, itemOwner);

    SaveState(guidLow);

    return true;
}

Item* NoPatchItem::GetSameItem(Player* owner, Item* item)
{
    NpItemState* state = GetState(item);
    if (!state)
        return nullptr;

    uint8 level = GetLevelNow(state->levelData);
    uint32 const guid = item->GetGUID().GetCounter();

    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        if (Item* pItem = owner->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            if (NpItemState* other = GetState(pItem))
                if (pItem->GetGUID().GetCounter() != guid && pItem->GetEntry() == item->GetEntry() &&
                    GetLevelNow(other->levelData) == level)
                    return pItem;

    for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
        if (Item* pItem = owner->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            if (NpItemState* other = GetState(pItem))
                if (pItem->GetGUID().GetCounter() != guid && pItem->GetEntry() == item->GetEntry() &&
                    GetLevelNow(other->levelData) == level)
                    return pItem;

    for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
        if (Bag* pBag = owner->GetBagByPos(i))
            for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                if (Item* pItem = owner->GetItemByPos(i, uint8(j)))
                    if (NpItemState* other = GetState(pItem))
                        if (pItem->GetGUID().GetCounter() != guid && pItem->GetEntry() == item->GetEntry() &&
                            GetLevelNow(other->levelData) == level)
                            return pItem;

    return nullptr;
}

bool NoPatchItem::CanCompound(Item* item)
{
    NpItemState* state = GetState(item);
    if (!state)
        return false;

    uint32 level = GetLevelNow(state->levelData) - 1;

    for (auto itr = NpSameTempIndexVector.begin(); itr != NpSameTempIndexVector.end(); ++itr)
        if (itr->MeetLevel == level && itr->SrcTempIndex == state->tempIndex)
            return true;

    return false;
}

void NoPatchItem::GetTargetTemp(Item* item, uint32& TargetTempIndex, uint32& RewId)
{
    NpItemState* state = GetState(item);
    if (!state)
        return;

    uint32 level = GetLevelNow(state->levelData) - 1;

    for (auto itr = NpSameTempIndexVector.begin(); itr != NpSameTempIndexVector.end(); ++itr)
        if (itr->MeetLevel == level && itr->SrcTempIndex == state->tempIndex)
        {
            TargetTempIndex = itr->TargetTempIndex;
            RewId           = itr->RewId;
        }
}

bool NoPatchItem::Compound(Player* owner, Item* item1)
{
    NpItemState* state1 = GetState(item1);
    if (!state1)
    {
        ChatHandler(owner->GetSession()).SendNotification(std::string_view("不是NoPathItem"));
        return false;
    }

    ItemTemplate const* proto = item1->GetTemplate();
    if (!proto)
        return false;

    uint32 TempIndex = 0;
    uint32 RewId = 0;

    GetTargetTemp(item1, TempIndex, RewId);

    if (TempIndex == 0)
        return false;

    Item* item2 = GetSameItem(owner, item1);

    if (!item2)
    {
        ChatHandler(owner->GetSession()).SendNotification(std::string_view("未找到完全相同的两件物品"));
        return false;
    }

    auto itr = MapNpTempMap.find(TempIndex);

    if (itr == MapNpTempMap.end())
        return false;

    Item* item = sItemMod->AddItem(owner, item1->GetEntry(), item1->GetCount());
    if (!item)
        return false;

    uint32 const guidLow = item->GetGUID().GetCounter();
    NpItemState& state = CreateState(guidLow, item->GetEntry());

    state.name = proto->Name1 + itr->second.Suffix;

    if (itr->second.Quality > 0)
        state.levelData = GetLevelData(item->GetEntry(), 1, itr->second.Quality, itr->second.ItemLevel);
    else
        state.levelData = GetLevelData(item->GetEntry(), 1, proto->Quality, itr->second.ItemLevel);

    state.mapData   = GetMapData(1, 1, 0, 0);
    state.tempIndex = TempIndex;

    // 产生技能
    if (itr->second.SpellIndex > 0)
    {
        _Spell NewSpells[MAX_ITEM_PROTO_SPELLS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            NewSpells[i] = proto->Spells[i];

        uint32 count = 0;
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            if (count >= itr->second.SpellCount)
                continue;

            if (NewSpells[i].SpellId == 0)
            {
                NewSpells[i] = GetRandomSpell(NewSpells, uint32(itr->second.SpellIndex));
                ++count;
            }
        }

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            state.spells[i] = NewSpells[i];
    }
    else if (itr->second.SpellIndex < 0)
    {
        for (uint32 i = 0; i < itr->second.SpellCount; ++i)
            state.spells[i] = GetRandomSpell(state.spells, uint32(std::abs(itr->second.SpellIndex)));
    }
    else
    {
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
            state.spells[i] = proto->Spells[i];
    }

    // 原属性 × 修正倍率
    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        state.stats[i] = proto->ItemStat[i];

    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
    {
        uint32 StatType = state.stats[i].ItemStatType;

        for (auto it = MapNpStatModVector.begin(); it != MapNpStatModVector.end(); ++it)
        {
            if (it->StatModIndex == itr->second.StatModIndex && it->StatType == StatType &&
                state.stats[i].ItemStatValue > 0)
            {
                float mod = NpFrand(it->ModStatMin, it->ModStatMax);
                state.stats[i].ItemStatValue = int32(state.stats[i].ItemStatValue * mod);
                break;
            }
        }
    }

    // 附加额外属性 / 覆盖属性
    if (itr->second.StatOverMap.empty())
    {
        _ItemStat NewStats[MAX_ITEM_PROTO_STATS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
            NewStats[i] = state.stats[i];

        uint32 total = 0;

        for (auto it = itr->second.StatAddMap.begin(); it != itr->second.StatAddMap.end(); ++it)
        {
            if (total >= MAX_ITEM_PROTO_STATS)
                continue;

            uint32 count = 0;
            for (uint32 i = total; i < MAX_ITEM_PROTO_STATS; ++i)
            {
                if (count >= it->second)
                    continue;

                if (NewStats[i].ItemStatType == 0 && NewStats[i].ItemStatValue == 0)
                {
                    NewStats[i] = GetRandomStat(it->first);
                    ++count;
                    ++total;
                }
            }
        }

        MergeStat(NewStats);

        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
            state.stats[i] = NewStats[i];
    }
    else
    {
        _ItemStat NewStats[MAX_ITEM_PROTO_STATS];
        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        {
            NewStats[i].ItemStatType  = 0;
            NewStats[i].ItemStatValue = 0;
        }

        uint32 total = 0;

        for (auto it = itr->second.StatOverMap.begin(); it != itr->second.StatOverMap.end(); ++it)
        {
            if (total >= MAX_ITEM_PROTO_STATS)
                continue;

            uint32 count = 0;
            for (uint32 i = total; i < MAX_ITEM_PROTO_STATS; ++i)
            {
                if (count >= it->second)
                    continue;

                if (NewStats[i].ItemStatType == 0 && NewStats[i].ItemStatValue == 0)
                {
                    NewStats[i] = GetRandomStat(it->first);
                    ++count;
                    ++total;
                }
            }
        }

        MergeStat(NewStats);

        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
            state.stats[i] = NewStats[i];
    }

    // 产生随机附魔
    for (uint8 slot = PROP_ENCHANTMENT_SLOT_0; slot < MAX_ENCHANTMENT_SLOT; ++slot)
    {
        uint32 enchant_id = GetCreateEnchantId(itr->second.EnchantIndex, uint8(slot - 6));

        if (enchant_id == 0)
            continue;

        if (sSpellItemEnchantmentStore.LookupEntry(enchant_id))
            item->SetEnchantment(EnchantmentSlot(slot), enchant_id, 0, 0);
    }

    state.damages[0].DamageMin = float(proto->Damage[0].DamageMin);
    state.damages[0].DamageMax = float(proto->Damage[0].DamageMax);
    state.delay = proto->Delay;

    if (proto->Class == ITEM_CLASS_WEAPON)
    {
        for (auto i = MapNpWeaponVector.begin(); i != MapNpWeaponVector.end(); ++i)
        {
            if (itr->second.WeaponIndex == i->WeaponIndex && proto->SubClass == i->SubClass)
            {
                state.damages[0].DamageMin *= i->MinDamageMod;
                state.damages[0].DamageMax *= i->MaxDamageMod;

                uint32 min = NpUrand(i->Damage.MinDamageMin, i->Damage.MinDamageMax);
                uint32 max = NpUrand(i->Damage.MaxDamageMin, i->Damage.MaxDamageMax);

                if (min != 0 && max != 0)
                {
                    if (max < min)
                        max = min;

                    state.damages[0].DamageMin = float(min);
                    state.damages[0].DamageMax = float(max);
                }

                uint32 delay = NpUrand(i->Delay.MinDelay, i->Delay.MaxDelay);

                if (delay != 0)
                    state.delay = delay;
                else
                    state.delay = proto->Delay;

                break;
            }
        }
    }

    item->SetUInt32Value(ITEM_FIELD_PROPERTY_SEED, GetQueryId(item));
    if (Player* itemOwner = item->GetOwner())
        item->SetState(ITEM_CHANGED, itemOwner);

    SaveState(guidLow);

    // 销毁两件原料 + 清掉它们的状态
    RemoveState(item1->GetGUID().GetCounter());
    owner->DestroyItem(item1->GetBagSlot(), item1->GetSlot(), true);
    RemoveState(item2->GetGUID().GetCounter());
    owner->DestroyItem(item2->GetBagSlot(), item2->GetSlot(), true);

    sRew->Rew(owner, RewId);

    return true;
}

bool NoPatchItem::LevelUp(Player* owner, Item* item)
{
    NpItemState* srcState = GetState(item);
    if (!srcState)
        return false;

    uint32 L_ReqId = 0;
    float L_Chance = 0;
    uint32 L_SpellIndex = 0;
    uint32 L_AddSpellCount = 0;
    uint32 L_StatIndex = 0;
    uint32 L_AddStatCount = 0;
    uint8 L_LevelStatModIndex = 0;
    NpLevelTypes L_DamageLevelType = TYPE_ADD_VALUE;
    float L_DamageValue = 0;
    std::string L_Suffix = "";
    uint32 L_ItemLvel = 0;
    uint32 L_Quality = 0;
    uint32 L_EnchantIndex = 0;

    if (!CalLevel(item, L_ReqId, L_Chance, L_SpellIndex, L_AddSpellCount, L_StatIndex, L_AddStatCount,
                  L_LevelStatModIndex, L_DamageLevelType, L_DamageValue, L_Suffix, L_ItemLvel, L_Quality,
                  L_EnchantIndex))
        return false;

    if (!sReq->Check(owner, L_ReqId))
        return false;

    // ★ 与旧核心逐行一致: 失败也要**扣减消耗**(Req::Des), 只提示"升级失败"。
    //   ⚠️ 注意 `Req::Des` 与 `Req::Check` 是两回事 —— 前者扣材料, 后者只校验。
    if (frand(0, 100.0f) > L_Chance)
    {
        sReq->Des(owner, L_ReqId);
        ChatHandler(owner->GetSession()).SendNotification(std::string_view("升级失败"));
        return false;
    }

    Item* pItem = item->CloneItem(item->GetCount(), owner);

    if (!pItem)
        return false;

    uint32 const newGuidLow = pItem->GetGUID().GetCounter();
    NpItemState& state = CreateState(newGuidLow, srcState->entry);

    // 先把源状态整体拷过来, 再按等级规则改写(旧核心靠 CloneItem 顺带拷 Item 自定义字段)
    state = *srcState;

    std::string prefix = "";
    std::string suffix = "";
    GetMapPrefixSuffix(item, prefix, suffix);
    state.name = prefix + item->GetTemplate()->Name1 + suffix + L_Suffix;
    state.tempIndex = srcState->tempIndex;

    if (L_Quality > 0)
        state.levelData = GetLevelData(GetLevelEntry(srcState->levelData), GetLevelNow(srcState->levelData) + 1,
                                       L_Quality, L_ItemLvel);
    else
        state.levelData = GetLevelData(GetLevelEntry(srcState->levelData), GetLevelNow(srcState->levelData) + 1,
                                       GetQuality(srcState->levelData), L_ItemLvel);

    if (srcState->mapData > 0)
        state.mapData = GetMapData(GetMapId(srcState->mapData), GetMapLevelNow(srcState->mapData) + 1,
                                   GetDifficulty(srcState->mapData), GetChallegeLv(srcState->mapData));

    // 产生技能
    _Spell NewSpells[MAX_ITEM_PROTO_SPELLS];
    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        NewSpells[i] = state.spells[i];

    uint32 count = 0;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
    {
        if (count >= L_AddSpellCount)
            continue;

        if (NewSpells[i].SpellId == 0)
        {
            NewSpells[i] = GetRandomSpell(NewSpells, L_SpellIndex);
            ++count;
        }
    }

    for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        state.spells[i] = NewSpells[i];

    // 产生属性
    _ItemStat NewStats[MAX_ITEM_PROTO_STATS];
    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        NewStats[i] = state.stats[i];

    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
    {
        if (NewStats[i].ItemStatType == 0 && NewStats[i].ItemStatValue == 0)
            continue;

        NewStats[i].ItemStatValue = GetLevelStat(L_LevelStatModIndex, NewStats[i].ItemStatType,
                                                 NewStats[i].ItemStatValue);
    }

    count = 0;
    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
    {
        if (count >= L_AddStatCount)
            continue;

        if (NewStats[i].ItemStatType == 0 && NewStats[i].ItemStatValue == 0)
        {
            NewStats[i] = GetRandomStat(L_StatIndex);
            ++count;
        }
    }

    MergeStat(NewStats);

    for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        state.stats[i] = NewStats[i];

    // 产生前缀
    state.name = GetPrefix(pItem) + state.name;

    state.damages[0].DamageMin = L_DamageLevelType == TYPE_ADD_VALUE
        ? state.damages[0].DamageMin + L_DamageValue
        : state.damages[0].DamageMin * L_DamageValue;
    state.damages[0].DamageMax = L_DamageLevelType == TYPE_ADD_VALUE
        ? state.damages[0].DamageMax + L_DamageValue
        : state.damages[0].DamageMax * L_DamageValue;

    state.delay = srcState->delay;

    // 保留附魔效果
    for (uint8 slot = PERM_ENCHANTMENT_SLOT; slot < MAX_ENCHANTMENT_SLOT; ++slot)
    {
        uint32 x = GetCreateEnchantId(L_EnchantIndex, uint8(slot - 6));
        uint32 enchantId = x > 0 ? x : item->GetEnchantmentId(EnchantmentSlot(slot));

        if (sSpellItemEnchantmentStore.LookupEntry(enchantId))
        {
            owner->ApplyEnchantment(pItem, EnchantmentSlot(slot), false);
            pItem->SetEnchantment(EnchantmentSlot(slot), enchantId, 0, 0);
            owner->ApplyEnchantment(pItem, EnchantmentSlot(slot), true);
        }
    }

    pItem->SetUInt32Value(ITEM_FIELD_PROPERTY_SEED, GetQueryId(pItem));
    pItem->SetState(ITEM_CHANGED, owner);

    // 扣减消耗并摧毁原物品
    sReq->Des(owner, L_ReqId);
    owner->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
    RemoveState(item->GetGUID().GetCounter());

    ItemPosCountVec sDest;
    InventoryResult msg = owner->CanStoreItem(NULL_BAG, NULL_SLOT, sDest, pItem, false);
    if (msg == EQUIP_ERR_OK)
        owner->StoreItem(sDest, pItem, true);
    else
        owner->SendEquipError(msg, pItem, nullptr);

    SaveState(newGuidLow);

    CloseGossipMenuFor(owner);

    UpdateAuras(owner);

    return true;
}

// ==================================================================================================
// 插件协议: 9 位打包十进制 + 2000 哨兵
//   位序(高位在前): 是否灵魂绑定(1) | 出售奖励ID(3) | 需求模板ID(4) | 是否可合成(1)
// ==================================================================================================
uint32 NoPatchItem::GetItemFlag(Item* item)
{
    uint32 ReqId = 0;
    float Chance = 0;
    uint32 SellRewId = GetSellRewId(item);
    GetExchange(item, ReqId, Chance);

    std::ostringstream oss;
    oss << (item->IsSoulBound() ? 1 : 0);
    char buffer[128];
    snprintf(buffer, sizeof(buffer), "%03u", SellRewId);
    oss << buffer;
    snprintf(buffer, sizeof(buffer), "%04u", ReqId);
    oss << buffer;
    snprintf(buffer, sizeof(buffer), "%01u", CanCompound(item) ? 1 : 0);
    oss << buffer;

    uint32 flag = uint32(atoi(oss.str().c_str()));

    return flag + 2000;
}

void NoPatchItem::SetItemFlag(Item* item)
{
    if (!GetState(item))
        return;

    item->SetUInt32Value(ITEM_FIELD_RANDOM_PROPERTIES_ID, GetItemFlag(item));

    // 旧核心此处还有一句 `sGCAddon->SendItemEnchantData(item->GetOwner(), item)`。
    // 该接口是 fork 给 GCAddon 加的, 新核心 GCAddon 没有 ⇒ 显示层单独一轮处理(见 NoPatchItem.h 第三节)。
}

// ==================================================================================================
// 旧核心的死代码, 原样保留 —— 唯一调用点在 GetItemFlag 里被注释掉了(旧核心 NoPatchItem.cpp:1765)。
// 保留理由: 迁移前后"死代码也不顺手修好"是本项目的一贯纪律(见 features.txt 序位 19 决策记录)。
// ==================================================================================================
uint8 NoPatchItem::GetInsert(ItemTemplate temp)
{
    uint8 insert = 0;
    // 名字
    ++insert;
    LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>名字", insert);

    // 英雄模式
    if (temp.HasFlag(ITEM_FLAG_HEROIC_TOOLTIP))
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>英雄模式", insert);
    }

    // 绑定 账号绑定 装备绑定...
    if (temp.Bonding != NO_BIND || temp.HasFlag(ITEM_FLAG_IS_BOUND_TO_ACCOUNT) || temp.Quality == 7)
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>绑定", insert);
    }

    // 魔法制作的物品
    if (temp.HasFlag(ITEM_FLAG_CONJURED))
        ++insert;

    // 唯一 最大数量 装备唯一...
    if (temp.MaxCount != 0 || temp.HasFlag(ITEM_FLAG_UNIQUE_EQUIPPABLE))
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>最大数量", insert);
    }

    // 抗性
    if (temp.HolyRes != 0)
        ++insert;
    if (temp.FireRes != 0)
        ++insert;
    if (temp.NatureRes != 0)
        ++insert;
    if (temp.FrostRes != 0)
        ++insert;
    if (temp.ShadowRes != 0)
        ++insert;
    if (temp.ArcaneRes != 0)
        ++insert;

    // 护甲
    if (temp.Armor > 0)
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>护甲", insert);
    }

    // 双手 护甲...
    if (temp.InventoryType != 0 && (temp.Class == ITEM_CLASS_WEAPON || temp.Class == ITEM_CLASS_ARMOR))
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>位置", insert);
    }

    // 伤害
    if (temp.Damage[0].DamageMin > 0 || temp.Damage[0].DamageMax > 0)
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>伤害", insert);
    }
    if (temp.Damage[1].DamageMin > 0 || temp.Damage[1].DamageMax > 0)
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>伤害", insert);
    }

    // 秒伤
    if (temp.Damage[0].DamageMin > 0 && temp.Damage[0].DamageMax > 0 && temp.Delay > 0)
    {
        ++insert;
        LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>秒伤", insert);
    }

    // 属性
    for (uint8 i = 0; i < temp.StatsCount; ++i)
        if ((temp.ItemStat[i].ItemStatType == 0
             || temp.ItemStat[i].ItemStatType == 1
             || temp.ItemStat[i].ItemStatType == 3
             || temp.ItemStat[i].ItemStatType == 4
             || temp.ItemStat[i].ItemStatType == 5
             || temp.ItemStat[i].ItemStatType == 6
             || temp.ItemStat[i].ItemStatType == 7) && temp.ItemStat[i].ItemStatValue != 0)
        {
            ++insert;
            LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>ItemStatType:{}", insert, temp.ItemStat[i].ItemStatType);
        }

    // 宝石
    for (uint8 i = 0; i < MAX_ITEM_PROTO_SOCKETS; ++i)
        if (temp.Socket[i].Color != 0)
        {
            ++insert;
            LOG_DEBUG("modules.mod-zh-items", "-->{}->>>>宝石", insert);
        }

    // 使用区域
    if (temp.Area != 0)
        ++insert;

    if (temp.Map != 0)
        ++insert;

    return insert;
}

// ==================================================================================================
// 等级光环重算
// ==================================================================================================
void NoPatchItem::UpdateAuras(Player* pl)
{
    if (!pl)
        return;

    for (auto itr = NpAuraVector.begin(); itr != NpAuraVector.end(); ++itr)
        for (uint8 i = 0; i < 5; ++i)
            if (itr->Auras[i])
                pl->RemoveAura(itr->Auras[i]);

    std::vector<NpAuraData> v;

    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        if (Item* item = pl->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
        {
            NpItemState* state = GetState(item);
            if (!state)
                continue;

            NpAuraData data;
            data.LevelIndex = GetLevelIndex(item);
            data.Level      = GetLevelNow(state->levelData) - 1;
            v.push_back(data);
        }
    }

    for (auto itr = NpAuraVector.begin(); itr != NpAuraVector.end(); ++itr)
    {
        uint32 count = 0;
        uint32 LevelIndex = itr->LevelIndex;
        uint32 Level = itr->Level;

        for (auto i = v.begin(); i != v.end(); ++i)
            if (LevelIndex == i->LevelIndex && Level == i->Level)
                ++count;

        if (count >= itr->Count)
        {
            for (uint8 i = 0; i < 5; ++i)
                if (itr->Auras[i])
                    pl->AddAura(itr->Auras[i], pl);

            sRew->Rew(pl, itr->RewId);
        }
    }
}

// ==================================================================================================
// 伪 entry 换算 —— queryId = 物品GUID低位 + 1000000
//
// ★ 定义必须落在 .cpp(不能在头文件内联): NoPatchItem.h 对 Item 只有前向声明,
//   而函数体要调 item->GetGUID().GetCounter(), 需要完整类型 ⇒ 内联会报 MSVC C2027。
// ==================================================================================================
uint32 NoPatchItem::GetQueryId(Item* item) const
{
    return item->GetGUID().GetCounter() + 1000000;
}

// ==================================================================================================
// 显示层 —— [未决] 暂为占位
//
// 旧核心的调用点在 `HandleItemQuerySingleOpcode` 里(核心改动):
//     if (item >= 1000000 && sNoPatchItem->ItemQuery(player, item))
//         return;
// 新核心没有物品查询钩子(`ItemScript.h` 只有 7 个: OnQuestAccept / OnUse / OnRemove /
// OnCastItemCombatSpell / OnExpire / OnGossipSelect / OnGossipSelectCode),
// 拦不到 `CMSG_ITEM_QUERY_SINGLE`。
//
// 另外新核心 `ItemTemplate` **没有** `InitializeQueryData()`(那是 fork 为 Quest/Creature 之外
// 新加的方法), 所以即使拿到触发点, 也必须手拼 `SMSG_ITEM_QUERY_SINGLE_RESPONSE`
// (字段序列见 src/server/game/Handlers/ItemHandler.cpp:389-546, 末尾无 count 字节)。
//
// 已定方案(待真机实测): 模块在物品到手时**主动预推**该响应, 让客户端提前缓存伪 entry。
// 本轮先保证服务端(属性/技能/伤害落库 + Create/LevelUp/Compound)可用, 显示层单独一轮。
// ==================================================================================================
bool NoPatchItem::ItemQuery(Player* /*player*/, uint32 /*queryId*/)
{
    return false;
}
