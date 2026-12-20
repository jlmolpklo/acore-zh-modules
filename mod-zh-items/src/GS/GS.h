#ifndef MODZH_ITEMS_GS_H__
#define MODZH_ITEMS_GS_H__

#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"   // std::unordered_map<ObjectGuid, uint32> 需要完整类型(Define.h 不含)

class Player;

// 装备评分(GS)类型
enum GSTypes
{
    GS_TYPE_SPELL,         // 技能评分
    GS_TYPE_ITEM_EQUIP,    // 装备栏物品评分
    GS_TYPE_ITEM_HIDDEN,   // 隐藏物品评分(背包/银行/GM仓库内
};

struct GSTemplate
{
    uint32 id{ 0 };
    GSTypes type{ GS_TYPE_SPELL };
    uint32 gs{ 0 };
};

// 隐藏物品模板(由 ItemMod 迁移时在 _itemmod_hidden 表中加载)
struct HiddenItemTemplate
{
    uint32 entry{ 0 };
};

extern std::vector<GSTemplate>    GSVec;

// ★ 2026-09-28(批 4): `HiddenItemInfo` 已改为 RCU-lite 双缓冲, **定义移入 `ItemMod.cpp` 的匿名命名空间**。
//   归属判据 = "**按写点不按声明点**": 本头只保留 `HiddenItemTemplate`(struct) 的定义, 而
//   `HiddenItemInfo` 的**装载方是 `ItemMod::Load()`** ⇒ 双缓冲的 atomic/墓地必须与写者同 TU。
//   ⇒ 读者一律走公开访问器 `ItemMod::GetHiddenItemTable()`(声明在 `ItemMod.h`)。
//   ⚠️ 本头**不再**声明该变量; `ItemMod.h` 会 include 本头以取 `HiddenItemTemplate` 的完整类型。

class GS
{
public:
    static GS* instance()
    {
        static GS instance;
        return &instance;
    }

    // 数据加载: 旧核心 _gs 表(中文名 _装备_评分)未启用(代码内注释), 保留骨架供后续启用
    void Load();
    // 登出清理玩家评分缓存
    void OnPlayerLogout(Player* player);

    // 查询某 id 的评分
    uint32 GetGS(uint32 id, GSTypes type);
    // 玩家装备评分(自管缓存用, 无则返回 0)
    uint32 GetPlayerGS(Player* player);
    // 全量重算玩家评分(技能+装备栏+背包+银行内隐藏物品)
    void   UpdateGS(Player* pl);
    // 单点增减(隐藏物品装备/移除时)
    void   UpdateGS(Player* pl, uint32 id, GSTypes type, bool add);
    // 单点读取装备评分(补充旧 GetItemGS 的失效逻辑)
    uint32 GetItemGS(uint32 id);

    // GC 协议: 目标 GS 数据 / 周围可见玩家 GS / 技能评分表
    void SendGSData(Player* player, Player* target);
    void SendVisableGSData(Player* player, bool sendtoself);
    void SendSpellGSData(Player* pl);

private:
    GS() = default;
    ~GS() = default;
    GS(GS const&) = delete;
    GS& operator=(GS const&) = delete;

    // 玩家 GS 值缓存(替代旧核心 Player::GS 自定义字段)
    std::unordered_map<ObjectGuid, uint32> m_playerGS;
};

#define sGS GS::instance()

#endif
