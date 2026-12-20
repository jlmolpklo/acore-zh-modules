#include "LuckDraw.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "GCAddon.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "Requirement.h"
#include "StringFormat.h"
#include "Switch.h"
#include "WorldSession.h"

// ==================================================================================================
// 幸运抽奖 (LuckDraw) —— B6 经济域, 序位 51
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/LuckDraw/{LuckDraw.h,LuckDraw.cpp}
//         + 核心 Player.cpp 的两段心跳 + Player.h 的 8 个字段
// 侵入面映射与设计说明见 LuckDraw.h。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 装载 `__抽奖`。调用点 = 旧 `DataLoader.cpp:253 sLuckDraw->Load()`。
//
// ⚠️ 旧核心是 `CONFIG_ZHCN_DB ? 中文 : 英文` 双分支, 线上跑在 `CONFIG_ZHCN_DB = true` 下
//    ⇒ 真实表名是 `__抽奖`(框架级前缀, 与 CONVENTIONS §1.2 一致)。与其它已迁模块同款:
//    **只按中文名读写**, 英文分支 `_luckdraw` 不迁移。
//
// ⚠️ 旧核心是 `do { ... } while (NextRow())` **遍历全表**(与序位 50 彩票的"只读第一行"相反,
//    见 MIGRATION_PROGRESS.md §11.4.1 判据 1) ⇒ 这里逐字保留遍历。
//    但旧核心用的是 `LuckDrawMap.insert(...)` ⇒ 同一 `物品ID` 配多行时**只有第一行生效**
//    (后续行被静默丢弃)。改成 `operator[]` 会改变中奖概率 ⇒ 逐字保留 `insert`。
// --------------------------------------------------------------------------------------------------
void LuckDraw::Load()
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_map.clear();

    QueryResult result = WorldDatabase.Query("SELECT 物品ID, 几率, 物品数量 FROM __抽奖");
    if (!result)
    {
        LOG_WARN("modules.mod-zh-economy", "LuckDraw: `__抽奖` 为空或未导入 —— 抽奖功能不可用");
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        // ⚠️ 新核心 `Field`(src/server/database/Database/Field.h) **已无** `GetUInt32()` /
        //    `GetFloat()` / `GetInt32()` 这类旧取值器, 只剩模板 `Get<T>()` ⇒ 逐列改写。
        //    ⚠️ 保持与旧核心**同符号性**: 第 3 列取 `Get<int32>()`(不是 uint32) ——
        //    `count < 0` 是"发奖并全服公告"的判据(见 SettleLocked)。
        //    MSVC 的 `C2737 itemId 必须初始化 const 对象` 是本行的**连带报错**
        //    (初始化式解析失败, 变量被当成未初始化), 改完自动消失。
        uint32 const itemId = fields[0].Get<uint32>();

        LuckDrawTemplate temp;
        temp.chance = fields[1].Get<float>();
        temp.count = fields[2].Get<int32>();

        m_map.insert(std::make_pair(itemId, temp));
    } while (result->NextRow());

    LOG_INFO("modules.mod-zh-economy", "LuckDraw: 已装载 {} 条抽奖配置", m_map.size());
}

// --------------------------------------------------------------------------------------------------
// 私有: 概率表查数量。未命中返回 1(旧核心 `GetCount` 的兜底值, 逐字保留)。
// --------------------------------------------------------------------------------------------------
int32 LuckDraw::GetCountLocked(uint32 itemId) const
{
    auto const itr = m_map.find(itemId);

    if (itr != m_map.end())
        return itr->second.count;

    return 1;
}

// --------------------------------------------------------------------------------------------------
// 私有: 按几率加权摇一次号(旧 `LuckDraw.cpp:84-110` 与 `:151-177` 的**同一段**代码)。
//
// 算法逐字保留: 拷进 vtMap -> 按几率升序 sort -> 求和 -> `frand(0, sum)` -> 累加命中。
// ⚠️ 旧核心的 sort 比较器写的是 `-> int` 且返回 `x.second < y.second`(bool)。这是笔误
//    (比较器应返回 bool), 但**行为等价**: `int` 会被隐式转回 `bool`, 且不构成 UB。
//    这里改成规范的 `bool` —— 属"可读性改写", 不改变任何取值路径, 也不改变结果
//    (`std::sort` 的比较器契约本就要求 bool, 旧的 int 返回值只可能是 0/1)。
// --------------------------------------------------------------------------------------------------
bool LuckDraw::RollItemLocked(uint32& itemId) const
{
    if (m_map.empty())
        return false;

    std::vector<std::pair<uint32, float>> vtMap;
    vtMap.reserve(m_map.size());

    for (auto const& [entry, temp] : m_map)
        vtMap.push_back(std::make_pair(entry, temp.chance));

    std::sort(vtMap.begin(), vtMap.end(),
        [](std::pair<uint32, float> const& x, std::pair<uint32, float> const& y) -> bool
        {
            return x.second < y.second;
        });

    float sum = 0.0f;
    for (auto const& entry : vtMap)
        sum += entry.second;

    float const roll = frand(0, sum);

    sum = 0.0f;
    for (auto const& entry : vtMap)
    {
        sum += entry.second;

        if (roll <= sum)
        {
            itemId = entry.first;
            return true;
        }
    }

    // 概率表非空时**不可达**: `sum` 累加到总和, 而 `roll ∈ [0, 总和]` ⇒ 最后一轮必命中。
    // 保留 return false 是为了覆盖"所有几率都为 0 且浮点舍入把 roll 顶到总和之外"的极端情形。
    return false;
}

// --------------------------------------------------------------------------------------------------
// 私有: 摇号 -> 发奖 -> 公告(旧 `Stop()` 与 `Rew()` 的公共部分, 见 LuckDraw.h 可维护性落点 (1))。
// --------------------------------------------------------------------------------------------------
bool LuckDraw::SettleLocked(Player* player, uint32& itemId, int32& count)
{
    if (!RollItemLocked(itemId))
        return false;

    count = GetCountLocked(itemId);

    uint32 const grantCount = uint32(std::abs(count));

    // ★ 已修复的旧核心缺陷 (b): 旧核心**不检查 `AddItem` 的返回值** ⇒ 背包满时物品**静默丢失**
    //   (玩家已经付掉需求, 客户端还照常播放中奖动画, 但什么都没拿到)。
    //   修法: 失败时给出明确提示 + 服务端日志, 并让调用方知道"这次没发出去"。
    //   ⚠️ 刻意**不**改成"邮寄"(`sCF->AddOrMailItem`) —— 那是发明行为, 超出"修缺陷"的范围。
    if (!player->AddItem(itemId, grantCount))
    {
        ChatHandler(player->GetSession()).SendNotification(
            std::string_view("背包空间不足，抽奖物品未能放入背包！"));

        LOG_WARN("modules.mod-zh-economy", "LuckDraw: 玩家 {} 抽中物品 {} x{} 但背包已满, 未能发放",
                 player->GetGUID().ToString(), itemId, grantCount);

        return false;
    }

    // 旧 `if (count < 0)`(LuckDraw.cpp:120-125 / :187-192): 负数 = 发奖**并全服公告**。
    if (count < 0)
    {
        sCF->BroadcastScreenMessage(Acore::StringFormat("[幸运抽奖]{}抽到了{} X {}",
            sCF->GetNameLink(player), sCF->GetItemLink(itemId), grantCount));
    }

    return true;
}

// --------------------------------------------------------------------------------------------------
// 私有: 统一的下行出口(旧核心三处硬编码 "GC_S_LUCKDRAW_V3")。
// --------------------------------------------------------------------------------------------------
void LuckDraw::SendV3Packet(Player* player, std::string const& payload) const
{
    sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW_V3", payload);
}

// --------------------------------------------------------------------------------------------------
// 私有: 旧 `LuckDraw::Stop()`(`LuckDraw.cpp:78-126`)。
// 调用方必须已持锁(见 LuckDraw.h)。
// --------------------------------------------------------------------------------------------------
void LuckDraw::StopLocked(Player* player)
{
    uint32 itemId = 0;
    int32 count = 0;

    SettleLocked(player, itemId, count);

    // ⚠️ 即使没摇中(概率表为空)也照旧发 `STOP#0` —— 逐字保留旧核心的协议形状。
    //    该分支在 `StartDraw` 的空表守卫之后**已不可达**。
    std::ostringstream oss;
    oss << "STOP#" << itemId;
    SendV3Packet(player, oss.str());
}

// --------------------------------------------------------------------------------------------------
// 私有: 旧 `LuckDraw::Rew()`(`LuckDraw.cpp:147-193`)。
// 调用方必须已持锁(见 LuckDraw.h)。
// --------------------------------------------------------------------------------------------------
void LuckDraw::RewLocked(Player* player, uint32 rewCount)
{
    uint32 itemId = 0;
    int32 count = 0;

    SettleLocked(player, itemId, count);

    // ⚠️ 这里下发的是**带符号**的 `count`(不是 `abs`), 与旧核心一致 —— 客户端靠符号区分
    //    "这次是否触发了全服公告"。逐字保留。
    std::ostringstream oss;
    oss << itemId << " " << count << " " << rewCount;
    sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW_REW", oss.str());
}

// --------------------------------------------------------------------------------------------------
// 旧 `LuckDraw::SendCheckInfo()`(`LuckDraw.cpp:41-60`)。无副作用, 不需要锁。
// 下发 "CHECK#0|1|2": 0 = 两个需求都不满足, 1 = 只能单抽, 2 = 可以十连。
// --------------------------------------------------------------------------------------------------
void LuckDraw::SendCheckInfo(Player* player)
{
    // 旧核心第 4 个参数传 `false`(= 不做提示)。逐字保留 —— 这里只是"探一下", 不能弹提示。
    bool const check1 = sReq->Check(player, uint32(atoi(sSwitch->GetFlagByIndex(ST_LUCKDRAW, 1).c_str())), 1, false);
    bool const check10 = sReq->Check(player, uint32(atoi(sSwitch->GetFlagByIndex(ST_LUCKDRAW, 2).c_str())), 1, false);

    std::ostringstream oss;
    oss << "CHECK#";

    if (check10)
        oss << "2";
    else if (check1)
        oss << "1";
    else
        oss << "0";

    SendV3Packet(player, oss.str());
}

// --------------------------------------------------------------------------------------------------
// 旧 `LuckDraw::OpenPanel()`(`LuckDraw.cpp:62-76`)。
// 下发 "SHOW#物品ID-图标-数量:..." 供客户端渲染抽奖面板。
// --------------------------------------------------------------------------------------------------
void LuckDraw::OpenPanel(Player* player)
{
    // ⚠️ [死代码] 旧核心在本函数开头还有一句
    //      `uint32 reqId = atoi(sSwitch->GetFlagByIndex(ST_LUCKDRAW, 1).c_str());`
    //    赋值后**从未被读取**(`SendCheckInfo` 内部自己再取一次同样的值) ⇒ 不迁移。
    //    留在新代码里会触发 `-Werror` 的 `-Wunused-but-set-variable`(硬错误)。

    SendCheckInfo(player);

    std::lock_guard<std::mutex> guard(m_mutex);

    std::ostringstream oss;
    oss << "SHOW#";

    for (auto const& [itemId, temp] : m_map)
    {
        // 旧核心这里调 `sTalisman->GetIcon(itemId)`(mod-zh-chars 域)。迁移后改为 base 的
        // 中立接缝 `sCF->GetItemInventoryIcon`, 兜底串仍是 "TALISMAN_DEFAULT"
        // ⇒ 与旧核心逐字等价, 且**零跨域 include**(见 CommonFunc.h 说明 (8))。
        oss << itemId << "-" << sCF->GetItemInventoryIcon(itemId, "TALISMAN_DEFAULT")
            << "-" << std::abs(temp.count) << ":";
    }

    SendV3Packet(player, oss.str());
}

// --------------------------------------------------------------------------------------------------
// 旧 `LuckDraw::SendData()`(`LuckDraw.cpp:128-140`)。注册到 `GCAddon::RegisterDataSender("LUCKDRAW")`。
// --------------------------------------------------------------------------------------------------
void LuckDraw::SendData(Player* player)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    std::ostringstream oss;

    for (auto const& [itemId, temp] : m_map)
    {
        // ⚠️ [死代码] 旧核心这里还有一次 `player->GetSession()->SendPacket(&pProto->queryData)`,
        //    **不迁移** —— 它本来就是**空操作**:
        //      * 旧核心 `ItemTemplate::queryData`(ItemTemplate.h:689, 注释 `// pussywizard`)
        //        在全仓**从未被填充**: 全量 grep `queryData` 只有 `QuestDef` 的赋值与
        //        `ItemHandler.cpp` 的**局部**同名变量, 没有任何一处给 `ItemTemplate::queryData` 写过数据;
        //      * 默认构造的 `WorldPacket` 是 `ByteBuffer(0)` + opcode 0 ⇒ `SendPacket` 发出的
        //        是 **0 字节**, 客户端收不到任何东西。
        //    ⇒ 旧核心这一行的实际效果 = 什么也没发。删掉它**行为零差异**。
        //
        //    新核心也没有 `ItemTemplate::queryData`(物品查询包由核心
        //    `ItemHandler.cpp:413 HandleItemQuerySingleOpcode` 按需构建, 无公开复用入口)。
        //    客户端需要物品信息时会自己发 `CMSG_ITEM_QUERY_SINGLE`, 由核心应答 ⇒ 功能不受影响。
        oss << itemId << "-" << temp.count << " ";
    }

    sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW", oss.str());
}

// --------------------------------------------------------------------------------------------------
// 旧 `LuckDraw::SendUpdateData()`(`LuckDraw.cpp:142-145`)。
// ⚠️ 旧核心发的载荷是**一个空格**(`" "`), 不是空串 —— 逐字保留。
// --------------------------------------------------------------------------------------------------
void LuckDraw::SendUpdateData(Player* player)
{
    sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW_UPDATE", " ");
}

// --------------------------------------------------------------------------------------------------
// 旧 `GCAddon.cpp:64-114` 的 `GC_C_LUCKDRAW_V3` 分支。
// `action` 只接受 1(单抽) / 10(十连), 其它一律忽略(旧 `if (action != 1 && action != 10) return true;`)。
// --------------------------------------------------------------------------------------------------
void LuckDraw::StartDraw(Player* player, uint32 action)
{
    if (action != 1 && action != 10)
        return;

    std::lock_guard<std::mutex> guard(m_mutex);

    // ★ 已修复的旧核心缺陷 (d): 旧核心**不判概率表是否为空** ⇒ 表为空时照样扣掉需求,
    //   然后走 `AddItem(0, n)`(新核心会打印"背包没有空间"并静默失败) ⇒ 玩家白花代价。
    //   修法: 空表直接不发车、**不扣费**并提示。
    if (m_map.empty())
    {
        LOG_WARN("modules.mod-zh-economy", "LuckDraw: 玩家 {} 尝试抽奖但配置表为空, 已拒绝",
                 player->GetGUID().ToString());
        ChatHandler(player->GetSession()).SendNotification(
            std::string_view("抽奖配置为空，请联系管理员！"));
        return;
    }

    // 旧核心: 参数位 1 = 单抽消耗, 参数位 2 = 十连消耗。
    uint32 const reqId = uint32(atoi(sSwitch->GetFlagByIndex(ST_LUCKDRAW, action == 1 ? 1 : 2).c_str()));

    if (!sReq->Check(player, reqId))
        return;

    LuckDrawState& state = m_states[player->GetGUID()];

    // 旧核心自带的重放守卫: `if (LuckDrawTotalCount == 0) { ... } else return true;`
    // —— 已有抽奖在进行时**不重复扣费**。逐字保留。
    if (state.totalCount != 0)
        return;

    state.totalCount = action;
    state.count = action;
    state.timer = 0;

    // ⚠️ 旧核心的扣费在**设状态之后**才做(Check -> 设状态 -> Des)。逐字保留这个顺序。
    sReq->Des(player, reqId);

    SendV3Packet(player, "START");
}

// --------------------------------------------------------------------------------------------------
// 旧 `GCAddon.cpp:183-211` 的 `GC_C_BUY_LUCKDRAW` 分支(十连 UI 动画)。
// --------------------------------------------------------------------------------------------------
void LuckDraw::StartUiDraw(Player* player, uint32 count)
{
    if (count != 1 && count != 10)
    {
        ChatHandler(player->GetSession()).SendNotification(std::string_view("错误的抽奖次数"));
        sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW_STOP", "");
        return;
    }

    std::lock_guard<std::mutex> guard(m_mutex);

    // 同 `StartDraw` 的缺陷 (d) 守卫: 空表不扣费。
    if (m_map.empty())
    {
        LOG_WARN("modules.mod-zh-economy", "LuckDraw: 玩家 {} 尝试 UI 抽奖但配置表为空, 已拒绝",
                 player->GetGUID().ToString());
        ChatHandler(player->GetSession()).SendNotification(
            std::string_view("抽奖配置为空，请联系管理员！"));
        sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW_STOP", "");
        return;
    }

    uint32 const reqId = uint32(atoi(sSwitch->GetFlagByIndex(ST_LUCKDRAW, count == 1 ? 1 : 2).c_str()));

    if (!sReq->Check(player, reqId))
    {
        // 旧核心的失败路径: 只发 STOP, **不提示**。逐字保留。
        sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW_STOP", "");
        return;
    }

    LuckDrawState& state = m_states[player->GetGUID()];

    // ★ 已修复的旧核心缺陷 (a): 旧核心**缺**"已有动画在跑"的守卫。
    //   对比另一条入口 `GC_C_LUCKDRAW_V3` 有 `if (LuckDrawTotalCount == 0)` 的守卫, 本入口没有。
    //   后果: 动画进行中重发本包(客户端重试 / 抓包重放)会
    //     ① **再扣一次费**, ② 把 `uiRewCount` 归零 ⇒ 已经发出的奖励计数丢失,
    //     ③ `uiUpdateTimer` 被重置为 100 ⇒ 刷新节奏错乱。
    //   净效果是"玩家付了两份钱、拿不到两份物品"的状态错乱(不是刷子漏洞, 但是真 bug)。
    //   修法: 动画进行中直接忽略本包(**不扣费**)。
    if (state.uiCount != 0)
        return;

    sReq->Des(player, reqId);

    state.uiCount = count;
    // ⚠️ 初值是 **100**(不是 0) —— 逐字保留: 它决定"下一次心跳就立刻推一格"。
    state.uiUpdateTimer = 100;
    state.uiRewCount = 0;
}

// --------------------------------------------------------------------------------------------------
// 心跳: 旧 `Player.cpp:2347-2376`(快速抽奖) + `Player.cpp:2378-2398`(十连 UI 动画)。
// 挂在 `PlayerScript::OnPlayerUpdate`(地图线程, 见 LuckDraw.h 的"锁的选型")。
// --------------------------------------------------------------------------------------------------
void LuckDraw::OnPlayerUpdate(Player* player, uint32 diff)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    // 用 `find` 而不是 `operator[]`: 绝大多数玩家没有抽奖状态, 不该为他们各插一个空状态
    // (旧核心是给**每个** Player 都塞 8 个字段, 迁移后按需创建)。
    auto const itr = m_states.find(player->GetGUID());
    if (itr == m_states.end())
        return;

    LuckDrawState& state = itr->second;

    // ---- 1) 快速抽奖: 1 秒一拍 ----
    if (state.totalCount > 0)
    {
        state.timer += diff;

        if (state.timer > 1000)
        {
            StopLocked(player);

            state.timer = 0;
            state.count--;

            if (state.count > 0)
                SendV3Packet(player, "START");

            if (state.count == 0)
            {
                // 十连才补保底物品(旧 `if (LuckDrawTotalCount == 10)`)。
                if (state.totalCount == 10)
                {
                    uint32 const itemId = uint32(atoi(sSwitch->GetFlagByIndex(ST_LUCKDRAW, 3).c_str()));

                    std::ostringstream oss;
                    oss << "MIDITEM#" << itemId << "#"
                        << sCF->GetItemInventoryIcon(itemId, "TALISMAN_DEFAULT");
                    SendV3Packet(player, oss.str());

                    // 同缺陷 (b): 保底物品的 `AddItem` 旧核心也不检查返回值。
                    if (!player->AddItem(itemId, 1))
                    {
                        ChatHandler(player->GetSession()).SendNotification(
                            std::string_view("背包空间不足，十连保底物品未能放入背包！"));

                        LOG_WARN("modules.mod-zh-economy",
                                 "LuckDraw: 玩家 {} 十连保底物品 {} 因背包已满未能发放",
                                 player->GetGUID().ToString(), itemId);
                    }
                }

                state.totalCount = 0;
                state.timer = 0;
            }
        }
    }

    // ---- 2) 十连 UI 动画: 100ms 推一格, 每 16 格(≈1.6 秒)真发一个奖 ----
    if (state.uiCount > 0)
    {
        state.uiUpdateTimer += diff;

        if (state.uiUpdateTimer > 100)
        {
            state.uiUpdateTimer = 0;
            state.uiUpdateCount++;
            SendUpdateData(player);
        }

        if (state.uiUpdateCount > 15)
        {
            state.uiUpdateCount = 0;
            state.uiRewCount++;
            RewLocked(player, state.uiRewCount);
            state.uiCount--;
        }

        if (state.uiCount == 0)
            sGCAddon->SendPacketTo(player, "GC_S_LUCKDRAW_STOP", "");
    }
}

// --------------------------------------------------------------------------------------------------
// 登出清理(旧核心不需要: 那 8 个字段是 Player 的成员, 随对象销毁)。
// 不清理会随在线人数**无限增长**(每个抽过奖的 guid 都留一行)。
// --------------------------------------------------------------------------------------------------
void LuckDraw::ClearPlayer(ObjectGuid guid)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_states.erase(guid);
}
