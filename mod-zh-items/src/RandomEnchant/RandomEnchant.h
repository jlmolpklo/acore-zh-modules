#ifndef MODZH_ITEMS_RANDOMENCHANT_H__
#define MODZH_ITEMS_RANDOMENCHANT_H__

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "Define.h"

class Item;
class Player;

// ==================================================================================================
// 随机附魔 / 附魔提取与覆盖 (RandomEnchant) —— 序位 19
//
// 数据表 (世界库, 线上库已是中文名, 零迁移):
//   _物品_附魔提取与覆盖   旧核心 _itemmod_extract_enchant  -> ExtractEnchantMap
//     列: 物品ID, 是否可以提取附魔, 是否可以覆盖附魔
//
// 旧行为说明 (迁移时忠实保留, 不要"顺手修好"):
//   * RandomEnchantVec (随机附魔词条表) 在旧核心里**永远不会被填充** ——
//     Load() 中读 `_random_enchant` 的整段 SELECT 被注释掉了。因此 Enchant() 恒在
//     `RandomEnchantVec.empty()` 处返回 false, 对应的 spell_random_enchant 必然施放失败。
//   * OnCreate() 在旧核心**没有任何调用点**(已 grep 全仓确认), 属死代码。
//   两者保留原样, 只为保证"迁移前后玩家可感知行为完全一致"。
//   若日后要启用随机附魔: 建 `_物品_随机附魔`(物品ID, 附魔ID) 表, 在 Load() 里打开被注释的
//   查询, 并给随机附魔词条物品找一个创建时的调用点(新核心 ItemScript 无创建钩子, 需另行设计)。
//
// 本文件依赖 ItemMod (序位 20) 的两个函数: AddItem / GenerateEnchantId。
// 它们已随序位 19 以"前置最小实现"落地在 src/ItemMod/, 见 ItemMod.h 顶部说明。
// ==================================================================================================

// 旧核心给"随机附魔词条"占位用的固定附魔 ID
#define ON_CREATE_ENCHANT_ID 1

// ★ 2026-09-28: 原先这里是两个 `extern` 裸全局(`RandomEnchantVec` / `ExtractEnchantMap`)。
//   补回热重载后它们已**移入 `RandomEnchant.cpp` 的匿名命名空间**, 改为
//   "原子换指针 + 旧表永不释放"双缓冲(`RandomEnchantTableRef()` / `ExtractEnchantTableRef()`),
//   因为读者在**地图线程**的施法路径上(`SpellScript::CheckCast`), 与 `.reload config` 并发。
//   两张表的读者**全部在 `RandomEnchant.cpp` 内** ⇒ 走局部名遮蔽即可, 无需类静态访问器。
//   依据与"为什么两张表都转"(含当前恒空的 `RandomEnchantVec`)见 `RandomEnchant.cpp` 的同名块。

struct RandomEnchantTemplate
{
    uint32 entry;       // 物品ID
    uint32 enchantId;   // 附魔ID
};

// 附魔提取与覆盖: 某物品能否被提取附魔 / 能否被覆盖附魔
struct ExtractEnchantTemplate
{
    bool CanExtract;    // 是否可以提取附魔
    bool CanEnchant;    // 是否可以覆盖附魔
};

class RandomEnchant
{
public:
    static RandomEnchant* instance()
    {
        static RandomEnchant instance;
        return &instance;
    }

    // 从 `_物品_附魔提取与覆盖` 装载配置(随机附魔表恒空, 见上)。
    // 挂载点: `WorldScript::OnLoadCustomDatabaseTable`(启动) + `WorldScript::OnAfterConfigLoad(reload=true)`
    //         (`.reload config`) —— 两张表已改为双缓冲, 可安全在运行期重跑。
    void Load();

    // 旧核心死代码, 无调用点。保留签名以便日后启用。
    void OnCreate(Item* item);

    // 把 castItem(随机附魔词条) 上的随机附魔写到 targetItem 的 PROP_ENCHANTMENT_SLOT_4。
    // RandomEnchantVec 恒为空 ⇒ 当前恒返回 false(与旧核心一致)。
    bool Enchant(Player* owner, Item* castItem, Item* targetItem);
};

#define sRandomEnchant RandomEnchant::instance()

#endif // MODZH_ITEMS_RANDOMENCHANT_H__
