#include "PetMod.h"

#include "Creature.h"
#include "Pet.h"
#include "ScriptMgr.h"
#include "TemporarySummon.h"

// ==================================================================================================
// 宠物属性修正 (PetMod) —— 核心钩子接入 (序位 22)
//
// 旧核心对核心源码共 4 处侵入, 逐条对照如下:
//
//   旧核心调用点                                            新核心钩子
//   ------------------------------------------------------  ----------------------------------------
//   DataLoader.cpp:256  sPetMod->Load()                     WorldScript::OnLoadCustomDatabaseTable
//   StatSystem.cpp:1252 Guardian::UpdateArmor 末尾          AllCreatureScript::OnAllCreatureUpdate
//                       sPetMod->GetArmorLimit(this,value)  (补施加, 见下 [已知差异])
//   StatSystem.cpp:1279 Guardian::UpdateMaxHealth 末尾      -------------------------------- ^ 同上
//                       sPetMod->GetHpMod(this, value)
//   StatSystem.cpp:1398 Guardian::UpdateDamagePhysical 末尾  ------------------------------- ^ 同上
//                       sPetMod->GetMinDmgMod(this, min, max)
//
// --------------------------------------------------------------------------------------------------
// [已知差异] 三处属性补丁的落点: 从"算 base 的过程中改" 改成 "算完之后补施加"
//
//   旧核心是把调用插进 Guardian::UpdateArmor / UpdateMaxHealth / UpdateDamagePhysical 的函数体,
//   改的是尚未写进属性字段的局部量:
//
//       void Guardian::UpdateArmor()          { ... sPetMod->GetArmorLimit(this, value); SetArmor(value); }
//       void Guardian::UpdateMaxHealth()      { ... sPetMod->GetHpMod(this, value);      SetMaxHealth(value); }
//       void Guardian::UpdateDamagePhysical() { ... sPetMod->GetMinDmgMod(this, min, max); SetStatFloatValue(...); }
//
//   新核心**没有**任何能插进这三个函数末尾的脚本钩子(StatSystem.cpp 里只有 Player 侧的
//   OnPlayerAfterUpdateMaxHealth / OnPlayerBeforeUpdateAttackPowerAndDamage 等, 宠物侧一个都没有),
//   而"核心零改动"是硬目标 ⇒ 改为在宠物每帧更新末尾(AllCreatureScript::OnAllCreatureUpdate)
//   检查属性是否被引擎重算过, 是则补施加一次。
//
//   触发判据(见 PetMod::ApplyMods): 把本模块**上一次写进去的值**记在 `PetMod::_applied` 里,
//   每帧比较当前值。相等 => 引擎没重算, 直接跳过(每帧只做 3 次比较, 不写属性、不发更新包);
//   不相等 => 引擎刚重算过(或有别处改过), 在当前的 base 之上重新施加修正。
//
//   这样做与旧核心的差异只有两点, 都是旧核心本身就有的性质:
//     * 时机: 旧核心在同一个函数内完成, 本模块晚到"同一帧的宠物更新末尾"。玩家不可感知。
//     * 极端巧合: 若引擎重算出的 base 恰好等于"上次写入的加成后数值", 本帧会漏掉一次重算;
//       下一帧引擎再次重算时会自动纠正。触发概率极低且可自愈, 故不做额外处理。
//
//   ★ 必须加锁: 与 ZoneAura 完全同款的原因 —— MapUpdater 会起 N 个 worker 线程并行跑
//     Map::Update, 不同地图的 OnAllCreatureUpdate 是并发的, 而 `_applied` 是模块自管的共享容器。
//     锁在 PetMod 内部, 临界区只含快照读改写; 属性计算在锁外。见 MIGRATION_PROGRESS.md §6.2。
//
//   若将来愿意接受核心 patch, 最省事的等价改法是在上述三个函数末尾各插一行回调(约 3 行 diff),
//   届时可删掉本文件的 AllCreatureScript 与 PetMod::ApplyMods 的脏值检测部分。
// ==================================================================================================

// 旧 DataLoader.cpp:256 sPetMod->Load(); —— 世界库自定义表加载时机
class ZhCombatPetMod_WorldScript : public WorldScript
{
public:
    ZhCombatPetMod_WorldScript() : WorldScript("ZhCombatPetMod_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sPetMod->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会把表白读一遍。
    //
    // ★★ 2026-09-28 重大更正 —— 原注释(2026-09-20 跨批清账)写的是:
    //     "✅ 本序位**可以**补: `PetMod::Load()` 自身取 `_mutex`(`PetMod.cpp:66`), 全部读者也都在
    //      `_mutex` 内 ⇒ 补这条路径**不引入**新的数据竞争。"
    //    **该论证的第二半是错的**, 而且错得正是最危险的那种(结论对、理由错 ⇒ 掩盖了真实缺陷):
    //     * `Load()` 确实取 `_mutex`, 但 `_mutex` 保护的是 `_applied`(运行期可变状态);
    //     * 读者 `GetTemplate()`(`PetMod.cpp` 的 `find`)读 `_templates` **完全不持锁**,
    //       两处调用点(`ApplyMods` / 死代码 `GetSpAddPct`)也都在锁外
    //       ⇒ **`_mutex` 从未保护过 `_templates`**。
    //   ⇒ 实际情况是: 本序位自 2026-09-20 起就**带着一个数据竞争**(地图线程遍历 `_templates` 的同时
    //     世界线程 `.reload config` 调 `clear()` = UB), 且 `GetTemplate()` 返回表内指针
    //     (`&itr->second`)、调用方持有它跨越三次 `Apply*Mod` 调用 ⇒ 还会**悬垂指针**。
    //   ⇒ 现已按与 CharMod / CreatureMod / ZoneAura 同款的 **RCU-lite 双缓冲**修好
    //     (表移入 `PetMod.cpp` 匿名命名空间, 旧表永不释放, 读者零锁)。
    //   ★ 教训(与 2026-09-28 的 `GCAddon.cpp` 19 条编译错误同源): **"读者都在锁内"这类断言必须
    //     逐个调用点核实**, 不能从"写者取了锁"反推 —— 写者取的那把锁可能压根不保护这张容器。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sPetMod->Load();
    }
};

// 旧 StatSystem.cpp 的三处属性补丁 —— 宠物每帧更新末尾补施加, 并回收脏值快照
class ZhCombatPetMod_CreatureScript : public AllCreatureScript
{
public:
    ZhCombatPetMod_CreatureScript() : AllCreatureScript("ZhCombatPetMod_CreatureScript") { }

    void OnAllCreatureUpdate(Creature* creature, uint32 /*diff*/) override
    {
        // 宠物/守护者在核心里的类型是 Guardian(Pet 也继承自它), 构造时置 UNIT_MASK_GUARDIAN
        // (TemporarySummon.cpp:426), 故这里用 IsGuardian() 过滤, 普通生物直接返回。
        if (!creature || !creature->IsGuardian())
            return;

        // Guardian 由 TempSummon -> Creature 单链继承, 静态向下转换安全
        sPetMod->ApplyMods(static_cast<Guardian*>(creature));
    }

    void OnCreatureRemoveWorld(Creature* creature) override
    {
        if (!creature || !creature->IsGuardian())
            return;

        sPetMod->ForgetGuardian(creature->GetGUID());
    }
};

void AddSC_zh_combat_petmod()
{
    new ZhCombatPetMod_WorldScript();
    new ZhCombatPetMod_CreatureScript();
}
