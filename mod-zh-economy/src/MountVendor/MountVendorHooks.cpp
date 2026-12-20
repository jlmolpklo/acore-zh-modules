// ==================================================================================================
// mod-zh-economy / B6 · 序位 54 MountVendor(坐骑商人) —— 脚本层
//
// 业务层在 `MountVendor.{h,cpp}`; 本文件只负责"旧核心侵入点 -> 新核心钩子"的接线。
//
// 旧核心侵入面 -> 新核心落点(逐条)
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                          | 新落点                              | 级别
//   ----------------------------------------------------|-------------------------------------|-----
//   `DataLoader.cpp LoadAll() -> sMountVendor->Load()`    | WorldScript::                       | (A)
//                                                       |   OnLoadCustomDatabaseTable         |
//   `DataLoader.cpp:281 OnAfterConfigLoad`               | WorldScript::                       | (A)★
//                                                       |   OnAfterConfigLoad(reload)         |
//   `MountVendorScript`(CreatureScript, gossip 全流程)    | CreatureScript("MountVendorScript") | (A)
//   `Player.cpp:2265-2274` 试乘 5 秒心跳                 | PlayerScript::OnPlayerUpdate        | (A)
//   `Player.cpp:891-895` 4 个字段置初值                  | 状态表 NSDMI(按需建, 无需初值钩子)    | (A)
//   `CommonFunc.cpp case 997`(假面板回执)                | 真实 gossip 两步确认(见下)           | (B)★
//   (旧核心无登出清理 —— 字段随 Player 销毁)              | PlayerScript::OnPlayerLogout        | (C)★
//
//   (A)  = 语义完全等价。
//   (A)★ = 同上, 但**只挂 `reload == true` 分支**(启动时 `OnAfterConfigLoad(false)`(World.cpp:297)
//          早于 `OnLoadCustomDatabaseTable`(:376), 不加守卫会白跑一次)。与经济域 49–53 统一形态。
//   (B)★ = **不可直接迁移**的一处, 详见下节。
//   (C) = 新架构**新增**的钩子: 旧核心那 4 个字段挂在 `Player` 上, 随对象销毁;
//         迁移后状态在本模块的 `unordered_map<ObjectGuid, ...>` 里, **必须**显式回收。
//
// --------------------------------------------------------------------------------------------------
// ★ 购买确认: 旧核心的"假面板 + menuId 997 分派"在新核心**不存在**, 必须改造
// --------------------------------------------------------------------------------------------------
//   旧核心 `case GOSSIP_SENDER_MAIN + 4` 做的是:
//       player->mountReqId = GetReqId(action);
//       player->mountSpellId = action;
//       sCF->SendAcceptOrCancel(player, 997, sReq->Notice(...));
//   回执由 `CommonFunc::DoAciotnAfterAccept` 的 `case 997` 接住 —— 那是旧核心对
//   `MiscHandler` 的**核心改动**。
//
//   新核心 `HandleGossipSelectOptionOpcode` 在任何脚本分派之前有三道硬校验:
//     a) `PlayerTalkClass->GetGossipMenu().GetItem(gossipListId)` 必须存在;
//     b) `GetSenderGUID()` 必须等于客户端上报的 guid;
//     c) guid 为玩家自身时, menuId 必须等于 `PlayerTalkClass` 记录中的 menuId。
//   假面板是**裸封包、从不写 PlayerTalkClass** ⇒ menuId=997 的回执**永远不会触发**。
//
//   ⇒ 迁移方案(与 mod-zh-items 的幻化 999 同款, 见 TransmogrificationItem.cpp):
//     改为在 NPC 自身的**真实 gossip 菜单**上做两步确认 —— 先存待确认状态, 再重建一个
//     带 `popupText` 的确认菜单, 玩家确认后由本文件的 `OnGossipSelect` 接住。
//     全程零核心改动, 且需求提示(`sReq->Notice`)与扣费(`sReq->Des`)语义逐字保留。
//
// --------------------------------------------------------------------------------------------------
// ⚠️⚠️ 最易踩的语义误读: 旧核心 `OnGossipSelect` 是 **`switch (sender)`** 分派,
//      而 `action` **恒为 `spellId`**(菜单项这样加: `ADD_GOSSIP_ITEM(icon, name,
//      GOSSIP_SENDER_MAIN, spellId)`)。把 sender 的偏移当成 action 去分派, 症状是
//      "所有菜单项都点不动"(每个分支都落空)。下面逐条按旧 `case` 复原。
//
// --------------------------------------------------------------------------------------------------
// enabledHooks 说明(红线, 见 ScriptLoader.cpp 头部)
// --------------------------------------------------------------------------------------------------
//   * `CreatureScript` 的第二参数是**脚本名**(不是 enabledHooks 集合)⇒ 无枚举可漏。
//     ⚠️ 但脚本名字符串 `"MountVendorScript"` 是**数据库 ↔ 代码的隐式契约**: 必须与线上
//        `creature_template`.`ScriptName` 逐字一致, 改名 = 静默解绑。
//   * 下面两个脚本类都**显式列出**了用到的钩子 ⇒ 必须列全, 漏一个 = 该钩子静默失效
//     (无编译错误、无运行时报错、行为全无)。
//     ⚠️ 尤其别漏 `PLAYERHOOK_ON_UPDATE` —— 漏了它试乘的 5 秒计时永远不走,
//        坐骑光环会**永久留在玩家身上**。
// ==================================================================================================

#include "MountVendor.h"

#include "Creature.h"
#include "Player.h"
#include "ScriptedGossip.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `MountVendorScript`(MountVendor.cpp:30-272) —— gossip 全流程。
class ZhEconomyMountVendorScript : public CreatureScript
{
public:
    ZhEconomyMountVendorScript() : CreatureScript("MountVendorScript") { }

    // 旧 `OnGossipHello`(MountVendor.cpp:36-43)。
    bool OnGossipHello(Player* player, Creature* creature) override
    {
        ClearGossipMenuFor(player);
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "陆地坐骑", MOUNT_SENDER_LAND_LIST, GOSSIP_ACTION_INFO_DEF);
        AddGossipItemFor(player, GOSSIP_ICON_CHAT, "飞行坐骑", MOUNT_SENDER_FLY_LIST, GOSSIP_ACTION_INFO_DEF);
        SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
        return true;
    }

    bool OnGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action) override
    {
        // 旧 `OnGossipSelect` 开头两行:
        //     player->PlayerTalkClass->ClearMenus();
        //     player->mountReqId = 0;
        // 即"每次选菜单都清空待购买状态, 只有'购买'那一次会重新写入"。
        // ⚠️ 确认/取消两项正是要读这份状态, 故必须排除在外 —— 否则待确认状态会被自己清掉。
        // (旧核心这两项不存在, 是本次新增的接口, 故这里是新架构的适配点。)
        if (sender != MOUNT_SENDER_CONFIRM && sender != MOUNT_SENDER_CANCEL)
            sMountVendor->CancelPurchase(player->GetGUID());

        switch (sender)
        {
            // 旧 `case GOSSIP_SENDER_MAIN`(MountVendor.cpp:51-57): 点列表里的坐骑 ——
            // **只发详情菜单**(查看/购买/返回), 不试乘。
            case MOUNT_SENDER_DETAIL:
                sMountVendor->ShowMountDetails(player, creature, action);
                break;

            // 旧 `case GOSSIP_SENDER_MAIN + 1`(MountVendor.cpp:58-61): 陆地坐骑列表。
            case MOUNT_SENDER_LAND_LIST:
                sMountVendor->ShowMountList(player, false);
                SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
                break;

            // 旧 `case GOSSIP_SENDER_MAIN + 2`(MountVendor.cpp:62-65): 飞行坐骑列表。
            case MOUNT_SENDER_FLY_LIST:
                sMountVendor->ShowMountList(player, true);
                SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
                break;

            // 旧 `case GOSSIP_SENDER_MAIN + 3`(MountVendor.cpp:66-90): 查看 —— 详情菜单 + 试乘。
            case MOUNT_SENDER_VIEW:
                sMountVendor->ShowMountDetails(player, creature, action);
                sMountVendor->StartTrial(player, action);
                break;

            // 旧 `case GOSSIP_SENDER_MAIN + 4`(MountVendor.cpp:91-98): 购买(改造见文件头 (B)★)。
            case MOUNT_SENDER_BUY:
                sMountVendor->PreparePurchase(player, creature, action);
                break;

            // 旧 `case GOSSIP_SENDER_MAIN + 5`(MountVendor.cpp:99-113): 返回。
            // ⚠️ 逐字保留"按该坐骑是不是飞行坐骑决定回哪个列表"的判据(不是"记住上次从哪来")。
            case MOUNT_SENDER_RETURN:
                sMountVendor->ShowMountList(player, sMountVendor->IsFlyingMount(action));
                SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
                break;

            // 新架构新增: 确认购买(对应旧 `case 997` 的回执)。
            case MOUNT_SENDER_CONFIRM:
                CloseGossipMenuFor(player);
                return sMountVendor->CompletePurchase(player);

            // 新架构新增: 取消购买。旧核心没有这个入口(点假面板的"取消"不产生回执),
            // 这里补一个显式出口, 保证待确认状态能被玩家主动丢弃。
            case MOUNT_SENDER_CANCEL:
                sMountVendor->CancelPurchase(player->GetGUID());
                ClearGossipMenuFor(player);
                CloseGossipMenuFor(player);
                break;

            default:
                break;
        }

        // 旧核心 `OnGossipSelect` 末尾无条件 `return true`(表示"已处理")⇒ 逐字保留。
        return true;
    }
};

// 旧 `Player.cpp:2265-2274` 的试乘心跳(挂在 `PlayerScript::OnPlayerUpdate`, **地图线程**)
// + `Player.cpp:891-895` 的字段置初值(由状态表的 NSDMI 覆盖, 无需专门钩子)。
class ZhEconomyMountVendorPlayerScript : public PlayerScript
{
public:
    ZhEconomyMountVendorPlayerScript() : PlayerScript("ZhEconomyMountVendorPlayerScript", {
        PLAYERHOOK_ON_UPDATE,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerUpdate(Player* player, uint32 p_time) override
    {
        sMountVendor->UpdateTrial(player, p_time);
    }

    // 旧核心不需要这一步(那 4 个字段是 Player 的成员, 随对象销毁);
    // 迁移后状态在本模块的 map 里 ⇒ 必须显式回收, 否则悬空键 + 内存泄漏。
    void OnPlayerLogout(Player* player) override
    {
        sMountVendor->ClearPlayer(player->GetGUID());
    }
};

// 旧 `DataLoader.cpp LoadAll() -> sMountVendor->Load()` + `DataLoaderWorldScript::OnAfterConfigLoad`。
class ZhEconomyMountVendorWorldScript : public WorldScript
{
public:
    ZhEconomyMountVendorWorldScript() : WorldScript("ZhEconomyMountVendorWorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    // ⚠️ **启动**必须挂 `OnLoadCustomDatabaseTable` 而不是更早的 `OnAfterConfigLoad`: 本函数读
    //    世界库 `_坐骑_预览与售卖`。与经济域 49–53 同款(时机表: World.cpp:376)。
    void OnLoadCustomDatabaseTable() override
    {
        sMountVendor->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(World.cpp:297, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(:376), 不加守卫会把整表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sMountVendor->Load();
    }
};
} // namespace

void AddSC_zh_economy_mountvendor()
{
    new ZhEconomyMountVendorScript();
    new ZhEconomyMountVendorPlayerScript();
    new ZhEconomyMountVendorWorldScript();
}
