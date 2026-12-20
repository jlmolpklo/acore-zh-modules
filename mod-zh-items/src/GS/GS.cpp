#include "GS.h"

#include <sstream>

#include "Bag.h"
#include "GCAddon.h"
#include "ItemMod.h"   // ★ 批 4: `HiddenItemInfo` 已归 ItemMod(双缓冲) ⇒ 取 `ItemMod::GetHiddenItemTable()`
#include "Log.h"
#include "Map.h"
#include "MapReference.h"
#include "ObjectGuid.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "StringFormat.h"

std::vector<GSTemplate>          GSVec;
// ⚠️ 2026-09-28(批 4) 移出: `HiddenItemInfo` 已改为 RCU-lite 双缓冲, 定义见 `ItemMod.cpp`
//    (归属按"写点" —— 装载方是 `ItemMod::Load()`); 读者走 `ItemMod::GetHiddenItemTable()`。

// ==================================================================================================
// 全局评分数据
// 旧核心 _gs 表(中文名 _装备_评分)未启用(表结构注释在旧 Load 内), 此处保留骨架:
// 若需启用, 补充建表并取消下方 SELECT 的注释。
// ==================================================================================================
void GS::Load()
{
    GSVec.clear();

    // QueryResult result = WorldDatabase.Query("SELECT 编号, 类型, 评分 FROM _装备_评分");
    // if (!result)
    //     return;
    // do
    // {
    //     Field* fields = result->Fetch();
    //     GSTemplate temp;
    //     temp.id  = fields[0].Get<uint32>();
    //     std::string str = fields[1].Get<std::string>();
    //     if (str == "装备")
    //         temp.type = GS_TYPE_ITEM_EQUIP;
    //     else if (str == "技能")
    //         temp.type = GS_TYPE_SPELL;
    //     else if (str == "隐藏物品")
    //         temp.type = GS_TYPE_ITEM_HIDDEN;
    //     temp.gs  = fields[2].Get<uint32>();
    //     GSVec.push_back(temp);
    // } while (result->NextRow());
}

uint32 GS::GetGS(uint32 id, GSTypes type)
{
    if (id == 0)
        return 0;

    for (GSTemplate const& tpl : GSVec)
        if (id == tpl.id && type == tpl.type)
            return tpl.gs;

    return 0;
}

uint32 GS::GetPlayerGS(Player* player)
{
    auto itr = m_playerGS.find(player->GetGUID());
    return itr != m_playerGS.end() ? itr->second : 0;
}

// 全量重算: 技能 + 装备栏 + 主背包/额外背包/银行(隐藏物品)
void GS::UpdateGS(Player* pl)
{
    if (!pl)
        return;

    // ★ 局部名遮蔽(批 4): `HiddenItemInfo` 已收进 `ItemMod.cpp` 匿名命名空间(跨不了文件) ⇒ 走公开访问器。
    //   本函数内下方**4 处**读同一张表(主背包 / 额外背包 / 银行 / 银行背包) ⇒ 只在此取一次引用。
    auto const& HiddenItemInfo = ItemMod::GetHiddenItemTable();

    uint32 gs = 0;

    // 技能
    PlayerSpellMap const& spellMap = pl->GetSpellMap();
    for (auto const& [spellId, playerSpell] : spellMap)
    {
        if (playerSpell && playerSpell->State != PLAYERSPELL_REMOVED)
            gs += GetGS(spellId, GS_TYPE_SPELL);
    }

    // 装备栏
    for (uint8 i = EQUIPMENT_SLOT_START; i < EQUIPMENT_SLOT_END; ++i)
        if (Item* item = pl->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            gs += GetGS(item->GetEntry(), GS_TYPE_ITEM_EQUIP);

    // 主背包
    for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
        if (Item* item = pl->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            for (HiddenItemTemplate const& hidden : HiddenItemInfo)
                if (item->GetEntry() == hidden.entry)
                    gs += GetGS(item->GetEntry(), GS_TYPE_ITEM_HIDDEN);

    // 额外背包
    for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
        if (Bag* pBag = pl->GetBagByPos(i))
            for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                if (Item* item = pl->GetItemByPos(i, j))
                    for (HiddenItemTemplate const& hidden : HiddenItemInfo)
                        if (item->GetEntry() == hidden.entry)
                            gs += GetGS(item->GetEntry(), GS_TYPE_ITEM_HIDDEN);

    // 银行
    for (uint8 i = BANK_SLOT_ITEM_START; i < BANK_SLOT_BAG_END; ++i)
        if (Item* item = pl->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
            for (HiddenItemTemplate const& hidden : HiddenItemInfo)
                if (item->GetEntry() == hidden.entry)
                    gs += GetGS(item->GetEntry(), GS_TYPE_ITEM_HIDDEN);

    // 银行背包
    for (uint8 i = BANK_SLOT_BAG_START; i < BANK_SLOT_BAG_END; ++i)
        if (Bag* pBag = pl->GetBagByPos(i))
            for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                if (Item* item = pl->GetItemByPos(i, j))
                    for (HiddenItemTemplate const& hidden : HiddenItemInfo)
                        if (item->GetEntry() == hidden.entry)
                            gs += GetGS(item->GetEntry(), GS_TYPE_ITEM_HIDDEN);

    m_playerGS[pl->GetGUID()] = gs;
}

void GS::OnPlayerLogout(Player* player)
{
    if (player)
        m_playerGS.erase(player->GetGUID());
}

void GS::UpdateGS(Player* pl, uint32 id, GSTypes type, bool add)
{
    if (!pl)
        return;

    uint32 gsValue = GetGS(id, type);
    if (gsValue == 0)
        return;

    uint32& current = m_playerGS[pl->GetGUID()];
    current         = add ? current + gsValue : (current >= gsValue ? current - gsValue : 0);

    SendVisableGSData(pl, false);
}

void GS::SendGSData(Player* player, Player* target)
{
    std::ostringstream oss;
    oss << target->GetName() << " ";
    oss << target->GetName() << " ";
    oss << sGS->GetPlayerGS(target);
    sGCAddon->SendPacketTo(player, "GC_S_GS", oss.str());
}

void GS::SendVisableGSData(Player* player, bool sendtoself)
{
    if (!player)
        return;

    Map* map = player->GetMap();
    for (MapReference const& ref : map->GetPlayers())
    {
        Player* tar = ref.GetSource();
        if (!tar || !tar->IsInWorld())
            continue;
        if (tar == player)
        {
            if (sendtoself)
                SendGSData(tar, player);
            continue;
        }
        if (player->IsWithinDistInMap(tar, player->GetVisibilityRange(), false))
            SendGSData(tar, player);
    }
}

// 修为: 补全旧 GetItemGS 失效的双重条件判断
uint32 GS::GetItemGS(uint32 id)
{
    if (id == 0)
        return 0;

    for (GSTemplate const& tpl : GSVec)
        if (id == tpl.id && (GS_TYPE_ITEM_EQUIP == tpl.type || GS_TYPE_ITEM_HIDDEN == tpl.type))
            return tpl.gs;

    return 0;
}

void GS::SendSpellGSData(Player* pl)
{
    if (!pl)
        return;

    for (GSTemplate const& tpl : GSVec)
        if (GS_TYPE_SPELL == tpl.type)
            sGCAddon->SendPacketTo(pl, "GC_S_GS_SPELLDATA", Acore::StringFormat("{} {}", tpl.id, tpl.gs));
}

// ==================================================================================================
// 序位 15 注册: 数据加载挂 OnLoadCustomDatabaseTable, 登录全量重算 + 下发技能评分表, 登出清缓存
// ==================================================================================================
class ZhItemsGS_WorldScript : public WorldScript
{
public:
    ZhItemsGS_WorldScript() : WorldScript("ZhItemsGS_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sGS->Load();
    }
};

class ZhItemsGS_PlayerScript : public PlayerScript
{
public:
    ZhItemsGS_PlayerScript() : PlayerScript("ZhItemsGS_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_EQUIP,
        PLAYERHOOK_ON_UNEQUIP_ITEM
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sGS->UpdateGS(player);
        sGS->SendSpellGSData(player);
    }

    void OnPlayerLogout(Player* player) override
    {
        sGS->OnPlayerLogout(player);
    }

    // 旧核心在 Player::EquipItem/RemoveItem 内调用, 新核心以钩子承接(保持零核心改动)
    void OnPlayerEquip(Player* player, Item* it, uint8 /*bag*/, uint8 /*slot*/, bool /*update*/) override
    {
        if (it)
            sGS->UpdateGS(player, it->GetEntry(), GS_TYPE_ITEM_EQUIP, true);
    }

    void OnPlayerUnequip(Player* player, Item* it) override
    {
        if (it)
            sGS->UpdateGS(player, it->GetEntry(), GS_TYPE_ITEM_EQUIP, false);
    }
};

void AddSC_zh_items_gs()
{
    new ZhItemsGS_WorldScript();
    new ZhItemsGS_PlayerScript();
}
