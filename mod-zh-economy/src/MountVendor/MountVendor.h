#ifndef MODZH_ECONOMY_MOUNT_VENDOR_H__
#define MODZH_ECONOMY_MOUNT_VENDOR_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"
#include "ScriptedGossip.h"

class Creature;
class Player;

// 旧核心 `MountVendor.h:1` 的 `#define MountTryTime 5`(单位: 秒), 逐字保留语义。
inline constexpr uint32 MOUNT_TRIAL_SECONDS = 5;

// 坐骑商人 gossip 的 sender 取值。
//
// ⚠️⚠️ 旧核心 `MountVendorScript::OnGossipSelect(player, creature, sender, action)` 是
//    **`switch (sender)` 分支、`action` 恒为 `spellId`**(菜单项这样加:
//    `ADD_GOSSIP_ITEM(icon, name, GOSSIP_SENDER_MAIN, spellId)`)。
//    迁移时最容易踩的一处语义误读, 就是把 sender 的偏移当成 action 去分派 —— 症状是
//    "所有菜单项都点不动"(每个分支都落空)。这里把六个 sender 抄成具名常量,
//    业务层与脚本层共用同一份, 避免两侧各写一遍数字而写歪。
enum MountVendorSender : uint32
{
    MOUNT_SENDER_DETAIL    = GOSSIP_SENDER_MAIN,       // 1: 点列表里的坐骑 -> 只发详情菜单
    MOUNT_SENDER_LAND_LIST = GOSSIP_SENDER_MAIN + 1,   // 2: 陆地坐骑列表
    MOUNT_SENDER_FLY_LIST  = GOSSIP_SENDER_MAIN + 2,   // 3: 飞行坐骑列表
    MOUNT_SENDER_VIEW      = GOSSIP_SENDER_MAIN + 3,   // 4: 查看 -> 详情菜单 + 试乘
    MOUNT_SENDER_BUY       = GOSSIP_SENDER_MAIN + 4,   // 5: 购买
    MOUNT_SENDER_RETURN    = GOSSIP_SENDER_MAIN + 5,   // 6: 返回对应列表

    // 下面两个是**新架构新增**的 sender(旧核心没有): 旧核心的购买确认走
    // `sCF->SendAcceptOrCancel(player, 997, notice)` 的"假面板 + menuId 997 分派",
    // 而该分派点在旧核心是 `CommonFunc::DoAciotnAfterAccept` 里对 MiscHandler 的核心改动,
    // 新核心不存在(裸封包不写 PlayerTalkClass ⇒ 核心三道硬校验必然 return)。
    // 迁移方案: 在 NPC 自身的**真实 gossip 菜单**上做两步确认(与幻化 999 同款手法,
    // 见 mod-zh-items 的 TransmogrificationItem.cpp)。旧核心只用到 +5, 故 +6/+7 无冲突。
    MOUNT_SENDER_CONFIRM   = GOSSIP_SENDER_MAIN + 6,   // 7: 确认购买(菜单项带 popupText)
    MOUNT_SENDER_CANCEL    = GOSSIP_SENDER_MAIN + 7,   // 8: 取消购买
};

// 旧核心 `MountVendorTemplate`(MountVendor.h:3-8) —— 字段与语义逐字保留。
struct MountVendorTemplate
{
    uint32 spellId{0};    // `坐骑技能ID`
    uint32 reqId{0};      // `购买需求模板ID`(framework 的 `_模板_需求`)
    bool   onSale{false}; // `是否售卖`
};

// 旧核心挂在 `Player` 上的试乘字段(Player.h:1530-1533 的 mountSpellId / mountTimer / isTryMount)。
// 旧核心把 5 秒计时写在 `Player::Update` 里(Player.cpp:2265-2274)。
struct MountTrialState
{
    uint32 spellId{0};    // 旧 Player::mountSpellId
    uint32 elapsedMs{0};  // 旧 Player::mountTimer
    bool   active{false}; // 旧 Player::isTryMount
};

// 旧核心挂在 `Player` 上的待购买字段(Player.h:1530-1531 的 mountSpellId / mountReqId),
// 由 `CommonFunc::DoAciotnAfterAccept` 的 `case 997` 消费。
struct MountPurchaseState
{
    uint32 spellId{0}; // 旧 Player::mountSpellId
    uint32 reqId{0};   // 旧 Player::mountReqId
};

class MountVendor
{
public:
    static MountVendor* instance()
    {
        static MountVendor instance;
        return &instance;
    }

    // 装载 `_坐骑_预览与售卖`(世界库)。旧核心 `MountVendor::Load()`。
    void Load();

    // ---- gossip 菜单构建(旧 `MountVendorScript` 的成员函数) ----

    // 旧 `AddMountList(Player*, bool flymount)` —— 清空菜单后只填菜单项, 发包由脚本层负责。
    void ShowMountList(Player* player, bool flying) const;

    // 旧 `case GOSSIP_SENDER_MAIN` / `case GOSSIP_SENDER_MAIN + 3` 的**前半段**:
    // 清空菜单 -> 建"查看/购买/返回"三项 -> 发包。
    void ShowMountDetails(Player* player, Creature* creature, uint32 spellId) const;

    // 旧 `case GOSSIP_SENDER_MAIN + 3` 的**后半段**: 试乘。
    // ⚠️ 逐字保留 `if (player->HasAura(action)) break;` ⇒ 已持有该光环时**不试乘**
    //    (但上面的详情菜单已经发出去了)。
    void StartTrial(Player* player, uint32 spellId);

    // 旧 `case GOSSIP_SENDER_MAIN + 4`(设 mountReqId/mountSpellId)
    //   + `sCF->SendAcceptOrCancel(player, 997, notice)` 的等价实现。
    // 新架构改为发出真实的两步确认菜单(见 MountVendorSender 的说明)。
    void PreparePurchase(Player* player, Creature* creature, uint32 spellId);

    // 旧 `CommonFunc::DoAciotnAfterAccept` 的 `case 997` 逐字等价实现。
    // 返回 true 表示"已处理"(无论校验是否通过), false 表示"没有待确认状态"。
    bool CompletePurchase(Player* player);

    // 丢弃待确认状态。对应旧核心 `OnGossipSelect` 开头那行 `player->mountReqId = 0;`
    // (旧核心每次选菜单都会把待购买状态清零, 只有"购买"那一次会重新写入)。
    void CancelPurchase(ObjectGuid guid);

    // 旧 `Player::Update` 的试乘心跳(Player.cpp:2265-2274)。
    void UpdateTrial(Player* player, uint32 diff);

    // 登出清理(旧核心不需要 —— 那些字段是 Player 的成员, 随对象销毁)。
    void ClearPlayer(ObjectGuid guid);

    // ---- 配置查询(旧 `MountVendorScript` 的同名方法) ----
    [[nodiscard]] bool IsOnSale(uint32 spellId) const;
    [[nodiscard]] bool IsFlyingMount(uint32 spellId) const;
    [[nodiscard]] uint32 GetRequirementId(uint32 spellId) const;
    [[nodiscard]] std::string GetMountName(uint32 spellId) const;
    [[nodiscard]] std::string GetMountDescription(uint32 spellId) const;

private:
    MountVendor() = default;
    ~MountVendor() = default;
    MountVendor(MountVendor const&) = delete;
    MountVendor& operator=(MountVendor const&) = delete;

    // 只做"填菜单", 调用方负责发包。
    // ⚠️ 临界区只负责从 m_mounts 里**拷出可显示的 (spellId, 名字) 列表**, 真正的核心调用
    //    (AddGossipItemFor 会写 PlayerTalkClass) 放在锁外 —— 与 MIGRATION_PROGRESS.md §5.5
    //    的"临界区只做读改写 + 拷出决策"一致。
    void AddMountMenuItems(Player* player, bool flying) const;

    // 不加锁(只调不加锁的查询口 IsOnSale / SpellMgr 缓存)。
    void AddDetailMenuItems(Player* player, uint32 spellId) const;

    std::vector<MountVendorTemplate> m_mounts;                             // 旧全局 `MountVendorVec`
    std::unordered_map<ObjectGuid, MountTrialState> m_trials;              // 旧 Player 的 3 个试乘字段
    std::unordered_map<ObjectGuid, MountPurchaseState> m_pendingPurchases; // 旧 Player 的 2 个购买字段
    mutable std::mutex m_mutex;
};

#define sMountVendor MountVendor::instance()

#endif
