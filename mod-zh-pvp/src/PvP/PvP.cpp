// ==================================================================================================
// mod-zh-pvp / B7 · 序位 64 PvP(区域 PVP) —— 业务层实现
//
// 旧核心: `Custom/PvP/` = PvP.h(49 行) + PvP.cpp(215 行)。
//   ⚠️ 旧 `PvP.cpp` 是 **GBK** 编码(第 1 行 `#pragma execution_character_set("utf-8")` 只影响
//      编译出的字面量, 源文件本身仍是 GBK)。转录中文(表名/列名/`区域属性` 文本/提示原文)时
//      一律按 GBK 解码, 与线上库的 utf8mb4 内容逐字节对应。
//   ⚠️ `AddSC_FFAPvP()`(`PvP.cpp:212-215`)是**空函数** —— `new FFAPvPPlayer()` 被注释掉
//      (`:214`), 而且那个 PlayerScript 的 `OnUpdateZone` 本身就是**空函数体**。
//      ⇒ 旧核心的注册面**不产生任何行为**, 本序位**不迁移**这个死脚本类
//      (登记在 features.txt 序位 64 节"未迁移的死代码"), `AddSC_zh_pvp_pvp()` 因此
//      不属于"ScriptLoader 注册面"的一部分, 只是一个装载入口。
// ==================================================================================================

#include "PvP.h"

#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "Chat.h"              // ChatHandler / SendNotification
#include "DatabaseEnv.h"       // WorldDatabase
#include "GameEventMgr.h"      // sGameEventMgr->IsActiveEvent
#include "Group.h"             // player->GetGroup()
#include "Log.h"
#include "ObjectAccessor.h"    // FindPlayerByName
#include "Pet.h"               // GetGuardianPet()->UpdateMaxHealth()
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"       // sReq->GetFaction —— 序位 61 的跨模块出口(见 PvP.h "跨序位 [兑现]")
#include "Reward.h"            // sRew->Rew —— framework 的奖励发放
#include "Tokenize.h"          // Acore::Tokenize(替代旧核心的 `Tokenizer`)
#include "Unit.h"              // UNIT_FIELD_BYTES_2 / UNIT_BYTE2_FLAG_SANCTUARY

namespace
{

// --------------------------------------------------------------------------------------------------
// 旧 `Tokenizer(fields[9].GetString(), ' ')` 的等价实现(新核心无 `Tokenizer`, 见 mod-zh-base
// features.txt 的记录), 与 mod-zh-combat SpellMod 的 `SplitIds` 同法。
//   ⚠️ `keepEmpty = false` = 跳过空 token, 与旧 `Tokenizer` 同语义; 旧实现是
//      `for (itr...) eventData.push_back(uint32(atol(*itr)))`, 空串会变 0, 而 token 层面
//      早就把空串吃掉了 ⇒ 只需要跳过空 token 即可逐位一致(串尾多一个空格不会塞进 0)。
// --------------------------------------------------------------------------------------------------
std::vector<uint32> SplitSpaceSeparatedIds(std::string const& text)
{
    std::vector<uint32> ids;

    for (std::string_view token : Acore::Tokenize(text, ' ', false))
    {
        if (token.empty())
            continue;

        ids.push_back(uint32(std::atol(std::string(token).c_str())));
    }

    return ids;
}

} // namespace

// ==================================================================================================
// 装载
// ==================================================================================================

void PvP::Load()
{
    // 旧 `PvP.cpp:16 PvPVec.clear()` + 逐行 `push_back`。本实现先装到局部容器、最后一次换入:
    // 查询失败时**保留上一份配置**(旧核心会先 clear 再查, 查不到 = 配置全空 ⇒ "一次瞬时
    // DB 故障把所有区域规则清空, 全服静默退回核心默认 PvP 行为")。与序位 62 `GvgSys::Load()`
    // 同一处置, 属**刻意的稳健性改进**(理由与 62 的注释一致), 已登记在 features.txt。
    //
    // ⚠️ 只保留**中文分支**。旧核心是三元表达式:
    //      CONFIG_ZHCN_DB ? "... FROM `_属性调整_区域`"            ← 11 列
    //                     : "... FROM `_pvp`"                      ← 10 列
    //    而循环体**无条件**读 `fields[10].GetBool()` ⇒ 走英文分支是**越界读**(UB, 缺陷 [1])。
    //    线上跑在中文分支下(与序位 37/60/61 同一判据: 中文分支名 = 线上真实表名,
    //    CONVENTIONS.md §4.5 中英对照表里 `_属性调整_区域` ⇄ `_pvp`)⇒ 英文表 `_pvp` 不迁移,
    //    该 UB 的触发路径整体消失。
    std::vector<PvPAreaConf> loaded;

    // ⚠️ 列名与列序必须与 `sql/base/mod_zh_pvp_world.sql` 的建表列序逐字一致
    //    (apps/verify_module.py 第 [6] 项双向核对):
    //      0 地域ID / 1 区域属性 / 2 进入提示文本 / 3 进入获得名字前缀 / 4 生命值下限 /
    //      5 区域ID / 6 生命值上限 / 7 击杀奖励模板ID / 8 被杀奖励模板ID /
    //      9 获得奖励时满足的事件组 / 10 进入自动满血
    //
    // ⚠️⚠️ **列名的字面意思与代码里的字段名是反的**(旧核心如此, 逐位保留, 配表时务必注意):
    //      `地域ID`(列 0) 读进 `PvPAreaConf::area`   —— 它是 **area**(子区域) id;
    //      `区域ID`(列 5) 读进 `PvPAreaConf::zone`   —— 它是 **zone**(顶层区域) id;
    //      即"地域 = area / 区域 = zone", 与中文语感的直觉相反。判据是旧核心的赋值语句
    //      (`Temp.area = fields[0]` / `Temp.zone = fields[5]`)与匹配式里的用法
    //      (`row.zone == zone && row.area == area`)。
    if (QueryResult result = WorldDatabase.Query(
            "SELECT `地域ID`,`区域属性`,`进入提示文本`,`进入获得名字前缀`,`生命值下限`,"
            "`区域ID`,`生命值上限`,`击杀奖励模板ID`,`被杀奖励模板ID`,`获得奖励时满足的事件组`,"
            "`进入自动满血` FROM `_属性调整_区域`"))
    {
        do
        {
            Field* fields = result->Fetch();

            PvPAreaConf conf;
            conf.area         = fields[0].Get<uint32>();          // 地域ID —— 见上方反向说明
            std::string const typeText = fields[1].Get<std::string>();
            conf.type         = TypeFromText(typeText);
            conf.notice       = fields[2].Get<std::string>();
            conf.prefix       = fields[3].Get<std::string>();
            conf.minHp        = fields[4].Get<uint32>();
            conf.zone         = fields[5].Get<uint32>();          // 区域ID —— 见上方反向说明
            conf.maxHp        = fields[6].Get<uint32>();
            conf.killRewId    = fields[7].Get<uint32>();
            conf.killedRewId  = fields[8].Get<uint32>();
            conf.eventData    = SplitSpaceSeparatedIds(fields[9].Get<std::string>());
            conf.autoMaxHp    = fields[10].Get<uint32>() != 0;

            // 旧核心把 `区域属性` 里的**未知文本**静默降级成 `PVP_TYPE_NONE`, 本实现保持同样的
            // 降级(不改行为), 但对"非空且无法识别"的行补一条 LOG_WARN —— 这类行在旧核心里
            // 表现为"配了区域却毫无效果", 是运维最难自查的一类错配(见 PvP.h "刻意不改"段)。
            if (conf.type == PVP_AREA_NONE && !typeText.empty())
            {
                LOG_WARN("server.loading",
                    ">> 区域 PVP 配置: (zone {}, area {}) 的 `区域属性` 文本 \"{}\" 无法识别 "
                    "⇒ 按\"保持原状\"处理(允许的文本: {} / {} / {} / {} / {})。",
                    conf.zone, conf.area, typeText,
                    PVP_AREA_TEXT_SANCTUARY, PVP_AREA_TEXT_FFA, PVP_AREA_TEXT_NO_GROUP_FFA,
                    PVP_AREA_TEXT_CUSTOM_FACTION, PVP_AREA_TEXT_GUILD);
            }

            loaded.push_back(conf);
        } while (result->NextRow());
    }

    uint32 const count = uint32(loaded.size());

    // ⚠️ 保留**装载顺序**: "重复 (zone,area) 时谁生效"完全由它决定(见 `FindConfLocked` 的
    //    "先到先得")。这里只换容器, 不排序、不去重。
    std::lock_guard<std::mutex> lock(m_mutex);
    m_confs.swap(loaded);

    LOG_INFO("server.loading", ">> 已装载 {} 条区域 PVP 配置。", count);
}

// ==================================================================================================
// 配置查询
// ==================================================================================================

PvPAreaType PvP::TypeFromText(std::string const& text)
{
    // 旧 `PvP.cpp:34-45` 的 5 段 `strcmp` 链(精确比较、区分大小写与空格)。顺序无关(5 个
    // 字符串互不相同); 全部不中 ⇒ `PVP_AREA_NONE`(旧核心的 `else` 分支)。
    if (text == PVP_AREA_TEXT_SANCTUARY)
        return PVP_AREA_SANCTUARY;
    if (text == PVP_AREA_TEXT_FFA)
        return PVP_AREA_FFA;
    if (text == PVP_AREA_TEXT_NO_GROUP_FFA)
        return PVP_AREA_NO_GROUP_FFA;
    if (text == PVP_AREA_TEXT_CUSTOM_FACTION)
        return PVP_AREA_CUSTOM_FACTION;
    if (text == PVP_AREA_TEXT_GUILD)
        return PVP_AREA_GUILD;

    return PVP_AREA_NONE;
}

PvPAreaConf const* PvP::FindConfLocked(uint32 zone, uint32 area) const
{
    for (PvPAreaConf const& conf : m_confs)
    {
        // 旧核心原文(逐字):
        //     if (PvPVec[i].zone == zone && PvPVec[i].area == 0 || PvPVec[i].zone == zone && PvPVec[i].area == area)
        // 即"zone 必须相等; area 配 0(整区生效)或精确相等"。旧核心靠 `&&` 优先于 `||` 才成立,
        // 原文没有括号 —— 这里补上括号并显式拆成两条, 避免下一次被人"顺手简化"成
        // `zone == zone && (area == 0 || area == area)` 之类读错的写法。
        bool const zoneMatches  = (conf.zone == zone);
        bool const wholeZoneRow = (conf.area == 0);
        bool const areaMatches  = (conf.area == area);

        if (zoneMatches && (wholeZoneRow || areaMatches))
            return &conf;   // 先到先得: 命中即返回第一条
    }

    return nullptr;
}

bool PvP::FindHpClamp(uint32 zone, uint32 area, uint32& minHp, uint32& maxHp) const
{
    std::lock_guard<std::mutex> lock(m_mutex);

    PvPAreaConf const* conf = FindConfLocked(zone, area);

    if (!conf)
        return false;

    // 热路径: 只把两个标量拷出锁(每次属性重算都会走到这里, 不拷字符串/事件组)。
    minHp = conf->minHp;
    maxHp = conf->maxHp;
    return true;
}

bool PvP::FindAreaRule(uint32 zone, uint32 area, PvPAreaRule& out) const
{
    std::lock_guard<std::mutex> lock(m_mutex);

    PvPAreaConf const* conf = FindConfLocked(zone, area);

    if (!conf)
        return false;

    // 冷路径(区域进入 / 击杀奖励): 整行拷出锁外消费。
    // `.reload config` 会整体重建 `m_confs` ⇒ 绝不能把裸指针/引用带出临界区。
    out.type        = conf->type;
    out.notice      = conf->notice;
    out.prefix      = conf->prefix;
    out.autoMaxHp   = conf->autoMaxHp;
    out.minHp       = conf->minHp;
    out.maxHp       = conf->maxHp;
    out.eventData   = conf->eventData;
    out.killRewId   = conf->killRewId;
    out.killedRewId = conf->killedRewId;
    return true;
}

bool PvP::EnableGroup(uint32 zone, uint32 area) const
{
    // 旧 `PvP.cpp:136-146`。语义: 命中的**第一条**行的类型若是 `自由PVP - 禁止组队` ⇒ 禁止组队;
    // 否则允许(含"命中了别的类型"与"一行都没命中"两种情况)。
    // ⚠️ 旧实现是"命中即判类型、不命中继续扫", 但类型判断本身在命中块内 ⇒ 与"取第一条命中行再看
    //    类型"**不等价**: 若同一 (zone,area) 配了 安全区(第 1 行) + 禁止组队(第 2 行), 旧实现的
    //    循环会在第 1 行命中、判"不是禁止组队"、然后继续扫到第 2 行并返回 false!
    //    ⇒ 旧语义是"**任意一条命中行**是禁止组队 ⇒ 禁止"。本实现逐位复刻这个"任一条"语义。
    std::lock_guard<std::mutex> lock(m_mutex);

    for (PvPAreaConf const& conf : m_confs)
    {
        bool const zoneMatches  = (conf.zone == zone);
        bool const wholeZoneRow = (conf.area == 0);
        bool const areaMatches  = (conf.area == area);

        if (zoneMatches && (wholeZoneRow || areaMatches) && conf.type == PVP_AREA_NO_GROUP_FFA)
            return false;
    }

    return true;
}

// ==================================================================================================
// 玩家生命周期
// ==================================================================================================

void PvP::OnLogin(Player* player)
{
    // 旧核心**没有**这一步: 状态全挂在 `Player` 对象自己的成员上(2 个核心成员), 随对象构造/析构。
    // 新架构状态在模块容器里 ⇒ 打开会话时先建槽位(与序位 62 `GvgSys::OnLogin` 同一写法)。
    // ⚠️ 初值必须是 `uint32(-1)` / `uint32(-1)`(见 `PvPPlayerState` 注释: 影子核心成员的初值)。
    std::lock_guard<std::mutex> lock(m_mutex);
    StateLocked(player->GetGUID());
}

void PvP::OnLogout(Player* player)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_players.erase(player->GetGUID());
}

PvPPlayerState& PvP::StateLocked(ObjectGuid guid)
{
    // 不写 `operator[]`(它需要默认构造 + 赋值两次), `try_emplace` 只在缺键时构造一次。
    // 用 try_emplace 还让"用 OnPlayerUpdate 兜底建状态"这件事变得安全(见 `OnPlayerTick`)。
    return m_players.try_emplace(guid).first->second;
}

// ==================================================================================================
// 每帧: 半 1(旧的 `PvP::Update`) + 半 2(旧 `UpdateArea` 的自定义 FFA/圣域段)
// ==================================================================================================

void PvP::OnPlayerTick(Player* player, uint32 /*diff*/)
{
    uint32 const zone = player->GetZoneId();
    uint32 const area = player->GetAreaId();

    // 影子游标: 必须复刻核心成员变量的**取值时机**(见 PvP.h 注 ①-③)。
    //   本钩子(`sScriptMgr->OnPlayerUpdate`, `PlayerUpdates.cpp:309`)跑在 `Player::Update` 的
    //   区域块**之后**、同一帧、同一线程 ⇒ 此刻 `GetZoneId()` / `GetAreaId()` 读到的正是
    //   核心刚写入的新值, 也就是"下一次区域更新时会被当作上值"的那两个值 ✔。
    PvPPlayerState snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);

        PvPPlayerState& state = StateLocked(player->GetGUID());
        snapshot = state;              // 先取快照(含 areaDirty), 再推进游标
        state.lastZone  = zone;
        state.lastArea  = area;
        state.areaDirty = false;
    }

    // ---- 半 1 ----
    // 旧 `Player::UpdateZone` 里的 `if (m_areaUpdateId != newArea) sPvP->Update(this, GetZoneId(), newArea);`
    //   * 判据: `snapshot.lastArea` 就是那次赋值(核心 `PlayerUpdates.cpp:1225`)之前的值 ⇒ 逐位一致;
    //   * `zone` 实参: 旧核心传的是**上一个 zone**(`m_zoneUpdateId` 的赋值在同函数更后面),
    //     这里用 `snapshot.lastZone` 复刻 —— 见 PvP.h 注 ①-③ 与"刻意不修的旧行为"。
    if (snapshot.lastArea != area)
        ApplyAreaEnterBusiness(player, snapshot.lastZone, area);

    // ---- 半 2 ----
    // 旧 `Player::UpdateArea` 里的自定义 FFA/圣域段。由 `OnAreaUpdate` 打的脏标驱动:
    // `OnPlayerUpdateArea`(`PlayerUpdates.cpp:1221`)之后核心还会覆盖 `pvpInfo.IsInFFAPvPArea`
    // 与圣域字节, 所以在那个钩子里写等于没写 —— 必须等到这一拍(见 PvP.h 注 ①-①)。
    if (snapshot.areaDirty)
        ReassertAreaPvPState(player);
}

void PvP::OnAreaUpdate(Player* player, uint32 newArea, uint32 oldArea)
{
    // 只打脏标。**不**在这里查询/写入 —— 写入会被核心紧接着覆盖(见 PvP.h 注 ①-①),
    // 查询则会白跑一趟(大概率紧随其后的 `OnPlayerTick` 里还要再查一次)。
    LOG_DEBUG("module.zh.pvp.pvp", "区域 PVP: 玩家 {} 的 area 更新被触发({} -> {}), 待重断言。",
        player->GetGUID().ToString(), oldArea, newArea);

    std::lock_guard<std::mutex> lock(m_mutex);
    StateLocked(player->GetGUID()).areaDirty = true;
}

// ==================================================================================================
// 半 1: 旧的 `PvP::Update(player, zone, area)`(含"上一个 zone"语义)
// ==================================================================================================

void PvP::ApplyAreaEnterBusiness(Player* player, uint32 zone, uint32 area)
{
    PvPAreaRule rule;
    bool const hasRule = FindAreaRule(zone, area, rule);

    // ---- (a) 生命: 旧 `PvP.cpp:150-158` 的四句, 顺序逐字保留 ----
    //   `bool automaxhp = AutoMaxHP(zone, area); player->UpdateMaxHealth();`  —— 无条件重算;
    //   `if (automaxhp) player->SetHealth(player->GetMaxHealth());`         —— 命中且开了自动满血才补;
    //   `if (Unit* pet = player->GetGuardianPet()) pet->UpdateMaxHealth();` —— 无条件重算宠物。
    // ⚠️ `UpdateMaxHealth()` 里会反查本序位的夹取值(`ClampMaxHealth`),
    //    所以"先查配置再重算"这个顺序决定了夹取用的是**本次**的 (zone, area) ✔。
    player->UpdateMaxHealth();

    if (hasRule && rule.autoMaxHp)
        player->SetHealth(player->GetMaxHealth());

    if (Unit* pet = player->GetGuardianPet())
        pet->UpdateMaxHealth();

    // ---- (b) 队伍号清零(旧 `PvP.cpp:160`)无条件执行 ----
    // 这是"离开规则区就恢复 0"的唯一出口 ⇒ 必须在命中判定**之前**, 与旧核心逐字一致。
    player->SetUInt32Value(PLAYER_DUEL_TEAM, 0);

    if (!hasRule)
    {
        // 旧核心的 `!exsit` 分支: `sWorld->UpdateNamePrefixSuffix(player, player->namePrefix,
        // player->nameSuffix)` —— 即"没命中就把名字前缀还原"。
        // 新核心**整体没有**这套前缀机制(见 PvP.h [已知差异 1])⇒ 这里无事可做。**保留这个空分支**
        // 是为了把"旧核心在这里做过一次名字还原"这件事留在代码里。
        // ❌ 2026-09-21 收口: 该机制的唯一持有者 B8 序位 73 `CharNameMod` 已**定案不迁移**
        //    (不可表达 —— 新核心无 `namePrefix` / 无 `UpdateNamePrefixSuffix` / 名字查询无钩子)
        //    ⇒ **这里不再有"将来的接缝"**, 是终态。
        return;
    }

    // ---- (c) 名字前缀(旧 `PvP.cpp:172`) ----
    // 旧核心: `sWorld->UpdateNamePrefixSuffix(player, rule.prefix + player->namePrefix, player->nameSuffix)`
    // ⇒ **不可表达**, 见 PvP.h [已知差异 1]。`rule.prefix` 已照读并保留在配置里(只是不显示)。
    // ❌ 2026-09-21 收口: 序位 73 `CharNameMod` 已定案不迁移 ⇒ **不要**在此处补
    //    `sCharNameMod->UpdatePrefix(...)` —— 没有那个类, 将来也不会有。

    // ---- (d) 进入提示(旧 `PvP.cpp:174-175`)----
    // ⚠️ 无条件发(只要命中行, 与类型无关) —— 连"区域属性"写错(降级成 NONE)的行也会发提示,
    //    旧核心如此。这是运维自查"这行到底命中没有"的最直接手段。
    if (!rule.notice.empty())
        ChatHandler(player->GetSession()).PSendSysMessage(rule.notice);

    // ---- (e) 类型专属效果(旧 `PvP.cpp:177-190` 的 switch) ----
    switch (rule.type)
    {
        case PVP_AREA_NO_GROUP_FFA:
            // 旧核心: 先 `UninviteFromGroup()`, 再 `if (player->GetGroup()) RemoveFromGroup()`。
            // ⚠️ 两句都照留(第一句是"撤销我自己发出的邀请", 第二句是"退出我已加入的队伍"),
            //    顺序也不能换。
            player->UninviteFromGroup();
            if (player->GetGroup())
                player->RemoveFromGroup();
            break;

        case PVP_AREA_CUSTOM_FACTION:
            // ★ **[跨序位兑现]** 旧核心读的是**核心字段** `player->faction`
            //    (`PvP.cpp:185 FACTION_DUEL + player->faction`)。序位 61 Faction 已把该字段搬进
            //    模块自管容器, 出口是 framework 层的 `sReq->GetFaction(player)`
            //    ⇒ 这里改读出口, **不** include `Faction.h`, 因此不新增领域模块间依赖。
            //    未注册(序位 61 未加载)时返回 0 ⇒ 队伍号 = 10000 + 0, 与"字段恒 0"等价。
            // ⚠️ 该队伍号的**唯一消费方**(`Object.cpp:1603` 的盲打对阵隐身)在新核心不可达,
            //    见 PvP.h [已知差异 3] —— 字段照写, 但效果不可表达。
            player->SetUInt32Value(PLAYER_DUEL_TEAM,
                PVP_DUEL_TEAM_BASE_FACTION + uint32(sReq->GetFaction(player)));
            break;

        case PVP_AREA_GUILD:
            // 旧核心: `GUILD_DUEL + player->GetGuildId()`。无公会时 `GetGuildId()` = 0
            // ⇒ 队伍号 = 20000(仍是"非 0 号", 与清零分支区分得开), 旧核心如此。
            player->SetUInt32Value(PLAYER_DUEL_TEAM,
                PVP_DUEL_TEAM_BASE_GUILD + player->GetGuildId());
            break;

        default:
            // 旧核心的 switch 没有 default; `PVP_TYPE_NONE` / 安全区 / 自由PVP 都落在这里
            // (它们的效果全部由"半 2"的 FFA/圣域段完成, 不在这里写队伍号)。
            break;
    }
}

// ==================================================================================================
// 半 2: 旧 `Player::UpdateArea` 里的自定义 FFA / 圣域段(每次 UpdateArea 都重算)
// ==================================================================================================

void PvP::ReassertAreaPvPState(Player* player)
{
    uint32 const zone = player->GetZoneId();
    uint32 const area = player->GetAreaId();

    PvPAreaRule rule;

    // 没有自定义行 ⇒ 什么都不做。这不是"漏掉", 而是**精确等价**:
    //   旧核心的公式是"核心自身判据 **或** 自定义类型", 自定义类型为 NONE 时右半为假
    //   ⇒ 结果与核心自己算的完全相同(核心已在 `PlayerUpdates.cpp:1228/1234-1242` 写好)。
    if (!FindAreaRule(zone, area, rule))
        return;

    bool const customFfa = (rule.type == PVP_AREA_FFA ||
                            rule.type == PVP_AREA_NO_GROUP_FFA ||
                            rule.type == PVP_AREA_CUSTOM_FACTION);

    if (customFfa)
    {
        // 旧核心: `pvpInfo.IsInFFAPvPArea = (area->flags & AREA_FLAG_ARENA) || (pvpType == FFA 之类)`。
        // 核心已经把"竞技场天然 FFA"那一半写好了(它在 `UpdateArea` 里刚覆盖过), 这里只补
        // 自定义那一半 ⇒ **只置 true, 绝不置 false**(置 false 会把竞技场的 FFA 状态清掉)。
        player->pvpInfo.IsInFFAPvPArea = true;

        // 旧核心调的是 `UpdatePvPState(true)`, 而旧签名是 `void UpdatePvPState(bool onlyFFA = false)`
        // (`Player.cpp:2369`), 实现里 FFA 段之后紧跟 `if (onlyFFA) return;` ⇒ `true` = **只更新 FFA 段**。
        // 新核心把这个形参拆成了实体函数(`UpdatePvPState()` 的第一句就是 `UpdateFFAPvPState()`),
        // 所以这里直接调 FFA 那半, 语义逐位对应。
        // ✔ 附带覆盖: 旧核心"离开 FFA 区域后清理无效攻击者/停手"那段(`UpdateArea` 里的
        //    `if (oldFFAPvPArea && !IsInFFAPvPArea)` 块)在新核心被合并进了 `UpdateFFAPvPState()`
        //    的 `else if (IsFFAPvP())` 分支 ⇒ 调它一次同时覆盖两处, 不需要另写。
        // (新核心无参默认 `reset = true`, 与旧核心 FFA 段的"清/置都管"一致。)
        // ⚠️ "另一段"(敌对区域判定)不在本序位处理: 新核心在本帧更后面还有一句
        //    `PlayerUpdates.cpp:1337 UpdatePvPState()`, 与旧核心 `UpdateZone` 尾部那句
        //    `UpdatePvPState()` 位置一致 ⇒ 由核心自己收口。
        player->UpdateFFAPvPState();
    }

    if (rule.type == PVP_AREA_SANCTUARY)
    {
        // 旧核心: `if (area->IsSanctuary() || pvpType == PVP_TYPE_SANCTUARY)` 三连
        // ⇒ 核心已按 `area->IsSanctuary()` 写好真·圣域那一半, 这里补自定义那一半。
        player->SetByteFlag(UNIT_FIELD_BYTES_2, 1, UNIT_BYTE2_FLAG_SANCTUARY);
        player->pvpInfo.IsInNoPvPArea = true;

        // ⚠️ 旧核心此处是**无条件** `CombatStopWithPets()`; 新核心自己的真·圣域分支带
        //    `if (!duel && GetCombatManager().HasPvPCombat())` 守卫(`PlayerUpdates.cpp:1238`)。
        //    本分支**跟随旧核心的无条件调用**: 那是新核心对"真·圣域"的处置, 不属于本序位要
        //    迁移的自定义安全区语义(改动会变成"新行为")。实际可达性极低(配置上把比武场地
        //    标成安全区才会与序位 63 的决斗重叠), 已在 features.txt 登记。
        player->CombatStopWithPets();
    }
}

// ==================================================================================================
// 最大生命夹取(旧 `StatSystem.cpp:320-327`)
//
// 旧核心原文(在 `Player::UpdateMaxHealth` 里, 夹取顺序 = 先下限、后上限, 最后才是 p_hpLimit):
//     uint32 minHp = sPvP->GetMinHp(GetZoneId(), GetAreaId());
//     uint32 maxHp = sPvP->GetMaxHp(GetZoneId(), GetAreaId());
//     if (value < minHp)              value = minHp;      // 可**抬高**(下限是"保底")
//     if (maxHp != 0 && value > maxHp) value = maxHp;      // maxHp == 0 表示"不限"
// ⇒ 新核心把钩子开在同一个位置(算完、`SetMaxHealth` 之前), 逐字搬运即可。
// ⚠️ 与 mod-zh-combat CharMod 的 `p_hpLimit` 夹取共用同一个钩子 ⇒ **执行顺序 = 模块注册顺序**,
//    不可控, 见 PvP.h [已知差异 5]。
// ==================================================================================================

void PvP::ClampMaxHealth(Player* player, float& value)
{
    uint32 minHp = 0;
    uint32 maxHp = 0;

    if (!FindHpClamp(player->GetZoneId(), player->GetAreaId(), minHp, maxHp))
        return;

    if (value < float(minHp))
        value = float(minHp);

    if (maxHp != 0 && value > float(maxHp))
        value = float(maxHp);
}

// ==================================================================================================
// 拦组队邀请(旧 `GroupHandler.cpp:148-158`)
// ==================================================================================================

bool PvP::CanGroupInvite(Player* inviter, std::string& memberName) const
{
    // 旧核心在 `HandleGroupInviteOpcode` 里判**两侧**的区域(逐字顺序: 先被邀请方, 后邀请方),
    // 并各发一条不同的提示。新钩子 `OnPlayerCanGroupInvite(player, membername)`
    // (`GroupHandler.cpp:89`)给的只有"邀请方 + 被邀请者**名字**"⇒ 按名反查一次。
    // ⚠️ 核心在调钩子之前已按名解析出非空的 `invitedPlayer`(`GroupHandler.cpp:80-85`),
    //    所以这里绝大多数情况都能解析到; 解析不到(同名歧义/恰好离线)时**放行**,
    //    由核心自己继续按名判空 —— 与旧核心"解析不到 = 根本走不到这段"的最终观感一致。
    Player* invited = ObjectAccessor::FindPlayerByName(memberName, false);

    if (!invited)
        return true;

    // ① 被邀请方处在"禁止组队"区域
    if (!EnableGroup(invited->GetZoneId(), invited->GetAreaId()))
    {
        // ⚠️ 新核心 `WorldSession` **没有** `SendNotification`(旧核心有) ⇒ 一律走
        //    `ChatHandler(session).SendNotification(...)`(与 mod-zh-combat/AntiFarm、
        //    mod-zh-economy/Lottery 同款)。这里显式包 `std::string_view` 是为了选中
        //    **非模板**重载(`Chat.h:52`), 免得 `char const*` 落进 `SendNotification(fmt, ...)`
        //    模板去跑一遍 fmt 解析(文案里没有 `{}`, 但没必要留这个隐患)。
        // ⚠️ `ChatHandler::SendNotification` 内部直接 `m_session->SendPacket(...)`(`Chat.cpp:120`),
        //    **不判空** —— 本路径的 `inviter` 是钩子给的在线玩家, session 必非空。
        ChatHandler(inviter->GetSession()).SendNotification(std::string_view(PVP_MSG_TARGET_BLOCKED));
        return false;
    }

    // ② 邀请方处在"禁止组队"区域
    if (!EnableGroup(inviter->GetZoneId(), inviter->GetAreaId()))
    {
        ChatHandler(inviter->GetSession()).SendNotification(std::string_view(PVP_MSG_SELF_BLOCKED));
        return false;
    }

    return true;
}

// ==================================================================================================
// 击杀奖励(旧 `Custom/Other/killstreak.cpp:182`; 见 PvP.h "跨序位 [留下]")
// ==================================================================================================

void PvP::RewOnKill(Player* killer, Player* victim) const
{
    // 旧核心取的是**击杀者**所在的 (zone, area)(`pKiller->GetZoneId()` / `GetAreaId()`)。
    PvPAreaRule rule;

    if (!FindAreaRule(killer->GetZoneId(), killer->GetAreaId(), rule))
        return;

    // 旧核心: 事件组为**空** ⇒ 无条件发放; 否则**任一**事件处于激活态即发放。
    //   ⚠️ 旧实现先把 `valid` 置为 `empty()`, 再无条件扫完整个事件组(无 `break`)。
    //      本实现加 `break` —— 判据是纯函数 `IsActiveEvent`, 无副作用 ⇒ 结果逐位一致。
    bool valid = rule.eventData.empty();

    for (uint32 eventId : rule.eventData)
    {
        if (sGameEventMgr->IsActiveEvent(uint16(eventId)))
        {
            valid = true;
            break;
        }
    }

    if (!valid)
        return;

    // 两份 `_模板_奖励`(framework 统一发放): 击杀者一份、被杀者一份。
    // 旧核心两句之间没有判空 ⇒ `Rew(player, 0)` 是被允许的(模板 0 视为"该侧无奖励",
    // framework 的 `Rew` 内部对 0 是 no-op), 本实现照留在原位、不加"!= 0"的短路,
    // 以免将来有人把 0 当"有效模板"时行为不一致。
    sRew->Rew(killer, rule.killRewId);
    sRew->Rew(victim, rule.killedRewId);
}
