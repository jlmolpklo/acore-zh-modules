/*
 * mod-zh-items / 序位 20 ItemMod: NoPatchItem(无补丁物品)
 *
 * 源: xiaohuaiazcore/src/server/scripts/Custom/ItemMod/NoPatchItem.{h,cpp} (267 + 1930 行)
 *
 * ==================================================================================================
 * 一、这个子系统是什么
 * ==================================================================================================
 * "无补丁" = 不需要客户端补丁。物品用**已有的 item_template entry** 创建(所以模型/图标/部位都是现成的),
 * 但 名称 / 属性 / 技能 / 武器伤害 在创建时随机掷出, 并**按实例**保存。
 * 为了让客户端能把它当"另一种物品"来显示 tooltip, 每件实例分配一个伪 entry:
 *
 *     queryId = 物品GUID低位 + 1000000        (见 GetQueryId / GetGUID)
 *
 * 客户端 item link 里的 entry 字段被写成这个伪 entry, 于是客户端会为它单独缓存一份 item 信息。
 *
 * 数据流(旧核心)三件套:
 *   A) 副本掉落  : NoPatchItem::Create(Player*, Item*)   <- 由 ItemHandler 的 "使用物品" 分支触发
 *   B) 地图挑战  : NoPatchItem::Create(Map*, Item*)      <- 由 Group / LootMgr 掉落路径触发
 *   C) 显示层    : NoPatchItem::ItemQuery(Player*, uint32) <- 由 HandleItemQuerySingleOpcode 拦截
 *
 * ==================================================================================================
 * 二、与旧核心的结构差异(零核心改动约束下必须替换的 11 个 Item 自定义字段)
 * ==================================================================================================
 * 旧核心把状态直接挂在 Item 上, 并给**核心表 item_instance 加了 9 个自定义列**
 *   (spells / stats / damages / name / leveldata / mapdata / delay / tempindex / unbind,
 *    见旧核心 CharacterDatabase.cpp:129-130 的 CHAR_REP/CHAR_UPD_ITEM_INSTANCE)。
 * 新核心两样都不允许 ⇒ 状态改为**模块自管**:
 *
 *   内存: std::unordered_map<uint32, NpItemState>   (键 = 物品GUID低位; NoPatchItem::_stateMap)
 *         ⚠️ 块注释里**不能**再写行内块注释(／＊ … ＊／)当强调 —— C/C++ 块注释不嵌套,
 *            内层闭合标记会提前结束本说明块, 其后整段说明被当代码解析(MSVC 报一片无关语法错误)。
 *   落库: 角色库 `_物品_无补丁实例` (见 sql/base/mod_zh_items_characters_itemmod.sql)
 *
 * 字段映射表(迁移时逐行对照用):
 *     item->Name            -> NpItemState::name
 *     item->LevelData       -> NpItemState::levelData   (uint64 打包标签, 见 GetLevelData)
 *     item->MapData         -> NpItemState::mapData     (uint64 打包标签, 见 GetMapData)
 *     item->TempIndex       -> NpItemState::tempIndex
 *     item->NpDelay         -> NpItemState::delay
 *     item->Spells[5]       -> NpItemState::spells
 *     item->Stats[10]       -> NpItemState::stats
 *     item->Damages[2]      -> NpItemState::damages
 *     item->IsNoPatch()     -> NpItemState 是否存在(levelData > 0 || mapData > 0)
 *
 * ★ 纪律: 状态里**只存值, 不存裸 Item\* / Player\*** —— 物品随时可能被销毁(销毁/交易/邮件过期),
 *   指针会悬空。凡需要 Item\* 的地方, 调用方传入, 或用 GUID 现查。
 *   (旧核心的 `std::unordered_map<uint32, Item*> ItemQueryMap` 就是反例, 本文件不沿用。)
 *
 * ==================================================================================================
 * 三、保留的"走私通道"
 * ==================================================================================================
 * 旧核心靠两个 UF_FLAG_PUBLIC 字段把数据递给客户端插件(GCAddon 的 Lua 侧):
 *     ITEM_FIELD_PROPERTY_SEED        <- GetQueryId(item)    让 link 带上伪 entry
 *     ITEM_FIELD_RANDOM_PROPERTIES_ID <- GetItemFlag(item)   9 位打包十进制 + 2000 哨兵
 * 新核心这两个字段同样是 UF_FLAG_PUBLIC(见 src/server/game/Entities/Object/Updates/UpdateFieldFlags.cpp),
 * 因此该机制原样保留。GCAddon::GetItemLink 会读它们并写进 link 的第 7、8 位。
 *
 * ==================================================================================================
 * 四、编码约定
 * ==================================================================================================
 * `伤害计算方式` / `修正方式` 两列是**中文列值**: 等于 "加值" 走 TYPE_ADD_VALUE(加算), 其余走
 * TYPE_MUI_VALUE(乘算)。旧核心源文件是 GBK + `#pragma execution_character_set("utf-8")`,
 * 字面量字节为 BC D3 D6 B5 = "加值"; 新核心统一 UTF-8 源码 + utf8mb4 库, strcmp 语义不变。
 * ★ 该 pragma **不要**搬过来 —— 新核心全局按 UTF-8 编译。
 */
#ifndef MOD_ZH_ITEMS_NOPATCHITEM_H
#define MOD_ZH_ITEMS_NOPATCHITEM_H

#include "Define.h"
#include "ItemTemplate.h" // _Spell / _ItemStat / _Damage / MAX_ITEM_PROTO_*
#include <string>
#include <unordered_map>
#include <vector>

class Item;
class Map;
class Player;

// --------------------------------------------------------------------------------------------------
// 配置表结构体(与旧核心 NoPatchItem.h 一一对应, 字段名刻意不改, 便于逐行比对)
// --------------------------------------------------------------------------------------------------

// 加算 / 乘算。★ 顺序不能动: TYPE_MUI_VALUE = 0, TYPE_ADD_VALUE = 1(旧核心 enum 无初值)
enum NpLevelTypes
{
    TYPE_MUI_VALUE,
    TYPE_ADD_VALUE,
};

struct _NpItemStat
{
    uint32 ItemStatType;
    int32  ItemStatMinValue;
    int32  ItemStatMaxValue;
};

struct _NpItemDamage
{
    uint32 MinDamageMin;
    uint32 MinDamageMax;
    uint32 MaxDamageMin;
    uint32 MaxDamageMax;
};

struct _NpItemDelay
{
    uint32 MinDelay;
    uint32 MaxDelay;
};

struct _NpItemLevel
{
    uint8         LevelIndex;
    uint32        Level;
    uint32        ReqId;
    float         Chance;
    uint32        SpellIndex;
    uint32        AddSpellCount;
    uint32        StatIndex;
    uint32        AddStatCount;
    uint8         LevelStatModIndex;
    NpLevelTypes  DamageLevelType;
    float         DamageValue;
    std::string   Suffix;
    uint32        ItemLevel;
    uint32        Quality;
    uint32        EnchantIndex;
};

struct _NpItemLevelStatModTemplate
{
    uint8         LevelStatModIndex;
    NpLevelTypes  ModType;
    uint32        StatType;
    float         StatValue;
};

struct NpTemplate
{
    uint32        SpellIndex;
    uint32        StatIndex;
    uint32        StatCount;
    uint32        SpellCount;
    uint32        SrcIndex;
    uint32        LevelIndex;
    _NpItemDamage Damage;
    _NpItemDelay  Delay;
    std::string   Suffix;
    uint32        ItemLevel;
    int32         Quality;
};

struct NpSrcTemplate
{
    uint32 SrcIndex;
    uint32 SrcEntry;
    float  SrcChance;
};

struct NpStatTemplate
{
    uint32      StatIndex;
    _NpItemStat Stat;
    float       StatChance;
};

struct NpSpellTemplate
{
    uint32  SpellIndex;
    _Spell  Spell;
    float   SpellChance;
};

struct NpToLevelTemplate
{
    float  chance;
    uint32 level;
};

struct MapNpTemplate
{
    uint32     MapId;
    Difficulty Diff;
    uint32     ChallengeLv;
    uint32     TempIndex;
    float      Chance;
};

struct MapNpTempTemplate
{
    uint32     Quality;
    uint32     ItemLevel;
    std::string Suffix;
    std::string Prefix;
    uint32     LevelIndex;
    uint32     EnchantIndex;
    uint32     StatModIndex;
    std::unordered_map<uint32, uint32> StatAddMap;
    std::unordered_map<uint32, uint32> StatOverMap;
    int32      SpellIndex;
    uint32     SpellCount;
    uint32     WeaponIndex;
    uint32     SellRewId;
};

struct MapNpStatModTemplate
{
    uint32 StatModIndex;
    uint32 StatType;
    float  ModStatMin;
    float  ModStatMax;
};

struct MapNpEnchantTemplate
{
    uint32 EnchantIndex;
    uint8  Slot;
    uint32 EnchantGroupId;
};

struct MapNpWeaponTemplate
{
    uint32        WeaponIndex;
    uint8         SubClass;
    float         MinDamageMod;
    float         MaxDamageMod;
    _NpItemDamage Damage;
    _NpItemDelay  Delay;
};

struct NpAuraData
{
    uint32 LevelIndex;
    uint32 Level;
};

struct NpAuraTemplate
{
    uint32 LevelIndex;
    uint32 Level;
    uint32 Count;
    uint32 Auras[5];
    uint32 RewId;
};

struct NpSameTemplate
{
    uint32 SrcTempIndex;
    uint32 TargetTempIndex;
    uint32 MeetLevel;
    uint32 RewId;
};

// --------------------------------------------------------------------------------------------------
// 实例状态: 替代旧核心挂在 Item 上的 8 个自定义字段(第 9 个 unbind 属序位 20 的 `_物品_解绑记录`)
//
// 序列化格式**与旧核心 item_instance 的 8 个自定义列完全一致**, 因此:
//   (a) 存量迁移是纯列对列拷贝(sql 里直接 INSERT ... SELECT);
//   (b) 串格式只有一处权威定义, 见 Serialize / Deserialize。
// --------------------------------------------------------------------------------------------------
struct NpItemState
{
    uint32      entry     = 0;   // 基础物品 entry(伪 entry 是 entry + 1000000, 不入库)
    std::string name;            // 实例自定义物品名
    uint64      levelData = 0;   // 打包标签
    uint64      mapData   = 0;   // 打包标签
    uint32      tempIndex = 0;
    uint32      delay     = 0;

    _Spell     spells[MAX_ITEM_PROTO_SPELLS];
    _ItemStat  stats[MAX_ITEM_PROTO_STATS];
    _Damage    damages[MAX_ITEM_PROTO_DAMAGES];

    NpItemState()
    {
        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            spells[i].SpellId               = 0;
            spells[i].SpellTrigger          = 0;
            spells[i].SpellCharges          = 0;
            spells[i].SpellPPMRate          = 0.0f;
            spells[i].SpellCooldown         = -1;
            spells[i].SpellCategory         = 0;
            spells[i].SpellCategoryCooldown = -1;
        }

        for (uint8 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        {
            stats[i].ItemStatType  = 0;
            stats[i].ItemStatValue = 0;
        }

        for (uint8 i = 0; i < MAX_ITEM_PROTO_DAMAGES; ++i)
        {
            damages[i].DamageMin  = 0.0f;
            damages[i].DamageMax  = 0.0f;
            damages[i].DamageType = 0;
        }
    }

    [[nodiscard]] bool IsNoPatch() const { return levelData > 0 || mapData > 0; }
};

class NoPatchItem
{
public:
    static NoPatchItem* instance()
    {
        static NoPatchItem instance;
        return &instance;
    }

    // ---- 装载 ------------------------------------------------------------------------------------
    // 世界库 15 张配置表(见 sql/base/mod_zh_items_world.sql 第 12 节)
    void Load();
    void LoadMap();

    // 角色库 `_物品_无补丁实例` 全量读进内存。由 ItemMod::Load() 调用(与 LoadItemUnbindedAll 同处)。
    void LoadStateAll();

    // ---- 实例状态读写 ----------------------------------------------------------------------------
    // 取不到返回 nullptr(该物品不是无补丁物品 / 尚未创建)。
    //
    // ★ 与旧核心的差别: 旧核心 `item->IsNoPatch()` 是"LevelData>0 || MapData>0"的**内联判断**,
    //   新核心里它等价于"状态表里有没有这条"。所以:
    //       旧 item->IsNoPatch()            -> 新 GetState(item) != nullptr
    //       旧 item->Name / LevelData / ... -> 新 GetState(item)->name / ->levelData / ...
    //   ⚠️ 旧核心里 `Item::LevelData` 默认值未初始化(未创建的物品也是 0, 恰好使 IsNoPatch() 为假);
    //      新核心的判据更严格也更安全 —— 只有登记过的 GUID 才算。
    NpItemState* GetState(Item* item);
    NpItemState* GetStateByGuidLow(uint32 guidLow);

    // 登记一条新状态(已存在则返回既有条目), 并立刻落库。
    NpItemState& CreateState(uint32 guidLow, uint32 entry);

    // 把内存里的状态写回 `_物品_无补丁实例`(REPLACE INTO, 幂等)。
    void SaveState(uint32 guidLow);

    // 物品被销毁时调用, 同时删内存与库。
    void RemoveState(uint32 guidLow);

    // ---- 算法层(纯计算, 与旧核心逐行对应) ----------------------------------------------------
    bool CalBase(uint32 entry, uint32& SrcIndex, uint32& SpellIndex, uint32& SpellCount, uint32& StatIndex,
                 uint32& StatCount, uint32& minDamage, uint32& maxDamage, uint32& delay,
                 std::string& Suffix, uint32& ItemLvel, int32& Quality);

    bool CalLevel(Item* item, uint32& L_ReqId, float& L_Chance, uint32& L_SpellIndex, uint32& L_AddSpellCount,
                  uint32& L_StatIndex, uint32& L_AddStatCount, uint8& L_LevelStatModIndex,
                  NpLevelTypes& L_DamageLevelType, float& L_DamageValue, std::string& L_Suffix,
                  uint32& L_ItemLvel, uint32& L_Quality, uint32& L_EnchantIndex);

    int32  GetLevelStat(uint32 LevelStatModIndex, uint32 type, int32 value);
    bool   GetExchange(Item* item, uint32& L_ReqId, float& L_Chance);
    uint32 GetSellRewId(Item* item);
    std::string GetPrefix(Item* item);

    uint32 GetRandomSrcEntry(uint32 SrcIndex);
    uint32 GetRandomTempIndex(uint32 MapId, Difficulty Diff, uint32 ChallengeLv);
    _Spell GetRandomSpell(_Spell Spells[MAX_ITEM_PROTO_SPELLS], uint32 SpellIndex);
    _ItemStat GetRandomStat(uint32 StatIndex);
    void   MergeStat(_ItemStat (&Stats)[MAX_ITEM_PROTO_STATS]);
    uint32 GetCreateEnchantId(uint32 EnchantIndex, uint8 Slot);

    uint32 GetLevelIndex(Item* item);
    void   GetMapPrefixSuffix(Item* item, std::string& prefix, std::string& suffix);

    // ---- 动作层 ----------------------------------------------------------------------------------
    bool Create(Player* owner, Item* item);   // 副本掉落(A)
    bool Create(Map* map, Item* item);        // 地图挑战掉落(B)

    Item* GetSameItem(Player* owner, Item* item);
    bool  CanCompound(Item* item);
    void  GetTargetTemp(Item* item, uint32& TargetTempIndex, uint32& RewId);
    bool  Compound(Player* owner, Item* item);
    bool  LevelUp(Player* owner, Item* item);

    bool CanOpenItem(Player* player);         // 该地图是否禁止直接开箱
    void UpdateAuras(Player* pl);             // 装备变化后重算等级光环

    // ---- 显示层 ----------------------------------------------------------------------------------
    // 客户端问的是伪 entry(queryId)。命中则**模块自己拼 SMSG_ITEM_QUERY_SINGLE_RESPONSE 下发**并返回 true。
    // 新核心没有物品查询钩子, 所以调用点在 ItemHandler 之外(见 NoPatchItemHooks.cpp 的说明)。
    bool ItemQuery(Player* player, uint32 queryId);

    // ★ 旧核心是 `item->GetGUIDLow()` —— 那是 pussywizard 分支的写法, 新核心没有该方法,
    //   统一改为 `item->GetGUID().GetCounter()`(与模块内 `SetItemUnbinded` 的取法一致)。
    // ⚠️ 定义必须放 .cpp: 本头文件对 Item 只有前向声明(`class Item;`), 而函数体要取
    //   item->GetGUID(), 需要完整类型 —— 写成头文件内联会报 MSVC C2027「使用了未定义类型 Item」。
    uint32 GetQueryId(Item* item) const;
    uint32 GetQueryId(uint32 guidLow) const { return guidLow + 1000000; }
    uint32 GetGUID(uint32 queryId) const { return queryId - 1000000; }

    // 插件协议: 9 位打包十进制 + 2000 哨兵
    uint32 GetItemFlag(Item* item);
    void   SetItemFlag(Item* item);

    // 旧核心的死代码, 原样保留(唯一调用点在 GetItemFlag 里被注释掉了)。
    uint8 GetInsert(ItemTemplate temp);

    // ---- 打包标签(64-bit, 纯位运算; 与旧核心逐位一致) ------------------------------------------
    [[nodiscard]] uint32 GetItemLevel(uint64 LevelData) const { return uint32(LevelData & 0x000000000000FFFFULL); }
    [[nodiscard]] uint32 GetQuality(uint64 LevelData) const
    {
        return uint32((LevelData & 0x0000000000FF0000ULL) >> 16);
    }
    [[nodiscard]] uint8 GetLevelNow(uint64 LevelData) const
    {
        return uint8((LevelData & 0x00000000FF000000ULL) >> 24);
    }
    [[nodiscard]] uint32 GetLevelEntry(uint64 LevelData) const
    {
        return uint32((LevelData & 0xFFFFFFFF00000000ULL) >> 32);
    }

    [[nodiscard]] uint64 GetLevelData(uint32 entry, uint8 LevelNow, uint32 Quality, uint32 ItemLvel) const
    {
        return (uint64(entry) << 32) | (uint64(LevelNow) << 24) | (uint64(Quality) << 16) | uint64(ItemLvel);
    }

    [[nodiscard]] uint64 GetMapData(uint32 mapId, uint8 levelNow, uint8 Difficulty, uint32 ChallengeLv) const
    {
        return (uint64(mapId) << 32) | (uint64(levelNow) << 24) | (uint64(Difficulty) << 16) | uint64(ChallengeLv);
    }

    [[nodiscard]] uint32 GetChallegeLv(uint64 MapData) const { return uint32(MapData & 0x000000000000FFFFULL); }
    [[nodiscard]] uint8  GetDifficulty(uint64 MapData) const { return uint8((MapData & 0x0000000000FF0000ULL) >> 16); }
    [[nodiscard]] uint8  GetMapLevelNow(uint64 MapData) const { return uint8((MapData & 0x00000000FF000000ULL) >> 24); }
    [[nodiscard]] uint32 GetMapId(uint64 MapData) const { return uint32((MapData & 0xFFFFFFFF00000000ULL) >> 32); }

    // ---- 串行化(格式 = 旧核心 item_instance 的 spells / stats / damages 三列) -------------------
    static std::string SerializeSpells(_Spell const (&spells)[MAX_ITEM_PROTO_SPELLS]);
    static std::string SerializeStats(_ItemStat const (&stats)[MAX_ITEM_PROTO_STATS]);
    static std::string SerializeDamages(_Damage const (&damages)[MAX_ITEM_PROTO_DAMAGES]);

    static void DeserializeSpells(std::string const& text, _Spell (&spells)[MAX_ITEM_PROTO_SPELLS]);
    static void DeserializeStats(std::string const& text, _ItemStat (&stats)[MAX_ITEM_PROTO_STATS]);
    static void DeserializeDamages(std::string const& text, _Damage (&damages)[MAX_ITEM_PROTO_DAMAGES]);

private:
    NoPatchItem() = default;

    std::unordered_map<uint32 /*物品GUID低位*/, NpItemState> _stateMap;
};

#define sNoPatchItem NoPatchItem::instance()

// --------------------------------------------------------------------------------------------------
// 配置表全局容器(与旧核心同名同形, 便于逐行比对)
// --------------------------------------------------------------------------------------------------
extern std::unordered_map<uint32 /*entry*/, NpTemplate> NpMap;
extern std::vector<NpSrcTemplate> NpSrcVec;
extern std::vector<NpStatTemplate> NpStatVec;
extern std::vector<NpSpellTemplate> NpSpellVec;
extern std::vector<_NpItemLevel> NpLevelVec;
extern std::unordered_map<uint32, std::string> NpPrefixMap;
extern std::vector<_NpItemLevelStatModTemplate> NpLevelStatModVec;
extern std::unordered_map<uint32, NpToLevelTemplate> NpToLevelMap;

extern std::vector<MapNpTemplate> MapNpVector;
extern std::unordered_map<uint32, MapNpTempTemplate> MapNpTempMap;
extern std::vector<MapNpStatModTemplate> MapNpStatModVector;
extern std::vector<MapNpEnchantTemplate> MapNpEnchantVector;
extern std::vector<MapNpWeaponTemplate> MapNpWeaponVector;

extern std::vector<NpAuraTemplate> NpAuraVector;
extern std::vector<NpSameTemplate> NpSameTempIndexVector;

#endif // MOD_ZH_ITEMS_NOPATCHITEM_H
