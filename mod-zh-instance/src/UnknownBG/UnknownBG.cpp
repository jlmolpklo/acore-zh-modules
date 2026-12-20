// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-2 UnknownBG(死亡寻宝 / 大逃杀) —— 业务层
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/UnknownBG/UnknownBG.cpp(400 行)
//             实测活行 294(去掉 `#pragma execution_character_set` 与注释后的非空行)。
// 逐字复刻范围: `UkBG` 单例的全部方法 + 旧文件级全局量收编(见下)。
//              `UkBGPlayer` 的 4 个钩子与 `UkBGTriggerAI` 落在 UnknownBGHooks.cpp。
//
// --------------------------------------------------------------------------------------------------
// ★★ 本组件在旧核心里"从未被启用过" —— 完整证明见 UnknownBG.h 文件头。
//    一句话结论: 唯一开关 `sUkBG->Start()` 的唯一调用点(`CustomEvent.cpp:648`)本身是注释,
//    而 `CustomEvent.cpp` 是整文件被注释掉的废弃版本 ⇒ `_active` 恒 false ⇒ `_vec` 恒空
//    ⇒ 本文件的每一个方法在线上**都没有可观测调用**。
//    ⇒ 迁移策略 = 逐字保留全部业务代码(便于将来"运营想开启"时直接可用), 并把这个结论
//      写进 features.txt 的 [已知差异]。
//
// --------------------------------------------------------------------------------------------------
// 旧核心的 3 个文件级全局量 → 收进单例成员(理由见 .h 文件头)
//   `std::vector<UkBGTemplate> UkBGVec` → `_vec`
//   `uint32 UKBG_KILLEDSEQUENCE`        → `_killedSequence`
//   `float  UKBG_R`                     → `_r`(对外 `GetR()` / `SetR()`)
//   三者的全部引用点都在 `UnknownBG.cpp` / `UnknownBG.h` 内(已 grep 确认), 收进成员不会漏改。
//
// --------------------------------------------------------------------------------------------------
// 旧核心全局工具 `sWorld->SendScreenMessage(std::string)` 的等价物
//   旧 `World::SendScreenMessage` 是**改过核心**才有的方法, 新核心不存在。等价写法见下面的
//   `BroadcastScreenMessage()` —— 与 47a 的 `CustomEvent::BroadcastScreenMessage`、
//   mod-zh-chars 的 Reincarnation 是同一份"旧核心全局工具的等价物", **不是**跨模块业务接缝
//   (见 CustomEvent.cpp:2140-2141 的既有说明), 因此这里也复刻一份而不是跨组件调用。
//
// --------------------------------------------------------------------------------------------------
// ★ 与本序位其它组件的**注册顺序**约束(见 ScriptLoader.cpp / UnknownBGHooks.cpp)
//   旧核心 `Player::RepopAtGraveyard` 的插入顺序是:
//       `sEvent->DiedTele(this)`(旧 :6208) → `sInstanceDieTele->Tele(this)`(旧 :6211)
//       → UkBG 分支(旧 :6214)
//   三者在新架构里**都**落在 `PLAYERHOOK_CAN_REPOP_AT_GRAVEYARD` 上, 而它是布尔否决型
//   (`CALL_ENABLED_BOOLEAN_HOOKS` = "先注册者胜", ScriptMgrMacros.h:76-80) ⇒
//   `AddSC_zh_instance_unknownbg()` 必须排在 customevent / instancedietele **之后**。
// ==================================================================================================

#include "UnknownBG.h"

#include <cmath>
#include <sstream>
#include <string>
#include <vector>

#include "Chat.h"
#include "CommonFunc.h"
#include "Creature.h"
#include "Object.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "Random.h"
#include "Reward.h"
#include "Unit.h"
#include "WorldPacket.h"
#include "WorldSessionMgr.h"

// 复用 47a 落在 CustomEvent.h 里的 `UKBG_EVENT_ID` / `UKBG_LENGTH` / `UKBG_H_REWID` /
// `UKBG_M_REWID` / `UKBG_L_REWID`(逐字取自旧 `Event.h:10-27`), 本组件不重复定义。
#include "../CustomEvent/CustomEvent.h"

namespace
{
    // ----------------------------------------------------------------------------------------------
    // 旧 `World::SendScreenMessage(std::string)`(旧核心自加方法) —— 全服中央刷屏
    //
    // 等价复刻: 组一个 `CHAT_MSG_RAID_BOSS_EMOTE / LANG_UNIVERSAL` 的聊天包, 空发送者, 全服广播。
    // (与 47a 的 `CustomEvent::BroadcastScreenMessage` 逐字同款; 见文件头"旧核心全局工具"节。)
    // ----------------------------------------------------------------------------------------------
    void BroadcastScreenMessage(std::string const& text)
    {
        if (text.empty())
            return;

        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_RAID_BOSS_EMOTE, LANG_UNIVERSAL,
                                     static_cast<WorldObject const*>(nullptr),
                                     static_cast<WorldObject const*>(nullptr), text);
        sWorldSessionMgr->SendGlobalMessage(&data);
    }
}

// ==================================================================================================
// 旧 `UkBG::Start()`(旧 UnknownBG.cpp:11-16)
// --------------------------------------------------------------------------------------------------
// ⚠️ 旧核心**没有**调用点(见文件头) ⇒ 逐字保留, 且注意它与 `Stop()` 的一个不对称:
//      `Start()` 会 `_active = true`, `Stop()` **不会**把它置回 false
//      (`_active = false` 只出现在 `CheckDone()` 里)。这是旧核心的原始写法, 逐字保留 ——
//      因为一旦将来真的启用, 这个不对称会直接决定"Stop 之后还能不能报名", 属于**行为**而非笔误。
// ==================================================================================================
void UkBG::Start()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    _killedSequence = 0;
    _vec.clear();
    _active = true;
}

// ==================================================================================================
// 旧 `UkBG::Stop()`(旧 UnknownBG.cpp:18-22)
// ==================================================================================================
void UkBG::Stop()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    _killedSequence = 0;
    _vec.clear();
}

bool UkBG::IsActive() const
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    return _active;
}

// ==================================================================================================
// 旧 `UkBG::RandPos(float&, float&, float, float, float)`(旧 UnknownBG.cpp:24-30)
//
// ⚠️ 逐字保留旧核心的"极坐标撒点": `i = urand(0, 100)`(含两端 ⇒ 101 个取值), 角度 = 2π·i/100
//    ⇒ i = 100 时角度为 2π, 与 i = 0 重合。半径 `frand(0, r)` 是**均匀分布**(不是面积均匀)。
//    两者都是旧核心的原始行为(纯外观, 不影响任何判定), 不修。
// ==================================================================================================
void UkBG::RandPos(float& x1, float& y1, float x, float y, float r)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    uint32 i = urand(0, 100);
    float R = frand(0, r);
    x1 = x + R * std::cos(2 * M_PI * i / 100);
    y1 = y + R * std::sin(2 * M_PI * i / 100);
}

// ==================================================================================================
// 旧 `UkBG::AddPlayer(Player*)`(旧 UnknownBG.cpp:32-57)
//
// 落点: `CustomEvent::AcceptInvitation()` 的 `UKBG_EVENT_ID` 分支(47a 留的 [47b 待接] 标记,
//       本次已回填; ⚠️ 旧值 `UKBG_EVENT_ID == 0` ⇒ 线上不可达, 见 CustomEvent.cpp 该处注释)。
//
// ⚠️ 三处 `player->GetSession()->SendNotification(char const*)` 必须显式传 `std::string_view`:
//    否则会命中 `ChatHandler::SendNotification(char const* fmt, Args&&...)` 变参重载
//    (Chat.h:60), 把文案当格式串解析 —— 与 47a / 47b-1 记下的是同一个坑。
// ==================================================================================================
void UkBG::AddPlayer(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (!_active)
    {
        ChatHandler(player->GetSession()).SendNotification(std::string_view("[死亡寻宝]已经结束！"));
        return;
    }

    if (InUkBG(player))
    {
        ChatHandler(player->GetSession()).SendNotification(std::string_view("不能重复参与[死亡寻宝]！"));
        return;
    }

    UkBGTemplate temp;
    temp.guid = player->GetGUID();
    temp.killCount = 0;
    temp.killedSequence = 0;

    _vec.push_back(temp);

    float x1;
    float y1;
    RandPos(x1, y1, _x, _y, 300);

    player->TeleportTo(_map, x1, y1, 50, 0);
    player->CastSpell(player, 79404);
}

// ==================================================================================================
// 旧 `UkBG::RemovePlayer(Player*)`(旧 UnknownBG.cpp:59-81)
//
// 落点: `UkBGPlayer::OnLogout`(旧 :220)与 `UkBGPlayer::OnUpdateZone`(旧 :228)。
//
// ⚠️ 旧核心那句 `sWorld->SendScreenMessage(oss.str().c_str())` 是"全服中央刷屏"(见文件头),
//    不是发给参与者的 —— 不要与 `CustomEvent::SendScreenMessage`(只发活动参与者)混用。
// ==================================================================================================
void UkBG::RemovePlayer(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    uint32 totalCount = uint32(_vec.size());

    for (std::vector<UkBGTemplate>::iterator itr = _vec.begin(); itr != _vec.end(); itr++)
        if (player->GetGUID() == itr->guid)
        {
            // 已经在"死亡寻宝"里死过一次的, 不再计入死亡序列(旧核心原文如此)。
            if (itr->killedSequence > 0)
                break;

            _killedSequence++;
            itr->killedSequence = _killedSequence;

            std::ostringstream oss;
            oss << "|cFFFF1717[死亡寻宝]|r" << sCF->GetNameLink(player) << "被|cFFFF1717[死亡之息]|r"
                << "吞噬！" << _killedSequence << " / " << totalCount;

            BroadcastScreenMessage(oss.str());

            CheckDone();

            break;
        }
}

// ==================================================================================================
// 旧 `UkBG::InUkBG(Player*)`(旧 UnknownBG.cpp:83-90)
//
// ⚠️ 新核心声明为 `const`(旧核心不是) —— 只读容器, 加 `mutable` 锁即可, 语义不变。
// ==================================================================================================
bool UkBG::InUkBG(Player* player) const
{
    if (!player)
        return false;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    for (std::vector<UkBGTemplate>::const_iterator itr = _vec.begin(); itr != _vec.end(); itr++)
        if (player->GetGUID() == itr->guid)
            return true;

    return false;
}

// ==================================================================================================
// 旧 `UkBG::SetKilledSequence(Unit*, Player*)`(旧 UnknownBG.cpp:92-124)
//
// 落点: `UkBGPlayer::OnPVPKill`(旧 :209)/ `OnPlayerKilledByCreature`(旧 :217)
//       + `UkBGTriggerAI::PlayerPosCheck()`(旧 :309, 用 `me` 当 killer)。
//
// ★ 规范化(非行为改动): 旧核心写 `killer->GetTypeId() == TYPEID_PLAYER` / `== TYPEID_UNIT`,
//   按 AGENTS.md 的硬规则改成 `IsPlayer()` / `IsCreature()`(纯别名, 逐字等价)。
//   ⚠️ 旧核心这里**没有** else 分支: killer 既不是玩家也不是生物时 `oss` 保持为空,
//      随后照样 `SendScreenMessage("")` 并 `Unit::Kill(...)`。本实现逐字保留该行为
//      (空文案在 `BroadcastScreenMessage` 里会被挡掉, 与旧核心"发一个空包"等价 —— 见该函数)。
// ==================================================================================================
void UkBG::SetKilledSequence(Unit* killer, Player* killed)
{
    if (!killed)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    uint32 totalCount = uint32(_vec.size());

    for (std::vector<UkBGTemplate>::iterator itr = _vec.begin(); itr != _vec.end(); itr++)
        if (killed->GetGUID() == itr->guid)
        {
            if (itr->killedSequence > 0)
            {
                ChatHandler(killed->GetSession()).SendNotification(std::string_view("你已在|cFFFF1717[死亡寻宝]|r中被杀死！"));
                killed->TeleportTo(killed->m_homebindMapId, killed->m_homebindX,
                                   killed->m_homebindY, killed->m_homebindZ, 0);
                break;
            }

            _killedSequence++;
            itr->killedSequence = _killedSequence;

            std::ostringstream oss;

            if (killer && killer->IsPlayer())
                oss << "|cFFFF1717[死亡寻宝]|r" << sCF->GetNameLink(killed) << "被"
                    << sCF->GetNameLink(killer->ToPlayer()) << "击杀！" << _killedSequence << "/" << totalCount;
            else if (killer && killer->IsCreature())
                oss << "|cFFFF1717[死亡寻宝]|r" << sCF->GetNameLink(killed) << "被|cFFFF1717["
                    << killer->GetName() << "]|r" << "吞噬！" << _killedSequence << " / " << totalCount;

            BroadcastScreenMessage(oss.str());

            // 旧核心无条件执行(即使 killer 为 nullptr 也照做 —— `Unit::Kill` 接受空 killer)。
            Unit::Kill(killer, killed->ToUnit());

            CheckDone();

            break;
        }
}

// ==================================================================================================
// 旧 `UkBG::SetKillCount(Player*)`(旧 UnknownBG.cpp:126-134)
// ==================================================================================================
void UkBG::SetKillCount(Player* player)
{
    if (!player)
        return;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    for (std::vector<UkBGTemplate>::iterator itr = _vec.begin(); itr != _vec.end(); itr++)
        if (player->GetGUID() == itr->guid)
        {
            itr->killCount++;
            break;
        }
}

// ==================================================================================================
// 旧 `UkBG::CheckDone()`(旧 UnknownBG.cpp:136-197)
//
// 触发点: `RemovePlayer()` / `SetKilledSequence()` 尾部(两处都持锁调用 ⇒ 必须是 recursive_mutex)。
//
// ★ `ObjectAccessor::FindPlayerInOrOutOfWorld(guid)`(旧核心自加) → 新核心的等价物是
//   `ObjectAccessor::FindConnectedPlayer(guid)`: 两者实现都是 `HashMapHolder<Player>::Find(guid)`
//   (不额外判 `IsInWorld()`)。
//   ⚠️ 不要用 `FindPlayer()` —— 它多了一句 `player->IsInWorld() ? player : nullptr`
//      (ObjectAccessor.cpp:245-249), 会把"正在登录/正在离开世界"的玩家过滤掉, 与旧核心不同。
//
// ⚠️ 旧核心对**每一个**参与者都调 `sRew->Rew(player, rewId)`, 包括 `rewId` 仍为 0 的败者;
//    这不是缺陷 —— `Reward::Rew()` 在 `rewId == 0` 时首行就 return(见 .h 文件头 / features.txt)。
// ==================================================================================================
void UkBG::CheckDone()
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    // 检测死亡寻宝是否完成: 只剩下一人且总人数大于 1
    uint32 totalCount = uint32(_vec.size());

    if (/*deathcount > 3 && */ totalCount - _killedSequence == 1 && totalCount > 1)
    {
        BroadcastScreenMessage("死亡寻宝已经结束！");
        _active = false;

        // 奖励
        for (std::vector<UkBGTemplate>::iterator itr = _vec.begin(); itr != _vec.end(); itr++)
        {
            if (Player* player = ObjectAccessor::FindConnectedPlayer(itr->guid))
            {
                uint32 rewId = 0;
                std::ostringstream oss;

                if (itr->killedSequence == 0)
                {
                    if (itr->killCount > 0)
                    {
                        rewId = UKBG_H_REWID;
                        oss << "|cFFFF1717[死亡寻宝]|r" << sCF->GetNameLink(player)
                            << "顽强地生存下来并完成了击杀目标，获得|cFFFF1717[至高]|r奖励！";
                        BroadcastScreenMessage(oss.str());
                    }
                    else
                    {
                        rewId = UKBG_L_REWID;
                        oss << "|cFFFF1717[死亡寻宝]|r" << sCF->GetNameLink(player)
                            << "机智地生存下来但未完成击杀目标，获得|cFFFF1717[基础]|r奖励！";
                        BroadcastScreenMessage(oss.str());
                    }
                }
                // 旧核心这里有一段被注释掉的 `else if (itr->killedSequence <= 5)`(中等奖励分支,
                // 旧 :169-183) —— 保持注释状态, 不迁移(注释里的 `SendServerMessage` 也是旧写法)。
                else
                {
                    if (itr->killCount > 0)
                    {
                        rewId = UKBG_L_REWID;
                        ChatHandler(player->GetSession()).PSendSysMessage(
                            std::string_view("|cFFFF1717[死亡寻宝]|r你在死亡寻宝中表现平平，获得|cFFFF1717[基础]|r奖励！"));
                    }
                }

                sRew->Rew(player, rewId);
            }
        }
    }
}

// ==================================================================================================
// 旧 `Player::RepopAtGraveyard` 里的 UkBG 分支(旧 Player.cpp:6214-6222)
//
//   旧核心插入点在**中段**(`m_deathTimer = 0` 之后、找墓地/送墓地之前), 内容是:
//       if (sUkBG->InUkBG(this) && GetZoneId() == 400)
//       {
//           TeleportTo(m_homebindMapId, m_homebindX, m_homebindY, m_homebindZ, 0);
//           CastSpell(this, 24171, true);
//           ResurrectPlayer(1.0f);
//           CastSpell(this, 6962, true);
//           CastSpell(this, 44535, true);
//           return;
//       }
//   新核心只在函数**最顶部**给了唯一一个插手点(`Player.cpp:5001`):
//       if (!sScriptMgr->OnPlayerCanRepopAtGraveyard(this)) return;
//   ⇒ 钩子返回 false = "整条路都不走"(等效旧核心那句 `return`)。
//   本函数把旧分支的 5 句**原样执行**, 再返回 false 拦下核心流程 —— 比重放成"只拦不做"更接近
//   旧核心(旧核心确实完成了传送 + 复活; 钩子里做这些事是合法的, 与 47a `DiedTele` / 45 `Tele` 同款)。
//
//   ⚠️ 唯一被跳过的是核心在 `:5006` 的那段 "AREA_FLAG_NEED_FLY 区域 / 掉出地图 ⇒
//      `ResurrectPlayer(0.5f)` + `SpawnCorpseBones()`"。旧核心这段在 UkBG 分支**之前**执行过,
//      新核心在钩子**之后**:
//        · `ResurrectPlayer(0.5f)` 会被本函数随后的 `ResurrectPlayer(1.0f)` 整体覆写 ⇒ 无差异
//          (`ResurrectPlayer` 自己就会把 `m_deathTimer` 置 0, Player.cpp:4569);
//        · `SpawnCorpseBones()` 在旧核心的 UkBG 分支里**本来也没有对应调用** ⇒ 本函数**不补**
//          (补了反而会给"正常情形"引入旧核心没有的行为)。
//      ⇒ [已知差异]: 仅在"玩家处于 AREA_FLAG_NEED_FLY 区域或低于地图最低高度"时, 尸体不会被
//         转成骨头。而该分支在本组件关闭态下不可达(见 .h 文件头), 实际影响面为零。
//
//   ⚠️ 返回语义: true = "放行核心默认流程(找墓地 + 送墓地)"; false = "已接管"。
//      写反的后果 = 没参加死亡寻宝的玩家释放尸体后什么都不发生(卡在尸体状态), 与 47a / 45 同一个坑。
//   ⚠️ `400` 是旧核心**直接写死**的区域号(旧 `Event.h` 里没有给它起常量名) ⇒ 保留字面量。
// ==================================================================================================
bool UkBG::HandleRepopAtGraveyard(Player* player)
{
    if (!player)
        return true;

    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    if (!InUkBG(player) || player->GetZoneId() != 400)
        return true;

    player->TeleportTo(player->m_homebindMapId, player->m_homebindX, player->m_homebindY, player->m_homebindZ, 0);
    player->CastSpell(player, 24171, true);
    player->ResurrectPlayer(1.0f);
    player->CastSpell(player, 6962, true);
    player->CastSpell(player, 44535, true);

    return false;
}

// ==================================================================================================
// 旧文件级全局 `float UKBG_R` 的读写口(旧 `UnknownBG.cpp:9` 定义, 由 `UkBGTriggerAI` 读写)
// ==================================================================================================
float UkBG::GetR() const
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    return _r;
}

void UkBG::SetR(float r)
{
    std::lock_guard<std::recursive_mutex> guard(_stateMutex);

    _r = r;
}
