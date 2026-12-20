#ifndef MODZH_ITEMS_TRANSMOGRIFICATION_H__
#define MODZH_ITEMS_TRANSMOGRIFICATION_H__

// 与旧核心保持一致: 开启幻化套装(预设)功能; 注释掉本行可整体关闭。
#define PRESETS

#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "DatabaseEnvFwd.h"
#include "Define.h"
#include "ObjectGuid.h"

class Item;
class ItemTemplate;
class Player;
class WorldSession;

// 与旧核心一致: 幻化候选列表单页上限(旧头文件标注 "do not alter")
#define MAX_OPTIONS 25

// 提示文本 ID。数值必须与线上 acore_string 表一致(旧核心以 11100 起编)。
// 注意: LANG_ERR_TRANSMOG_INVALID_SRC_ENTRY 在当前代码路径中未使用, 但必须保留占位,
//       否则其后所有枚举值会整体前移, 导致读取到错误的 acore_string 文本。
enum TransmogTrinityStrings
{
    LANG_ERR_TRANSMOG_OK = 11100,
    LANG_ERR_TRANSMOG_INVALID_SLOT,
    LANG_ERR_TRANSMOG_INVALID_SRC_ENTRY, // 占位保留, 勿删
    LANG_ERR_TRANSMOG_MISSING_SRC_ITEM,
    LANG_ERR_TRANSMOG_MISSING_DEST_ITEM,
    LANG_ERR_TRANSMOG_INVALID_ITEMS,
    LANG_ERR_TRANSMOG_NOT_ENOUGH_MONEY,
    LANG_ERR_TRANSMOG_NOT_ENOUGH_TOKENS,

    LANG_ERR_UNTRANSMOG_OK,
    LANG_ERR_UNTRANSMOG_NO_TRANSMOGS,

#ifdef PRESETS
    LANG_PRESET_ERR_INVALID_NAME,
#endif
};

// 幻化功能。数据表为模块自管(见 sql/base/mod_zh_items_characters_transmog.sql):
//   _幻化        -- 单件幻化(物品GUID -> 幻化物品ID)
//   _幻化套装    -- 幻化套装预设(PRESETS)
// 零核心改动: 外观展示走官方 PlayerScript 钩子 OnPlayerAfterSetVisibleItemSlot。
class Transmogrification
{
public:
    static Transmogrification* instance()
    {
        static Transmogrification instance;
        return &instance;
    }

    typedef std::unordered_map<ObjectGuid, ObjectGuid> transmogData;  // dataMap[iGUID] = pGUID
    // entryMap[pGUID][iGUID] = entry (幻化后的物品ID, 非 ObjectGuid)
    typedef std::unordered_map<ObjectGuid, std::unordered_map<ObjectGuid, uint32>> transmogMap;
    transmogMap entryMap;
    transmogData dataMap;

#ifdef PRESETS
    typedef std::map<uint8, uint32> slotMap;
    typedef std::map<uint8, slotMap> presetData;
    typedef std::unordered_map<ObjectGuid, presetData> presetDataMap;
    presetDataMap presetByID;         // presetByID[pGUID][presetID][slot] = entry
    typedef std::map<uint8, std::string> presetIDMap;
    typedef std::unordered_map<ObjectGuid, presetIDMap> presetNameMap;
    presetNameMap presetByName;       // presetByName[pGUID][presetID] = name

    bool PresetTransmog(Player* player, Item* itemToTransmogrify, uint32 fakeEntry, uint8 slot);

    bool GetEnableSets() const;
    uint8 GetMaxSets() const;
    float GetSetCostModifier() const;
    int32 GetSetCopperCost() const;
    bool GetEnableSetInfo() const;
    uint32 GetSetNpcText() const;

    void LoadPlayerSets(ObjectGuid pGUID);
    void UnloadPlayerSets(ObjectGuid pGUID);
#endif

    // ---- 外观/槽位文本 ----
    std::string GetItemIcon(uint32 entry, uint32 width, uint32 height, int x, int y);
    std::string GetSlotIcon(uint8 slot, uint32 width, uint32 height, int x, int y);
    // 返回 nullptr 表示该槽位不参与幻化(旧核心以 GetSlotName 是否为空做判定)
    char const* GetSlotName(uint8 slot) const;
    // 保留 session 参数: 用于按客户端语区取随机后缀名(与旧核心一致)
    std::string GetItemLink(Item* item, WorldSession* session);
    std::string GetItemLink(uint32 entry, WorldSession* session);

    // ---- 幻化数据 ----
    uint32 GetFakeEntry(ObjectGuid itemGUID) const;
    void   DeleteFakeFromDB(ObjectGuid itemGUID, CharacterDatabaseTransaction trans = nullptr);
    void   DeleteFakeEntry(Player* player, uint8 slot, Item* itemToTransmogr,
                           CharacterDatabaseTransaction trans = nullptr);
    void   SetFakeEntry(Player* player, uint32 newEntry, uint8 slot, Item* itemToTransmogr);

    // ---- 核心逻辑 ----
    TransmogTrinityStrings Transmogrify(Player* player, ObjectGuid itemGUID, uint8 slot, bool noCost = false);
    bool CanTransmogrifyItemWithItem(Player* player, ItemTemplate const* proto2, ItemTemplate const* proto1);
    bool SuitableForTransmogrification(Player* player, ItemTemplate const* proto);
    uint32 GetSpecialPrice(ItemTemplate const* proto) const;
    bool IsRangedWeapon(uint32 Class, uint32 SubClass) const;
    bool IsAllowed(uint32 entry) const;
    bool IsNotAllowed(uint32 entry) const;
    bool IsAllowedQuality(uint32 quality) const;

    // ---- 配置 ----
    void LoadConfig(bool reload);
    bool GetEnableTransmogInfo() const;
    uint32 GetTransmogNpcText() const;
    float GetScaledCostModifier() const;
    int32 GetCopperCost() const;
    bool GetRequireToken() const;
    uint32 GetTokenEntry() const;
    uint32 GetTokenAmount() const;
    bool GetAllowMixedArmorTypes() const;
    bool GetAllowMixedWeaponTypes() const;

    // ---- 玩家生命周期(替代旧核心在 Player::SetVisibleItemSlot 内的直调) ----
    void LoadPlayerData(Player* player);
    void OnPlayerLogout(Player* player);

private:
    Transmogrification() = default;
    ~Transmogrification() = default;
    Transmogrification(Transmogrification const&) = delete;
    Transmogrification& operator=(Transmogrification const&) = delete;

    // ---- 配置字段 ----
    bool   EnableTransmogInfo{ true };
    uint32 TransmogNpcText{ 50000 };
    std::set<uint32> Allowed;
    std::set<uint32> NotAllowed;
    float ScaledCostModifier{ 1.0f };
    int32 CopperCost{ 0 };
    bool RequireToken{ false };
    uint32 TokenEntry{ 49426 };
    uint32 TokenAmount{ 1 };
    bool AllowPoor{ false };
    bool AllowCommon{ false };
    bool AllowUncommon{ true };
    bool AllowRare{ true };
    bool AllowEpic{ true };
    bool AllowLegendary{ false };
    bool AllowArtifact{ false };
    bool AllowHeirloom{ true };
    // 旧核心仅在已注释的分支中引用, 保留字段与配置项以维持对照(见 Transmogrification.cpp 说明)
    bool AllowMixedArmorTypes{ false };
    bool AllowMixedWeaponTypes{ false };

#ifdef PRESETS
    bool   EnableSetInfo{ true };
    uint32 SetNpcText{ 50001 };
    bool   EnableSets{ true };
    uint8  MaxTransSets{ 10 };
    float  SetCostModifier{ 3.0f };
    int32  SetCopperCost{ 0 };
#endif
};

#define sTransmogrification Transmogrification::instance()

#endif
