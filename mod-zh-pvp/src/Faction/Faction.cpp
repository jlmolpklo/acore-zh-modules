// ==================================================================================================
// mod-zh-pvp / B7 · 序位 61 Faction(自定义阵营) —— 业务层实现
//
// 旧核心: `Custom/Faction/Faction.{h,cpp}`(h 29 行 + cpp 211 行, 全活)。
// 旧侵入面 -> 新落点的完整对照见 `Faction.h` 文件头; 本文件只补**实现级**的决策。
//
// ★ 启用性考古(三层全活, 不是"死序位")
// --------------------------------------------------------------------------------------------------
//   * 装载: `DataLoader.cpp:250` 在 `LoadAll()` 内调 `sFaction->Load()`
//           (+ `DataLoader.cpp:281/283 DataLoaderWorldScript::OnAfterConfigLoad` 又整体调一次);
//   * 注册: `ScriptLoader.cpp:195/934` 声明并调用 `AddSC_FactionScript()`;
//   * 消费: `MainFunc.cpp:538`(进子菜单)+ `:351`(条目点击)+ `Requirement.cpp:560`
//           (需求校验)+ `FactionScript::OnLogin` —— 四处都是活路径。
//
// ★ 本序位刻意**不**做的两件事
// --------------------------------------------------------------------------------------------------
//   1) 不迁移英文表 `_faction` / 不迁移 `characters.faction` 列 —— 线上跑在 CONFIG_ZHCN_DB 的
//      中文分支下(`__自定义阵营`)。旧英文名不建表、不 DROP、不猜列(与序位 60 `__玩家掉落`
//      同一判据, 见 sql/base 的注释);
//   2) 不重编 action 号 —— 两个核心的 `GOSSIP_ACTION_INFO_DEF` 都是 1000(已核对
//      `ScriptedGossip.h:68`), 因此旧客户端/旧菜单配置里的 action 编码可以逐位沿用。
// ==================================================================================================

#include "Faction.h"

#include "Chat.h"
#include "CustomEvent.h"   // sEvent->InEvent() —— 本模块唯一的领域模块间依赖, 见 Faction.h
#include "DatabaseEnv.h"
#include "Log.h"
#include "MainFunc.h"
#include "Object.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "Reward.h"
#include "ScriptedGossip.h"

#include <string>
#include <utility>
#include <vector>

namespace
{

// 旧 `Faction.cpp:131/:142` 的两个颜色码(当前门派 = 蓝 / 有归属时的其余 = 红)与复位符。
constexpr char const* kColorCurrent = "|cff0033FF";
constexpr char const* kColorOther   = "|cffFF0000";
constexpr char const* kColorReset   = "|r";

} // namespace

// ==================================================================================================
//  装载(世界库 `__自定义阵营`)
// ==================================================================================================

void Faction::Load()
{
    // 整表重建: 旧核心 `FactionDataMap.clear()` + 逐行 insert。这里先装到局部容器, 最后一次性
    // 换入 —— 查询失败时保留上一份配置(旧核心会先 clear 再查, 查询失败 = 配置全空)。
    std::map<uint32, FactionInfo> loaded;

    // 旧 `Faction.cpp:19-41`(双分支; 线上跑在 CONFIG_ZHCN_DB = 中文分支)。
    // ⚠️ 列序必须与 `sql/base/mod_zh_pvp_world.sql` 的建表列序一致(verify_module.py 第 [6] 项核对):
    //      0 自定义阵营ID / 1 自定义阵营名称 / 2 菜单文本 / 3 加入阵营奖励模板ID
    //      4 名字后缀     / 5 退出阵营需求模板ID
    if (QueryResult result = WorldDatabase.Query(
            "SELECT `自定义阵营ID`,`自定义阵营名称`,`菜单文本`,`加入阵营奖励模板ID`,"
            "`名字后缀`,`退出阵营需求模板ID` FROM `__自定义阵营`"))
    {
        do
        {
            Field* fields = result->Fetch();
            uint32 const id = fields[0].Get<uint32>();

            FactionInfo info;
            info.name       = fields[1].Get<std::string>();
            info.gossipText = fields[2].Get<std::string>();
            info.rewId      = fields[3].Get<uint32>();
            info.suffix     = fields[4].Get<std::string>();
            info.quitReqId  = fields[5].Get<uint32>();

            // 重复门派 ID **先到先得** —— 与旧核心 `FactionDataMap.insert(make_pair(...))` 同语义。
            // ⚠️ 不能用 `loaded[id] = info`(operator[] 是"后到覆盖先到", 与旧核心相反)。
            loaded.emplace(id, std::move(info));
        } while (result->NextRow());
    }

    size_t count = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_configs.swap(loaded);
        count = m_configs.size();
    }

    LOG_INFO("server.loading", ">> 已装载 {} 条自定义阵营配置。", count);
}

// ==================================================================================================
//  配置读取(旧核心 5 份重复 find 的收敛点; 找不到时的兜底值集中在这里)
// ==================================================================================================

FactionInfo const* Faction::FindLocked(uint32 faction) const
{
    auto const itr = m_configs.find(faction);
    return itr != m_configs.end() ? &itr->second : nullptr;
}

std::string Faction::GetName(uint32 faction) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    // 旧 `Faction.cpp:44-52`。兜底值 `[无]` 在旧源码里是 GBK 字节(UTF-8 编译环境下是乱码),
    // 这里改用 UTF-8 字面量 —— 文本语义不变(见 Faction.h 缺陷 [3])。
    FactionInfo const* info = FindLocked(faction);
    return info ? info->name : "[无]";
}

std::string Faction::GetGossipText(uint32 faction) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    FactionInfo const* info = FindLocked(faction);
    return info ? info->gossipText : "";
}

std::string Faction::GetSuffix(uint32 faction) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    FactionInfo const* info = FindLocked(faction);
    return info ? info->suffix : "";
}

uint32 Faction::GetRewId(uint32 faction) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    FactionInfo const* info = FindLocked(faction);
    return info ? info->rewId : 0;
}

uint32 Faction::GetQuitReqId(uint32 faction) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    FactionInfo const* info = FindLocked(faction);
    return info ? info->quitReqId : 0;
}

bool Faction::Exists(uint32 faction) const
{
    std::lock_guard<std::mutex> guard(m_mutex);
    return FindLocked(faction) != nullptr;
}

// ==================================================================================================
//  玩家状态(旧 `Player::faction` 核心字段 -> 按 ObjectGuid 索引的模块自管状态)
// ==================================================================================================

uint32 Faction::GetFactionLocked(Player* player) const
{
    auto const itr = m_factions.find(player->GetGUID());
    return itr != m_factions.end() ? itr->second : 0;
}

uint32 Faction::GetFaction(Player* player) const
{
    if (!player)
        return 0;

    std::lock_guard<std::mutex> guard(m_mutex);
    return GetFactionLocked(player);
}

void Faction::SetFactionLocked(Player* player, uint32 faction)
{
    m_factions[player->GetGUID()] = faction;
}

void Faction::OnLogin(Player* player)
{
    if (!player)
        return;

    // 旧 `Faction.cpp:201-205 FactionScript::OnLogin`:
    //     `if (QueryResult result = CharacterDatabase.PQuery("SELECT faction FROM characters
    //      WHERE guid = %u", ...)) player->faction = result->Fetch()[0].GetUInt32();`
    //   查不到时**保留**构造函数的 0(旧 `Player.cpp:807 faction = 0`)。
    // 新核心 `characters` 表没有 `faction` 列(零核心改动) ⇒ 读模块自管表 `_阵营`
    // (与序位 28 `_灵力` / 29 `_转生` 同款; 存量列的数据由 sql/base 的迁移块搬进来)。
    QueryResult result = CharacterDatabase.Query("SELECT `阵营ID` FROM `_阵营` WHERE `角色GUID` = {}",
                                                 player->GetGUID().GetCounter());

    uint32 const faction = result ? result->Fetch()[0].Get<uint32>() : 0;

    std::lock_guard<std::mutex> guard(m_mutex);
    m_factions[player->GetGUID()] = faction;
}

void Faction::OnLogout(Player* player)
{
    if (!player)
        return;

    // 旧核心**没有**登出钩子(归属只在 Join 时落库, 登出无写入)。
    // 这里只做内存表清理 —— 新架构的必要动作(旧核心的归属挂在 Player 对象上, 随对象销毁;
    // 本实现挂在全局 map 上, 不清就会随登录次数无界增长)。与序位 29/40 同款。
    std::lock_guard<std::mutex> guard(m_mutex);
    m_factions.erase(player->GetGUID());
}

// ==================================================================================================
//  归属变更(旧 `Faction::Join`,`Faction.cpp:94-122`)
// ==================================================================================================

bool Faction::Join(Player* player, uint32 faction)
{
    // 旧 `Faction.cpp:96-100`: 活动期间禁止加入/退出门派。
    //   ⚠️ 本行是本模块**唯一**的领域模块间依赖(mod-zh-pvp -> mod-zh-instance), 见 Faction.h
    //      "★ 跨模块依赖"。
    //   ⚠️ 旧核心用的是"门派"这个词(不是"阵营"), 提示文案逐字保留。
    if (sEvent->InEvent(player))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("事件中不能加入门派！");
        return false;
    }

    if (faction == 0)
    {
        // 退出(旧 `Faction.cpp:102-110`): 过**当前门派**的退出需求, 并扣除该需求。
        // `Req::Check(player, 0)` 与 `Req::Des(player, 0)` 都是 no-op(reqId == 0 直接 return)
        // ⇒ "没配退出需求"的门派可以自由退出, 与旧核心一致。
        uint32 const reqId = GetQuitReqId(GetFaction(player));

        if (!sReq->Check(player, reqId))
            return false;

        sReq->Des(player, reqId);
    }
    else
    {
        // 加入(旧 `Faction.cpp:111-117`): 发放目标门派的加入奖励。
        // `Rew(player, 0)` 是 no-op ⇒ "没配加入奖励"的门派可以自由加入, 与旧核心一致。
        sRew->Rew(player, GetRewId(faction));
    }

    Persist(player, faction);
    return true;
}

void Faction::Persist(Player* player, uint32 faction)
{
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        SetFactionLocked(player, faction);
    }

    // 旧 `Faction.cpp:120` `UPDATE characters SET faction = %u WHERE guid = %u`
    //   -> 模块自管表 `_阵营`。用 REPLACE 与旧 `UPDATE` **等效**: 角色在该表里没有行时
    //      REPLACE 会自动建行(旧核心是 UPDATE `characters`, 角色行必然存在)。
    CharacterDatabase.Execute("REPLACE INTO `_阵营` (`角色GUID`, `阵营ID`) VALUES ({}, {})",
                              player->GetGUID().GetCounter(), faction);

    // ❌ [已定案不迁移 · 终态] 旧 `Faction.cpp:121`:
    //     `sCharNameMod->UpdateSuffix(player, GetSuffix(faction));`
    //   B8 序位 73 `CharNameMod` 于 2026-09-21 定案**不可表达** —— 它整套依赖旧核心的
    //   `Player::namePrefix` / `Player::nameSuffix` 字段 + `World::UpdateNamePrefixSuffix()` +
    //   `characters.namePrefix` / `characters.nameSuffix` 两列, 新核心**三者全无**; 且
    //   `CMSG_NAME_QUERY` 没有任何脚本钩子、全仓无 opcode 注册口 ⇒ **永不落地**。因此:
    //     · 此处**不写占位死代码**, 将来也**不要"补调"** —— 这是**终态**, 不是待办;
    //     · 后缀数据不会丢: `Load()` 已把它读进 `m_configs`, `GetSuffix()` 随时可读
    //       (它在本序位**永远**没有调用方, 保留是为了不让这项配置在迁移里被静默丢掉)。
    //   ⚠️ 与序位 40 Rank 的 `UpdatePrefix` 同款(那边在 `Rank.cpp:211/329` 留了同样的终态标记)。
}

// ==================================================================================================
//  gossip 菜单(旧 `Faction::AddGossip` / `Action`,`Faction.cpp:125-194`)
// ==================================================================================================

void Faction::AddGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    // (门派ID, 显示文本) 的**有序**快照 —— 锁内只做取值, 发包在锁外(并发红线)。
    std::vector<std::pair<uint32, std::string>> entries;

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        uint32 const current = GetFactionLocked(player);

        // 旧核心是"自己的门派先单独加一条(蓝) + 再遍历其余(有归属 = 红 / 中立 = 白)"
        // (`Faction.cpp:127-146`, 第二段循环用同名变量遮蔽了第一段的 `iter`)。
        // 这里合并成**一次有序遍历**, 展示顺序逐条不变:
        //   current 命中配置表时它排第一, 其余按门派 ID 升序(m_configs 是 std::map, 与旧一致);
        //   current 不在表里(配置被删)或为 0 时不存在"自己的"那条, 只走遍历 ——
        //   两种退化情形都与旧核心同序。
        if (FactionInfo const* own = FindLocked(current))
            entries.emplace_back(current, std::string(kColorCurrent) + own->name + kColorReset);

        for (auto const& [id, info] : m_configs)
        {
            if (id == current)
                continue;

            entries.emplace_back(id, current == 0
                                      ? info.name
                                      : std::string(kColorOther) + info.name + kColorReset);
        }
    }

    for (auto const& [id, text] : entries)
        AddGossipItemFor(player, 0, text, SENDER_FACTION, FACTION_ACTION_SELECT + id);

    SendGossipMenuFor(player, uint32(DEFAULT_GOSSIP_MESSAGE), obj->GetGUID());
}

void Faction::Action(Player* player, uint32 action, Object* obj)
{
    if (!player || !obj)
        return;

    uint32 faction = 0;

    // 确认层先判 —— 它的值域在选择层之上(旧 `Faction.cpp:153` 的 `action > 2 * DEF`)。
    if (DecodeAction(action, FACTION_ACTION_CONFIRM, faction))
    {
        Confirm(player, faction);
        return;
    }

    // 选择层(旧 `Faction.cpp:170`) -> 目标门派的子菜单。
    // ⚠️ 多了一道"门派必须存在于配置表"的校验: 旧核心会拿着越界 ID 去查配置、查到兜底值
    //    (`[无]` / 空串)后照样画一层菜单出来; 这里改为落到底部的"回主功能菜单"。
    if (DecodeAction(action, FACTION_ACTION_SELECT, faction) && Exists(faction))
    {
        ShowSubMenu(player, obj, faction);
        return;
    }

    // 其余 —— 含旧核心用 `GOSSIP_ACTION_INFO_DEF` 当 action 的"说明文字"条目(点它会走到这里)。
    // 旧 `Faction.cpp:192-193` `sMF->AddGossip(player, obj, 0);`
    sMF->AddGossip(player, obj, 0);
}

void Faction::ShowSubMenu(Player* player, Object* obj, uint32 faction)
{
    // 旧 `Faction.cpp:175`: 首条是门派的**说明文字**, 但 action 用的仍是选择层的基点
    // ⇒ 点它会落进上面那个"其余"分支、弹回主功能菜单。看着像 bug, 但这就是旧核心的观感
    //    (整条子菜单只有一个可用按钮), 逐字保留(见 Faction.h "刻意不修的旧行为")。
    AddGossipItemFor(player, 0, GetGossipText(faction), SENDER_FACTION, FACTION_ACTION_SELECT);

    uint32 const current = GetFaction(player);
    std::string const name = GetName(faction);

    if (current == faction)
    {
        // 旧 `Faction.cpp:179-181`: `2 * DEF + player->faction`。
        // 走到这里必有 `faction == current` ⇒ 两个写法等价, 这里统一成 current 直读。
        AddGossipItemFor(player, 0, ">> 退出" + name, SENDER_FACTION,
                         FACTION_ACTION_CONFIRM + current,
                         "确定退出" + name + "吗？", 0, false);
    }
    else if (current == 0)
    {
        // 旧 `Faction.cpp:185-187`: `2 * DEF + action - DEF`, 等价于 `2 * DEF + faction`。
        AddGossipItemFor(player, 0, ">> 加入" + name, SENDER_FACTION,
                         FACTION_ACTION_CONFIRM + faction,
                         "确定加入" + name + "吗？", 0, false);
    }

    SendGossipMenuFor(player, uint32(DEFAULT_GOSSIP_MESSAGE), obj->GetGUID());
}

void Faction::Confirm(Player* player, uint32 faction)
{
    // 旧 `Faction.cpp:153-169` 只有二选一: `faction == player->faction` 就退出, **否则一律加入**。
    // ⚠️ 那个"否则"是本序位修掉的安全缺口(见 Faction.h 缺陷 [1]): 菜单从不提供"已有门派时
    //    直接换门派"这条路(有归属时点别的门派连按钮都不给), 而 action 由客户端回传、核心不校验
    //    ⇒ 伪造 `2 * DEF + 目标门派` 就能 ① 绕过退出需求 ② 每换一次重领一次加入奖励。
    //    这里把可接受的动作**收紧成菜单实际提供的那两条**。
    uint32 const current = GetFaction(player);

    bool const leaving = (current != 0 && faction == current);
    bool const joining = (current == 0 && faction != 0 && Exists(faction));

    if (!leaving && !joining)
    {
        LOG_DEBUG("module.zh_pvp", "Faction: 丢弃非法 action(当前归属 {}, 请求 {})。",
                  current, faction);
        return;
    }

    // 加入失败(活动期间 / 退出需求不满足)时 `Join` 已打过原因 ⇒ 不再打成功提示
    // (缺陷 [2]: 旧核心会接着打一条自相矛盾的"加入XX")。
    if (Join(player, joining ? faction : 0))
    {
        ChatHandler handler(player->GetSession());

        if (joining)
            handler.PSendSysMessage("加入{}", GetName(faction));
        else
            handler.PSendSysMessage("退出{}", GetName(faction));
    }

    // 旧 `Faction.cpp:168` 在确认分支末尾**无条件**关窗 —— 失败时同样关窗, 逐字保留。
    CloseGossipMenuFor(player);
}

bool Faction::DecodeAction(uint32 action, uint32 base, uint32& faction)
{
    // 旧核心是**严格大于**(`action > base`)而不是 `>=`, 见 Faction.h 的"gossip action 空间布局"。
    if (action <= base)
        return false;

    faction = action - base;
    return true;
}

// ==================================================================================================
//  跨模块接线
// ==================================================================================================

void Faction::RegisterToMainFunc()
{
    // 旧 `MainFunc.cpp:538-539` `case MF_FACTION: sFaction->AddGossip(pl, obj); break;`
    // (framework 在第 6 步已先 `ClearMenu(pl)` 再画下一级菜单, 这里**不**再清 —— 与序位 39/40 同款。)
    //
    // ⚠️ framework 的 `功能选择` 名字映射表原本**缺** `"自定义阵营" -> MF_FACTION` 这一条
    //    (36 条里唯一缺的一条, 恰是本序位依赖的那条) ⇒ 已一并补在
    //    `mod-zh-framework/src/MainFunc/MainFunc.cpp` 的 `Load()` 里, 见本序位 features.txt 的跨模块记录。
    sMF->RegisterHandler(MF_FACTION, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 /*action*/)
    {
        sFaction->AddGossip(pl, obj);
    }, "自定义阵营");

    // 旧 `MainFunc.cpp:351-352` `case SENDER_FACTION: sFaction->Action(pl, action, obj); return;`
    // ⚠️ 旧 DoAction 开头就 `ClearMenu(pl)`; 新架构把"已注册的 sender"提到最前面分发、尚未清菜单
    //    ⇒ 这里补一次 `ClearMenu`, 否则旧菜单项会残留在面板上(与序位 39/40 同款)。
    sMF->RegisterSender(SENDER_FACTION, [](Player* pl, Object* obj, uint32 /*sender*/, uint32 action)
    {
        sMF->ClearMenu(pl);
        sFaction->Action(pl, action, obj);
    }, "自定义阵营");
}

void Faction::RegisterToRequirement()
{
    // 旧 `Requirement.cpp:560` 的 `player->faction != meetFaction` 需求校验(相等语义)
    // 与 `:270/?/:825/:962` 的需求文案门排名。framework 的校验规则与文案格式串都已就位
    // (`Requirement.cpp:417-426` 的"自定义阵营(等于)"分支 + `:221/:650/:748` 的文案), 这里只注入
    // "读门派"与"门派 -> 名称"。
    //
    // ★ 这一份注册值同时供货给三个消费方, **都不需要改对方的代码**:
    //     1) 需求校验 + 需求/说明文案(本模块注册的就是它要的两件东西);
    //     2) 序位 41 VIP 的 `GC_S_CHAR` 数据段第 3 段(`VIP.cpp:473 sReq->GetFaction(player)`);
    //     3) B5 序位 47 CustomEvent 的 `Subgroup()` `C_ET_FACTION` 分支
    //        (`CustomEvent.cpp:1818 sReq->GetFaction(pl)`)—— 该模块 features.txt [不可表达项 G]
    //        登记的"C_ET_FACTION 类型的事件在 B7 之前不可用"由此解除。
    sReq->RegisterFactionReader(
        [](Player* player) -> int32 { return int32(sFaction->GetFaction(player)); },
        [](int32 faction) -> std::string { return sFaction->GetName(uint32(faction)); });
}
