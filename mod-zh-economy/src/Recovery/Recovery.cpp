#include "Recovery.h"

#include <string>

#include "Bag.h"
#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MyString.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QueryResult.h"
#include "Reward.h"
#include "SharedDefines.h"
#include "StringFormat.h"

namespace
{
// --------------------------------------------------------------------------------------------------
// 遍历"主背包 + 3 个额外背包"里玩家自己的物品。回调 `(bag, slot, item)` 返回 false 表示提前结束。
//
// 旧核心把这段双重循环**抄了 4 遍**(`GetTokenAmount` / `HasCategoryItem` / `SendCategoryMsg` /
// `Action`), 且 4 份的边界常量完全相同:
//     主背包: `INVENTORY_SLOT_ITEM_START .. INVENTORY_SLOT_ITEM_END`, bag = `INVENTORY_SLOT_BAG_0`
//     背包  : `INVENTORY_SLOT_BAG_START  .. INVENTORY_SLOT_BAG_END`,  内层 `0 .. pBag->GetBagSize()`
// 这里收敛成一处 —— 这是本序位"提升可维护性"的主要落点: 将来若背包范围变化, 只改这里。
//
// ⚠️ 回调拿到的是 `(bag, slot)` 而**不是**裸 `Item*`: `Action()` 需要在循环内 `DestroyItem(bag, slot)`,
//    而旧核心是每次迭代**重新** `GetItemByPos` 取指针的 ⇒ 这里保持同一模式(每轮现取),
//    销毁后指针不会悬垂。
// --------------------------------------------------------------------------------------------------
template <typename Fn>
void ForEachBackpackItem(Player* player, Fn&& fn)
{
    for (uint8 i = INVENTORY_SLOT_ITEM_START; i < INVENTORY_SLOT_ITEM_END; ++i)
    {
        if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i))
        {
            if (!fn(uint8(INVENTORY_SLOT_BAG_0), i, item))
                return;
        }
    }

    for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
    {
        if (Bag* pBag = player->GetBagByPos(i))
        {
            for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
            {
                if (Item* item = player->GetItemByPos(i, uint8(j)))
                {
                    if (!fn(i, uint8(j), item))
                        return;
                }
            }
        }
    }
}
} // namespace

// --------------------------------------------------------------------------------------------------
// 数据加载(旧 `DataLoader.cpp:254 sRecovery->Load()`)
//
// ⚠️ 旧核心这里是 `CONFIG_ZHCN_DB ? 中文 : 英文` 双分支, 且**英文分支只有 3 列**却被读到
//    `fields[5]` ⇒ 越界读(UB)。本模块与其它已迁模块一致, **只按中文名读写**(线上跑在
//    CONFIG_ZHCN_DB = true 下, 中文名才是真实表名 —— CONVENTIONS.md §4.5)。
//    逐条留痕见 `Recovery.h` 文件头 [1]。
// --------------------------------------------------------------------------------------------------
void Recovery::Load()
{
    m_recoveryMap.clear();
    m_categoryMap.clear();

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `物品ID`,`分组ID`,`奖励积分数量`,`物品`,`数量`,`奖励模板ID` FROM `_物品_回收`"))
    {
        do
        {
            Field* fields = result->Fetch();

            RecoveryTemplate temp;
            temp.categoryId = fields[1].Get<uint32>();
            temp.rewToken   = fields[2].Get<float>();
            temp.rewitem    = fields[3].Get<uint32>();
            temp.rewcunt    = fields[4].Get<uint32>();
            temp.rewid      = fields[5].Get<uint32>();

            // 旧核心 `RecoveryMap.insert(std::make_pair(entry, Temp))` —— 重复 `物品ID` 时
            // insert 保留**先出现**的那一行。这里用 `operator[]` 会覆盖成后出现的 ⇒ 用 insert_or_assign
            // 之外必须先判存在, 因此显式 emplace 保持"先出现者胜"的旧语义。
            m_recoveryMap.emplace(fields[0].Get<uint32>(), temp);
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `分组ID`,`分组名称` FROM `_物品_回收分组`"))
    {
        do
        {
            Field* fields = result->Fetch();
            m_categoryMap.emplace(fields[0].Get<uint32>(), fields[1].Get<std::string>());
        } while (result->NextRow());
    }

    LOG_INFO("server.loading", ">> 已装载物品回收配置: {} 种可回收物品 / {} 个分组。",
             uint32(m_recoveryMap.size()), uint32(m_categoryMap.size()));
}

// --------------------------------------------------------------------------------------------------
// 查询层(旧 `Recovery.cpp:64-91`)
// --------------------------------------------------------------------------------------------------
void Recovery::GetItemInfo(uint32 entry, uint32 count, uint32& categoryId, float& tokenAmount)
{
    // 旧核心先查物品模板是否存在(不存在直接返回, 出参不动) —— 逐字保留。
    if (!sObjectMgr->GetItemTemplate(entry))
        return;

    auto iter = m_recoveryMap.find(entry);
    if (iter != m_recoveryMap.end())
    {
        categoryId  = iter->second.categoryId;
        tokenAmount = float(count) * iter->second.rewToken;
    }
}

uint32 Recovery::GetCategoryId(uint32 entry)
{
    if (!sObjectMgr->GetItemTemplate(entry))
        return 0;

    auto iter = m_recoveryMap.find(entry);
    return iter != m_recoveryMap.end() ? iter->second.categoryId : 0;
}

// 跨模块接缝的数据源(见 `Recovery.h` 文件头的 [跨批发现] (1))。
// ⚠️ 判据**只**看 `m_recoveryMap` 是否含该 entry —— **不**像 `GetCategoryId` 那样先查
//    `sObjectMgr->GetItemTemplate`。这是刻意的: 旧核心 `ItemMod.cpp:2427` 的循环就是纯
//    `RecoveryMap` 成员判定, 加模板检查会把"表里有、但物品模板缺失"的行排除掉, 属行为变更。
bool Recovery::GetRewardId(uint32 entry, uint32& rewid) const
{
    auto iter = m_recoveryMap.find(entry);

    if (iter == m_recoveryMap.end())
        return false;

    rewid = iter->second.rewid;
    return true;
}

uint32 Recovery::GetTokenAmount(Player* player, uint32 categoryId)
{
    float tokenAmount = 0.0f;

    ForEachBackpackItem(player, [&](uint8 /*bag*/, uint8 /*slot*/, Item* item)
    {
        uint32 categoryIdOfItem = 0;
        float  tokenOfItem      = 0.0f;
        GetItemInfo(item->GetEntry(), item->GetCount(), categoryIdOfItem, tokenOfItem);

        if (categoryIdOfItem == categoryId)
            tokenAmount += tokenOfItem;

        return true;
    });

    // 旧核心 `return uint32(tokenAmount);` —— 整体截断一次(不是逐件截断), 逐字保留。
    return uint32(tokenAmount);
}

bool Recovery::HasCategoryItem(Player* player, uint32 categoryId)
{
    bool found = false;

    ForEachBackpackItem(player, [&](uint8 /*bag*/, uint8 /*slot*/, Item* item)
    {
        if (GetCategoryId(item->GetEntry()) == categoryId)
        {
            found = true;
            return false; // 旧核心"主背包命中即 return true"的短路
        }

        return true;
    });

    return found;
}

// --------------------------------------------------------------------------------------------------
// 协议层(旧 `Recovery.cpp:166-205`)
// --------------------------------------------------------------------------------------------------
void Recovery::OpenPanel(Player* player)
{
    // 旧: `oss << "0#"` 然后只列**背包里确实有货**的分组, 形如 "0#1-装备:2-材料:"。
    std::string msg = "0#";

    for (auto const& [categoryId, name] : m_categoryMap)
    {
        if (HasCategoryItem(player, categoryId))
            msg += Acore::StringFormat("{}-{}:", categoryId, name);
    }

    sGCAddon->SendPacketTo(player, "GC_S_RECOVERY", msg);
}

void Recovery::SendCategoryMsg(Player* player, uint32 categoryId)
{
    // 旧: "1#<本组可换积分总数>#<物品ID>-<数量>:..."。
    std::string msg = Acore::StringFormat("1#{}#", GetTokenAmount(player, categoryId));

    ForEachBackpackItem(player, [&](uint8 /*bag*/, uint8 /*slot*/, Item* item)
    {
        uint32 entry = item->GetEntry();

        if (GetCategoryId(entry) == categoryId)
            msg += Acore::StringFormat("{}-{}:", entry, item->GetCount());

        return true;
    });

    sGCAddon->SendPacketTo(player, "GC_S_RECOVERY", msg);
}

// --------------------------------------------------------------------------------------------------
// 执行层(旧 `Recovery.cpp:207-268`)
// --------------------------------------------------------------------------------------------------
void Recovery::Action(Player* player, uint32 categoryId)
{
    uint32 tokenAmount = 0;

    ForEachBackpackItem(player, [&](uint8 bag, uint8 slot, Item* item)
    {
        uint32 entry = item->GetEntry();
        uint32 count = item->GetCount();

        uint32 categoryIdOfItem = 0;
        float  tokenOfItem      = 0.0f;
        GetItemInfo(entry, count, categoryIdOfItem, tokenOfItem);

        if (categoryIdOfItem != categoryId)
            return true;

        // 逐件补发物品 / 发奖励模板(旧核心在**销毁之前**做, 逐字保留)。
        auto iter = m_recoveryMap.find(entry);
        if (iter != m_recoveryMap.end())
        {
            if (iter->second.rewitem && iter->second.rewcunt)
                player->AddItem(iter->second.rewitem, iter->second.rewcunt * count);

            if (iter->second.rewid)
                sRew->Rew(player, iter->second.rewid, count);
        }

        player->DestroyItem(bag, slot, true);

        // 旧核心是 `tokenAmount += _tokenAmount;`(`uint32 += float`)。
        // 因累加值恒为整数, `acc + uint32(t)` 与 `uint32(acc + t)` **数学等价**
        // (frac(acc) 恒为 0 ⇒ 截断只作用在 t 上); 显式写 `uint32(...)` 只为避开隐式窄化告警。
        tokenAmount += uint32(tokenOfItem);

        return true;
    });

    // ⚠️ 顺序逐字保留: 先刷面板 → 再提示 → 再加积分 → 最后补完成固定任务 30002。
    OpenPanel(player);

    ChatHandler(player->GetSession()).PSendSysMessage("回收物品获得[{}] X {}",
                                                      sString->GetText(STR_TOKEN), tokenAmount);

    sCF->UpdatePlayerToken(player, tokenAmount, true, "[回收]奖励");

    // 旧核心的固定任务 ID(硬编码 30002), 逐字保留。
    sCF->CompleteQuest(player, 30002);
}
