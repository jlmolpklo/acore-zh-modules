#ifndef MODZH_ECONOMY_GIFT_H__
#define MODZH_ECONOMY_GIFT_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

// ==================================================================================================
// 上线奖励与提示 (Gift) —— B6 经济域, 序位 52
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/Gift/ (Gift.h 20 + Gift.cpp 36 = 56 活行)
//             外加**核心文件里的心跳**与 3 个 Player 字段(见下"侵入面")
//
// 玩法: 玩家**本次上线时长**越过配置的秒数门槛, 就自动发一份"奖励模板"(framework 的
//   `sRew->Rew`), 并弹一个提示面板。配置表 = 世界库 `__上线奖励与提示`
//   (上线时长[秒] / 奖励模板ID / 弹窗提示文本)。
//
//   * 每 1 秒检查一次(旧 `GiftCheckTimer > IN_MILLISECONDS`);
//   * 命中后 **`break`** ⇒ 一次心跳**最多发一份**, 其余门槛留到下一秒继续;
//   * 已发过的门槛记进"本次会话已领"列表 ⇒ 本次会话内不重复发;
//   * 该列表 **不落库**、在登录时清空 ⇒ **每次上线重新领一遍**(设计如此, 不是缺陷)。
//
// --------------------------------------------------------------------------------------------------
// 旧核心侵入面 (3 处 + 1 个装载点) -> 新架构落点
// --------------------------------------------------------------------------------------------------
//   1) Player.h:1467-1470  3 个字段(loginTime / GiftCheckTimer / GiftTimeVec)
//                          -> 本模块自管 `std::unordered_map<ObjectGuid, GiftState>`,
//                             登出 erase, 不存裸指针(见 MIGRATION_PROGRESS.md §5.5)
//   2) Player.cpp:838      构造函数置初值(loginTime = getMSTime() / GiftCheckTimer = 0 /
//                          GiftTimeVec.clear())
//                          -> GiftState 的 NSDMI + `OnPlayerLogin` 里记录 loginMs(等价)
//   3) Player.cpp:2289-2294 心跳(累计 1 秒 -> sGift->Check)  -> PlayerScript::OnPlayerUpdate
//   +) DataLoader.cpp:245  `sGift->Load()`                   -> WorldScript::OnLoadCustomDatabaseTable
//
// --------------------------------------------------------------------------------------------------
// ★ 弹窗 (menuId 1022) 是**纯展示**, 不是"假面板" —— 迁移时不需要一次性令牌
// --------------------------------------------------------------------------------------------------
//   旧核心 `Gift.cpp:41` 用 `sCF->SendAcceptOrCancel(player, 1022, notice)` 弹一个提示面板。
//   按 MIGRATION_PROGRESS.md §5.6 的"假面板三问"逐条核对:
//     ① 留痕了吗   —— 留了(面板正文就是配置的 `弹窗提示文本`)。
//     ② 消费了吗   —— **没有任何消费方, 而且旧核心也没有**: 旧核心的
//                     `CommonFunc::DoAciotnAfterAccept()`(CommonFunc.cpp:161-218)只有
//                     994/995/996/997/999 五个 case, **没有 1022** ⇒ `default: return false`。
//                     另外两个抢先分派点也不可能命中 1022:
//                       `Recruit::RecruitAcceptOrCancel` 只认 `RECRUIT_MENU_ID = 8000`;
//                       `Event::AcceptInvitation` 有 `if (menuId < 1000000) return false`。
//                     此后核心继续走 GUID 校验: guid 是玩家自己 ⇒ 要求
//                     `menuId == PlayerTalkClass->GetGossipMenu().GetMenuId()`,
//                     而假面板是**裸封包、从不写 PlayerTalkClass** ⇒ 必然 return。
//                     ⇒ **旧核心点这个面板 = 什么都不发生**。
//     ③ 重放会重复副作用吗 —— 不会: 面板本身无副作用, 发奖在 `CheckLocked()` 里且被
//                     "已领门槛"列表挡住。
//   ⇒ 结论: **直接沿用 `sCF->SendAcceptOrCancel` 即行为等价**, 既不补令牌也不改成真 gossip
//      菜单(与序位 37 招募 / 幻化 999 不同 —— 那两处的回执**本来就有真动作**, 必须改)。
//
// --------------------------------------------------------------------------------------------------
// ★ 与序位 51 LuckDraw 的**关键差异**: 状态对**每个**在线玩家都存在
// --------------------------------------------------------------------------------------------------
//   LuckDraw 用 `find` 避免为无关玩家插空状态; Gift **不能**这么做 —— 每个在线玩家都要计时。
//   因此 `OnPlayerUpdate` 走的是 `m_states[guid]`(按需创建), 上界 = 当前在线人数。
//   ⚠️ 因此 `OnPlayerLogout` 的清理是**必需**的(旧核心的 3 个字段随 Player 对象销毁, 不需要);
//      不清理会随"累计上线过的人数"无限增长。
//
// --------------------------------------------------------------------------------------------------
// 锁的选型 (判据: 数"加锁方法 -> 另一个加锁方法"的边, 见 MIGRATION_PROGRESS.md §5.5)
// --------------------------------------------------------------------------------------------------
//   与序位 51 同款场景 —— 状态**确实会被两个线程触碰**, 必须加锁:
//     * `OnPlayerUpdate` <- `Map::Update()` 的 **地图线程**(`Map.cpp:451/486` -> `Player::Update`);
//     * `OnPlayerLogin` / `ClearPlayer` <- `WorldSession::HandlePlayerLogin` / 登出,
//       在 `WorldSession::Update` 的 **世界会话线程**。
//   ⇒ 两个线程并发访问同一张 map, 不加锁 = `unordered_map` 扩容期读取 = 崩溃。
//
//   选 `std::mutex`(不是 `recursive_mutex`)的依据 —— **0 条边**:
//     公共方法一律"先加锁, 再调**不加锁**的私有实现", 私有实现以 `Locked` 结尾。
//   ⚠️ 这条判据是**设计约束**: 以后往公共方法里加代码时, 只能调 `*Locked` 私有实现,
//      不能调另一个公共方法 —— 否则就会死锁(`std::mutex` 不可重入)。
// ==================================================================================================

// 旧核心 `GiftTemplate`(Gift.h:1-6) —— 字段与语义逐字保留。
struct GiftTemplate
{
    uint32      time{0};    // `上线时长`: 秒。判据是 **严格大于**(见 Gift.cpp::CheckLocked)
    uint32      rewId{0};   // `奖励模板ID`: framework 的 `_模板_奖励`
    std::string notice;     // `弹窗提示文本`: 为空则不弹窗(只发奖)
};

// 旧核心挂在 `Player` 上的 3 个字段(Player.h:1467-1470)。
// 全部是**本次会话**状态, 登录时归零、登出时随状态一起丢弃。
struct GiftState
{
    uint32              loginMs{0};       // 旧 Player::loginTime(= 登录时的 getMSTime())
    uint32              checkTimer{0};    // 旧 Player::GiftCheckTimer(1 秒节流用)
    std::vector<uint32> claimedTimes;     // 旧 Player::GiftTimeVec(本次会话已领过的 `上线时长` 门槛)
};

class Gift
{
public:
    static Gift* instance()
    {
        static Gift instance;
        return &instance;
    }

    // 装载 `__上线奖励与提示`(世界库)。旧核心是 do/while **遍历全表**。
    void Load();

    // ---- 生命周期 ----
    // 登录: 记录本次会话的起点(等价于旧核心在 `Player::Player` 构造函数里 `loginTime = getMSTime()`)。
    void OnPlayerLogin(Player* player);

    // ---- 心跳(PlayerScript::OnPlayerUpdate) ----
    // 内含 1 秒节流; 节流到点才真正检查一次。
    void OnPlayerUpdate(Player* player, uint32 diff);

    // 登出: 丢弃该玩家的全部状态(旧核心不需要 —— 那 3 个字段是 Player 的成员)。
    void ClearPlayer(ObjectGuid guid);

private:
    Gift() = default;
    ~Gift() = default;
    Gift(Gift const&) = delete;
    Gift& operator=(Gift const&) = delete;

    // ---- 以下均为"调用方已持锁"的私有实现(见文件上方"锁的选型")----

    // 旧核心 `Gift::Check(Player*)`(Gift.cpp:32-45) 的逐字等价实现, 只是把
    // "读 `player` 上的 3 个字段"改成"读模块自管的 `state`"。
    // ⚠️ 含那个**刻意的 `break`**: 一次心跳最多发一份。
    void CheckLocked(Player* player, GiftState& state);

    std::vector<GiftTemplate> m_vec;                       // 旧全局 `GiftVec`
    std::unordered_map<ObjectGuid, GiftState> m_states;    // 旧 Player 的 3 个字段
    mutable std::mutex m_mutex;
};

#define sGift Gift::instance()

#endif
