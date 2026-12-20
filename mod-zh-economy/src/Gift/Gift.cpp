#include "Gift.h"

#include <algorithm>
#include <vector>

#include "Common.h"      // IN_MILLISECONDS
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Reward.h"
#include "Timer.h"

// ==================================================================================================
// 上线奖励与提示 (Gift) —— B6 经济域, 序位 52
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/Gift/{Gift.h,Gift.cpp}
//         + 核心 Player.cpp:2289-2294 的心跳 + Player.h:1467-1470 的 3 个字段
// 侵入面映射、"弹窗 1022 是纯展示"的核对、锁的选型见 Gift.h。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 装载 `__上线奖励与提示`。调用点 = 旧 `DataLoader.cpp:245 sGift->Load()`。
//
// ⚠️ 旧核心是 `CONFIG_ZHCN_DB ? 中文 : 英文` 双分支(Gift.cpp:11-15):
//       中文 `SELECT 上线时长,奖励模板ID,弹窗提示文本 from __上线奖励与提示`
//       英文 `SELECT time,rewId,notice from _gift`
//    线上跑在 `CONFIG_ZHCN_DB = true` 下 ⇒ 真实表名是 `__上线奖励与提示`
//    (框架级 `__` 前缀, 见 CONVENTIONS.md §1.1)。与其它已迁模块同款:
//    **只按中文名读写**, 英文分支 `_gift` 不迁移。
//
// ⚠️ 旧核心是 `do { ... } while (NextRow())` **遍历全表**(与序位 50 彩票的"只读第一行"相反,
//    见 MIGRATION_PROGRESS.md §11.4.1 判据 1) ⇒ 这里逐字保留遍历。
//
// ⚠️ 旧核心是 `GiftVec.push_back(...)` —— **保留重复行**(与序位 51 的 `insert` 相反)。
//    重复行的实际效果: 同一 `上线时长` 的第二行永远不会被消费, 因为第一行命中后
//    已把该 `上线时长` 记进"本次会话已领"列表 ⇒ 逐字保留 `push_back`, 也就保住了该行为。
// --------------------------------------------------------------------------------------------------
void Gift::Load()
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_vec.clear();

    QueryResult result = WorldDatabase.Query("SELECT 上线时长, 奖励模板ID, 弹窗提示文本 FROM __上线奖励与提示");
    if (!result)
    {
        LOG_WARN("modules.mod-zh-economy", "Gift: `__上线奖励与提示` 为空或未导入 —— 上线奖励功能不可用");
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        // ⚠️ 新核心 `Field`(src/server/database/Database/Field.h) **已无** `GetUInt32()` /
        //    `GetString()` 这类旧取值器, 只剩模板 `Get<T>()` ⇒ 旧核心的
        //    `fields[0].GetUInt32()` 要写成 `fields[0].Get<uint32>()`。
        //    列↔类型对应见 Field.h 的文件头表格: INT -> Get<int32>/Get<uint32>,
        //    TEXT -> Get<std::string>。与其它已迁模块(chars/items)同款写法。
        GiftTemplate temp;
        temp.time   = fields[0].Get<uint32>();
        temp.rewId  = fields[1].Get<uint32>();
        temp.notice = fields[2].Get<std::string>();

        m_vec.push_back(temp);
    } while (result->NextRow());

    LOG_INFO("modules.mod-zh-economy", "Gift: 已装载 {} 条上线奖励配置", m_vec.size());
}

// --------------------------------------------------------------------------------------------------
// 登录: 记录本次会话的起点。
//
// 旧核心在 `Player::Player` 构造函数里做 `loginTime = getMSTime()`(Player.cpp:838),
// 新核心没有等价字段 ⇒ 挂 `PlayerScript::OnPlayerLogin`(CharacterHandler.cpp:1121,
// 登录处理末尾)。两者的差别只是"登录处理耗时"(通常 < 1 秒), 而门槛单位是**秒**
// ⇒ 影响面 = 门槛边界最多晚 1 秒触发。
//
// 同时 `GiftCheckTimer = 0` / `GiftTimeVec.clear()` 在旧核心也发生在构造函数里
// ⇒ 这里由 `GiftState` 的 NSDMI + 覆盖式赋值一次做完。
// --------------------------------------------------------------------------------------------------
void Gift::OnPlayerLogin(Player* player)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    GiftState& state = m_states[player->GetGUID()];

    state.loginMs = getMSTime();
    state.checkTimer = 0;
    state.claimedTimes.clear();
}

// --------------------------------------------------------------------------------------------------
// 心跳: 旧 `Player.cpp:2289-2294`。
//
//      GiftCheckTimer += p_time;
//      if (GiftCheckTimer > IN_MILLISECONDS)
//      {
//          GiftCheckTimer = 0;
//          sGift->Check(this);
//      }
//
// 挂在 `PlayerScript::OnPlayerUpdate`(地图线程, 见 Gift.h 的"锁的选型")。
//
// ⚠️ 与序位 51 LuckDraw 的 `find` **不同**: 上线奖励要给**每个**在线玩家计时,
//    因此这里用 `operator[]` 按需创建。上界 = 当前在线人数, 由 `OnPlayerLogout` 回收。
// --------------------------------------------------------------------------------------------------
void Gift::OnPlayerUpdate(Player* player, uint32 diff)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    GiftState& state = m_states[player->GetGUID()];

    state.checkTimer += diff;

    // 逐字保留 `>`(不是 `>=`): 累计**超过** 1 秒才检查一次。
    if (state.checkTimer > IN_MILLISECONDS)
    {
        state.checkTimer = 0;
        CheckLocked(player, state);
    }
}

// --------------------------------------------------------------------------------------------------
// 旧 `Gift::Check(Player*)`(Gift.cpp:32-45) 的逐字等价实现。
//
// 旧代码(单行条件, 这里为可读性拆成两行, 判据完全一致):
//      for (itr = GiftVec.begin(); itr != GiftVec.end(); ++itr)
//          if (player->GetGiftTime() / IN_MILLISECONDS > itr->time &&
//              (std::find(player->GiftTimeVec.begin(), player->GiftTimeVec.end(), itr->time)
//                   == player->GiftTimeVec.end()))
//          {
//              player->GiftTimeVec.push_back(itr->time);
//              sRew->Rew(player, itr->rewId);
//              if (!itr->notice.empty())
//                  sCF->SendAcceptOrCancel(player, 1022, itr->notice);
//              break;                      // ★ 一次心跳最多发一份
//          }
//
// `GetGiftTime()` 是 `getMSTime() - loginTime`(Player.h:1468) ⇒ 在线**毫秒**数;
// 除以 `IN_MILLISECONDS` 后是**整秒**(整数除法, 逐字保留)。
//
// 三处逐字保留的细节, 改动任意一处都会改变线上行为:
//   ① 比较是 **`>`** 而不是 `>=` ⇒ 门槛 60 表示"第 61 秒"才发;
//   ② `push_back` 在 `sRew->Rew` **之前** ⇒ 即使发奖过程抛错/失败, 该门槛也不会重发;
//   ③ **`break`** ⇒ 一次心跳只处理**第一个**命中的门槛, 其余等下一秒。
// --------------------------------------------------------------------------------------------------
void Gift::CheckLocked(Player* player, GiftState& state)
{
    uint32 const onlineSeconds = (getMSTime() - state.loginMs) / IN_MILLISECONDS;

    for (GiftTemplate const& temp : m_vec)
    {
        bool const reached = onlineSeconds > temp.time;
        bool const firstTime = std::find(state.claimedTimes.begin(), state.claimedTimes.end(), temp.time)
                                   == state.claimedTimes.end();

        if (!reached || !firstTime)
            continue;

        state.claimedTimes.push_back(temp.time);

        sRew->Rew(player, temp.rewId);

        // 提示文本为空 ⇒ 只发奖、不弹窗(旧 `if (!itr->notice.empty())`)。
        // 弹窗是**纯展示**(见 Gift.h 的"假面板三问"核对), 不需要一次性令牌。
        if (!temp.notice.empty())
            sCF->SendAcceptOrCancel(player, 1022, temp.notice);

        break;
    }
}

// --------------------------------------------------------------------------------------------------
// 登出清理(旧核心不需要: 那 3 个字段是 Player 的成员, 随对象销毁)。
//
// ⚠️ 本序位**必须**清理: 与序位 51 不同, 这里给**每个**在线玩家都建了状态
//    (见 `OnPlayerUpdate`), 不清理会随"累计上线过的人数"无限增长。
// --------------------------------------------------------------------------------------------------
void Gift::ClearPlayer(ObjectGuid guid)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_states.erase(guid);
}
