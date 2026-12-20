#ifndef MODZH_CHARS_TALISMAN_H__
#define MODZH_CHARS_TALISMAN_H__

#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

// ==================================================================================================
// 序位 36 Talisman —— 法宝
//
// 旧核心规模: Talisman.h 49 行 + Talisman.cpp 841 行。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的侵入面(逐条列出, 新架构的落点见下)
// --------------------------------------------------------------------------------------------------
//   1) Player.h:1456  `uint32 TalismanValue;`(构造函数 Player.cpp:822 置 0)
//         —— 本命法宝数值。
//   2) Player.h       `std::unordered_map<uint32, uint32> TalismanMap;`
//         —— 7 个槽位(键 1..7) -> 该槽已装备的法宝 entry(0 = 空)。
//   3) characters 表加 1 列 `TalismanValue`(登录读、登出/击杀 BOSS 写)。
//   4) 角色库表 `character_talisman(guid, ID_1..ID_7)`, 由**核心预备语句**
//      `CHAR_REP_TALISMAN`(旧 CharacterDatabase.cpp:607)写入 —— 旧核心唯一一处
//      "把自定义功能塞进核心预备语句表"的地方。
//   5) Player.cpp:2367   幸运抽奖 MIDITEM 下发图标时调 `sTalisman->GetIcon(itemid)`
//                          (旧 LuckDraw.cpp:73 也调同一函数)。
//   6) Player.cpp:11683  `Player::CanTakeMoreSimilarItems` 里"已装备法宝 +1"修正。
//   7) GCAddon.cpp:256-268  `GC_C_TALISMAN` 上行(action 0 = 装备 / 1 = 请求全量)
//      GCAddon.cpp:693    `SendAllData` 里下发法宝值。
//   8) MainFunc.cpp:549   `case MF_TALISMAN: SendPacket + CloseMenu`
//   9) CustomCommand.cpp:1070  GM 命令 `.talismanvalue`(AddTalismanValue + SaveTalisManValue)
//  10) UnitMod/CreatureMod.cpp:181-208  击杀奖励法宝值(正数给击杀者 / 负数给全队,
//                          副本 BOSS 额外落库)
//
// --------------------------------------------------------------------------------------------------
// 新核心(零核心改动)的替代
// --------------------------------------------------------------------------------------------------
//   Player 的两个字段      -> 类内私有 `_values` / `_equipped`(按 ObjectGuid 索引), 登出 erase;
//   characters.TalismanValue -> 模块自管角色库表 `_法宝_本命值` + 迁移块;
//   character_talisman       -> 模块自管角色库表 `_法宝_装备记录` + 迁移块
//                               (旧核心的 REPLACE INTO 逐字对应为 REPLACE INTO 新表);
//   GCAddon 的两处硬编码     -> `RegisterToGCAddon()`(见 .cpp 尾);
//   MainFunc 的 case         -> `RegisterToMainFunc()`;
//   击杀奖励的两处直调       -> framework 的 `sRew->RegisterKillTalismanValueFn`(见下"依赖倒挂");
//   GM 命令 `.talismanvalue` -> 属**命令批次**, 本序位只提供 API(AddTalismanValue /
//                               SaveTalisManValue 均为 public), 不注册命令。
//   世界库配置表             -> 旧核心双分支的**中文分支** `__法宝`(法宝物品ID, 分组ID)
//                               = 线上真实表名, 沿用, 零迁移。
//
// --------------------------------------------------------------------------------------------------
// ★ 依赖倒挂: CreatureMod(击杀奖励)在 mod-zh-combat, 且**早已落地**
// --------------------------------------------------------------------------------------------------
//   旧核心是 `CreatureKillRew::OnCreatureKill` 直调 `sTalisman->...`, 属"领域直调领域"。
//   本项目的分层是"领域模块只依赖 base + framework"(实测 modules/ 下**没有任何**
//   领域 -> 领域的 `#include`, 见 MIGRATION_PROGRESS.md §7 关于序位 23 的记述)
//   ⇒ 不在这里反向 include mod-zh-combat。改为向 framework 的 `sRew` 注册一个回调:
//        sRew->RegisterKillTalismanValueFn(...)     // 本文件(RegisterToReward)
//   由 CreatureMod 在 `击杀奖励法宝值` 处调用 `sRew->AddKillTalismanValue(...)`。
//   (同一批还给 `自定义等级值` 留了 `RegisterKillRankValueFn`, 由序位 40 Rank 注册。)
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全: 用 std::recursive_mutex(不是 std::mutex)
// --------------------------------------------------------------------------------------------------
//   这些状态会被**不同线程**触碰, 必须加锁:
//     - PlayerScript::OnPlayerLogin / OnPlayerLogout、GCAddon 上行 handler、MainFunc handler、
//       GM 命令          -> 世界会话线程;
//     - PlayerScript::OnPlayerCreatureKill(击杀奖励, 经 sRew 回调进来) -> **地图更新线程**
//       (MapUpdater 多线程并行);
//     - Player::CanTakeMoreSimilarItems(HasTalismanEquiped) -> 调用点分散在会话线程与地图线程。
//
//   选 recursive 而不是普通锁的判据是"**有多少条『加锁方法 -> 另一个加锁方法』的边**"
//   (判据是"数边", 不是"有没有环"):
//     OnLogin            -> ApplyOnLogin, AddTalismanValue
//     OnLogout           -> SaveTalisManValue
//     EquipTalisman      -> IsMidItem, GetGroupId, GetEntryByID, SendPacket,
//                           UpdateTalismanValueOnEquip, SendTalisManValue
//     AddTalismanValue   -> GetEntryByID, SendTalisManValue
//     HasTalismanEquiped -> (无)
//   共 10+ 条边 ⇒ 普通 `std::mutex` **必然**同线程死锁(例: EquipTalisman 持锁 -> IsMidItem 再取锁)。
//   故用 `std::recursive_mutex` + `mutable`(const 查询方法也要能加锁)。
//
//   仍遵守两条纪律:
//     1) 锁粒度收紧 —— 能在一个临界区里做完的不要拆开;
//     2) 耗时的外部调用(发封包 / 落库 / 给玩家加物品)**尽量放到锁外**, 见 .cpp 里的分段写法。
//
// --------------------------------------------------------------------------------------------------
// ★ 刻意偏离旧核心的地方(共 4 处, 全部是**修复**, 逐条见 features.txt 的三段式留痕)
// --------------------------------------------------------------------------------------------------
//   (a) `Load()` 的钩子时机 —— 旧核心挂 `OnAfterConfigLoad`, 而该钩子在
//       `sObjectMgr->LoadItemTemplates()` **之前**执行(新核心 World.cpp:297 < :525;
//       旧核心 World.cpp:1410 < :1613, 同一顺序) ⇒ `Load()` 里的
//       `sObjectMgr->GetItemTemplate(entry)` **恒返回 nullptr** ⇒ `TalismanMap` 恒空
//       ⇒ 每次开服后整个法宝功能都是**死的**, 只有手工 `.reload config` / `.rl all`
//       (那时物品模板已加载)之后才生效。
//       本模块改挂 `WORLDHOOK_ON_BEFORE_WORLD_INITIALIZED`(World.cpp:1018, 在
//       LoadItemTemplates 之后、网络监听启动之前), 并**保留** `OnAfterConfigLoad(reload==true)`
//       这条旧核心唯一能生效的路径(见 TalismanHooks.cpp)。
//   (b) `EquipTalisman` 的 `ID` **客户端可控**(来自 addon 协议 `GC_C_TALISMAN#action#ID#entry`),
//       旧核心只做 `player->TalismanMap.find(ID)`, ID 越界(如 0 / 99)时 find 返回 end()
//       ⇒ 占用检查被跳过、但**物品照样被销毁、属性照样被加上、且不写进任何槽位**
//       ⇒ 玩家可反复"装备"同一法宝获得**永久且可叠加**的属性。已加 `ID ∈ [1,7]` 校验。
//   (c) `SaveTalisManValue(player, /*logout=*/false)` 的守卫 `sSwitch->GetValue(ST_TALISMAN) >
//       player->TalismanValue` —— 当本命值**刚好涨到上限**时(这一击的增量恰恰把它顶满)
//       该条件为假 ⇒ **这次增量不落库**(要等登出才写), 服务器崩溃即丢失。
//       紧跟着的提示文案是"本命法宝信息已保存", 说明作者意图就是"保存"; 且改成 `>=` 后
//       该条件恒真(本命值恒被夹取到 [0, 上限], 见 AddTalismanValue) ⇒ 已改为 `>=`。
//   (d) `ITEM_MOD_SPELL_HEALING_DONE` / `ITEM_MOD_SPELL_DAMAGE_DONE` —— 旧核心是
//       `case A: case B: break;`(no-op, 注释写着 `// deprecated item mods`)。
//       本模块按新核心 `Player::ApplyItemMods` 的现行写法改为
//       `ApplySpellHealingBonus` / `ApplySpellDamageBonus` —— 理由: 法宝的语义就是
//       "不占装备栏的装备", 属性口径应与"真装备上同一件物品"一致; 旧核心那段是
//       `ApplyItemMods` 的**过期拷贝**(该 case 是上游后来才补上应用的)。
//
// --------------------------------------------------------------------------------------------------
// ★ 已知差异(无法在零核心改动下复刻, 记在 features.txt)
// --------------------------------------------------------------------------------------------------
//   [已知差异 A] 旧 `Player.cpp:11683` 的 `CanTakeMoreSimilarItems` 修正
//       (`if (sTalisman->HasTalismanEquiped(this, pProto->ItemId)) curcount++;`)
//       **没有对应钩子**: 新核心 `PlayerStorage.cpp:803` 的该函数体内**没有任何
//       `sScriptMgr->On...` 调用**, 而 `OnPlayerBeforeStoreOrEquipNewItem` /
//       `OnPlayerStoreNewItem` 都是 `void`(无法否决)且只覆盖商店/入库路径。
//       ⇒ 不复刻。影响: 装了 `MaxCount` 受限法宝的玩家可以**多拿 1 个**同名法宝放背包
//       (旧核心会拦)。不影响"能否装备第二个"(装备路径的"已装备该法宝"/同组互斥/占用检查
//       仍在, 见 EquipTalisman)。
//   [已知差异 B] `GC_C_TALISMAN` 分支旧核心**没有 `return true`**, 落到函数末尾的
//       `return false`(消息不被拦截) —— 照抄旧行为, 见 RegisterToGCAddon。
//   [已知差异 C] 旧核心那句
//       `PSendSysMessage("你正处在战斗中，更新法宝失败！", sCF->GetItemLink(entry).c_str())`
//       的格式串里**没有 `%s`**, 多传的实参被忽略(旧核心的笔误, 无副作用)。
//       新核心该重载走 fmt 解析 ⇒ 直接去掉多余实参(文案不变)。
//
// --------------------------------------------------------------------------------------------------
// ★ 死代码(原样保留, 不启用也不删)
// --------------------------------------------------------------------------------------------------
//   - 旧 `Talisman.h` 里被注释掉的 11 个方法声明(GetDescription / SendTalismanQuery /
//     UpdateTalisman / UpdataDB / UpdatePlayerStat / OnCreatureKill / OnQuestComplete /
//     OnKillStreak / OnBGWin / OnJoinEvent / OnWorldBossKill) —— 无声明、无实现, 保留说明。
//   - 旧 `TalismanPlayerScript::OnCreatureKill` 的**函数体整段被注释**
//     (真正的击杀奖励在 UnitMod/CreatureMod 里) ⇒ 本模块**不注册**
//     `PLAYERHOOK_ON_CREATURE_KILL`, 该钩子留给 CreatureMod。
//   - `Talisman::GetName` —— 全仓**无调用点**(旧核心也没有), 保留实现备将来使用。
//   - `EquipTalisman` 里的"完成法宝炼化任务 91146"与末尾"掌天瓶"(SpiritPowerInterval)
//     两个注释块 —— 保留注释。
//   - 旧 `Load()` 的英文分支 `_talisman` —— 线上跑中文分支, 不迁移(见 .cpp 的 Load)。
// ==================================================================================================

#define TALISMAN_VALUE_ITEM 100010

// 7 个槽位的合法编号(旧核心 OnLogin 就是 `for (size_t i = 1; i <= 7; i++)`)。
constexpr uint32 TALISMAN_SLOT_FIRST = 1;
constexpr uint32 TALISMAN_SLOT_LAST  = 7;
// 本命法宝固定装在中间槽(旧核心到处硬编码 7)。
constexpr uint32 TALISMAN_SLOT_MID   = 7;

class Talisman
{
public:
    static Talisman* instance()
    {
        static Talisman instance;
        return &instance;
    }

    // ---- 数据加载(旧 DataLoader.cpp:247 sTalisman->Load()) ----
    void Load();

    // ---- 旧 Talisman.h 的同名接口(逐字保留) ----
    bool        HasTalismanEquiped(Player* player, uint32 entry);
    uint32      GetEntryByID(Player* player, uint32 ID);
    std::string GetIcon(uint32 entry);
    std::string GetName(uint32 entry);
    uint32      GetGroupId(uint32 entry);
    void        SendPacket(Player* player);
    void        EquipTalisman(Player* player, uint32 ID, uint32 entry);
    void        ApplyOnEquip(Player* player, uint32 entry, bool apply);
    void        ApplyOnLogin(Player* player);

    void UpdateTalismanValueOnEquip(Player* player, bool equip);
    void SendTalisManValue(Player* player);
    void AddTalismanValue(Player* player, uint32 value, bool kill);
    void SaveTalisManValue(Player* player, bool logout = false);

    bool IsMidItem(uint32 entry);

    // ---- 新架构新增: 状态生命周期 ----
    // 旧核心把 7 个槽位与 TalismanValue 挂在 Player 字段上, 登录时填充、登出时落库;
    // 新核心无这些字段 ⇒ 由 PlayerScript 钩子显式驱动, 并在登出时 erase。
    void OnLogin(Player* player);
    void OnLogout(Player* player);

    // ---- 新架构新增: 注册到 framework ----
    void RegisterToGCAddon();   // GC_C_TALISMAN 上行 + GC_S_TALISMAN_VALUE 数据段
    void RegisterToMainFunc();  // MF_TALISMAN
    void RegisterToReward();    // 击杀奖励法宝值(旧 CreatureMod 直调 -> sRew 注册表)

    // 击杀奖励入口(由 sRew 的回调转发进来)。
    // 旧核心的 `CreatureMod.cpp:183/195/203` 直调 AddTalismanValue + 条件 SaveTalisManValue;
    // 这里把"给值 + 是否立刻落库"合成一个入口, 让 CreatureMod 侧只负责遍历队伍成员。
    void OnKillReward(Player* player, int32 value, bool saveNow);

private:
    Talisman() = default;
    ~Talisman() = default;
    Talisman(Talisman const&) = delete;
    Talisman& operator=(Talisman const&) = delete;

    // 旧 `extern std::unordered_map<uint32, uint32> TalismanMap` —— entry -> 分组ID。
    // (收进类内私有成员, 避免在全局命名空间放名字过于通用的变量。)
    std::unordered_map<uint32, uint32> _map;

    // 旧 `player->TalismanMap` —— 键是槽位 ID(1..7), 值是已装备的 entry(0 = 空)。
    // 登录时补齐 7 个槽位(与旧核心一致), 登出时整条 erase。
    using SlotMap = std::unordered_map<uint32, uint32>;
    std::unordered_map<ObjectGuid, SlotMap> _equipped;

    // 旧 `player->TalismanValue`。
    std::unordered_map<ObjectGuid, uint32> _values;

    mutable std::recursive_mutex _mutex;

    // 无锁助手: 调用者必须已持有 _mutex。
    // 读路径一律用 find, 绝不用 operator[](不存在的键会**插入**一个空表, 那是写操作)。
    static uint32 GetSlotEntry(SlotMap const& slots, uint32 id)
    {
        auto const itr = slots.find(id);
        return itr != slots.end() ? itr->second : 0;
    }

    // 无锁助手: 补齐 7 个槽位(1..7 -> 0), 幂等。调用者必须已持有 _mutex。
    // 对应旧核心 OnLogin 的 `for (size_t i = 1; i <= 7; i++) player->TalismanMap.insert(...)`
    // —— 用 insert(不覆盖已有键), 与旧核心一致。
    SlotMap& EnsureSlots(ObjectGuid guid)
    {
        SlotMap& slots = _equipped[guid];

        for (uint32 id = TALISMAN_SLOT_FIRST; id <= TALISMAN_SLOT_LAST; ++id)
            slots.insert(std::make_pair(id, 0));

        return slots;
    }

    // 无锁助手: 取玩家的本命值(不存在 = 0)。调用者必须已持有 _mutex。
    uint32 GetValue(ObjectGuid guid) const
    {
        auto const itr = _values.find(guid);
        return itr != _values.end() ? itr->second : 0;
    }
};

#define sTalisman Talisman::instance()

#endif // MODZH_CHARS_TALISMAN_H__
