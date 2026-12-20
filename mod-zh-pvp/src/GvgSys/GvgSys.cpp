// ==================================================================================================
// mod-zh-pvp / B7 · 序位 62 GvgSys(公会战) —— 业务层实现
//
// 旧核心: `Custom/GvgSys/GvgSys.{h,cpp}`(h 79 行 + cpp 758 行, 全活) + 加在 `Player` 上的
// 4 个成员函数 / 6 个字段 + 加在 `Unit::DealDamage` / `Player::Update` / `Player::UpdateArea` /
// `World::Update` / `GameEventMgr::Start|StopEvent` / `DataLoader::LoadAll` 里的 7 处直调。
// 旧侵入面 -> 新落点的完整对照见 `GvgSys.h` 文件头; 本文件只补**实现级**的决策。
//
// ★ 启用性考古(三层全活, 不是"死序位")
// --------------------------------------------------------------------------------------------------
//   * 装载: `DataLoader.cpp:273` 在 `LoadAll()` 内调 `sGvgSys->LoadgvgSys()`;
//   * 注册: `ScriptLoader.cpp:181/920` 声明并调用 `AddSC_GvgSys()`, 体内 `new GCnpcsay()`
//           (CreatureScript, 脚本名 `gvg_npc` —— 与线上 `creature_template.ScriptName` 的隐式契约);
//   * 消费: `World.cpp:2208`(1 秒心跳) / `Player.cpp:2400`(玩家 tick) / `Player.cpp:8281`
//           (区域切换) / `Unit.cpp:866`(伤害累计) / `GameEventMgr.cpp:150/208`(开战/收工) /
//           `Player.cpp:18758`(登录读 `_xlchar`) —— 七处全是活路径。
//
// ★ 刻意的取舍(见 GvgSys.h 的"已知死路径"与"刻意不修")
// --------------------------------------------------------------------------------------------------
//   * `inguildtime` / `lqguildtime` 照读 `_xlchar` 而不写死 0 ⇒ 与旧核心逐位一致;
//   * 伤害累计在决斗钳位上的窄差分如实登记为 [已知差异], **不**复制核心的决斗逻辑;
//   * "每日收益"那条恒假的门槛照写, `lqguildtime = now` 那行因此不可达 —— 也照写(不留坑)。
// ==================================================================================================

#include "GvgSys.h"

#include <algorithm>
#include <ctime>

#include "Chat.h"
#include "CharacterCache.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Guild.h"
#include "GuildMgr.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "MyString.h"          // sString->GetText / Format(GVG_STR_*) —— mod-zh-base 序位 1
#include "ObjectMgr.h"
#include "Pet.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "ScriptedGossip.h"
#include "SharedDefines.h"     // TEAM_ALLIANCE / TEAM_HORDE / RACE_HUMAN / RACE_ORC
#include "Util.h"              // secsToTimeString
#include "World.h"
#include "WorldSessionMgr.h"

namespace
{

// 旧 `GCtijiao` / `GCsy` 里反复出现的分隔条(一条 1x200 的空白贴图)。
constexpr char const* kSeparator = "|TInterface\\BUTTONS\\WHITE8X8.blp:1:200|t";

// 物品图标查不到时的兜底图标名(旧 `GCtijiao` 的 `else` 分支里写死的那个)。
constexpr char const* kFallbackItemIcon = "Ability_Racial_PackHobgoblin";

// 旧 `GCtijiao` 里那串"城主/公会"配色(标题红 + 数值橙 + 复位)。
constexpr char const* kTitleColor = "|cFF0000CC";
constexpr char const* kValueColor = "|cFF9900CC";
constexpr char const* kColorReset = "|r";

// 旧 `sizeof(char) * 800` 那个固定缓冲的对位物 —— 改成 std::string 后不再需要缓冲, 但保留这个
// 常量只为在注释里标明"旧实现的文本长度上限", 不参与任何逻辑。
// (缺陷 [3]: 旧实现是 `new char[800]` + `sprintf` ⇒ 拼接结果超限即堆溢出, 可被公会名/物品名撑爆。)

// 把旧 `areaids` 那个 `'#'` 分隔的数字串解析成集合(旧核心有 5 处逐字相同的解析代码, 见缺陷 [4])。
// ⚠️ 旧实现用 `atol(*i)` 且**不判空** ⇒ 串尾的 `#` 会产生一个空 token 并被解析成 0, 把不存在的
//    area 0 塞进集合。本实现跳过空 token, 顺带修掉这份脏数据(真正的 area 0 不存在, 行为无差异)。
std::set<uint32> ParseAreaIds(std::string const& raw)
{
    std::set<uint32> ids;

    size_t start = 0;
    while (start <= raw.size())
    {
        size_t const pos = raw.find('#', start);
        std::string const token = raw.substr(start,
            pos == std::string::npos ? std::string::npos : pos - start);

        if (!token.empty())
        {
            uint32 const id = uint32(atoi(token.c_str()));
            if (id)
                ids.insert(id);
        }

        if (pos == std::string::npos)
            break;

        start = pos + 1;
    }

    return ids;
}

// 旧 `GCtijiao` / `GCsy` 的"城主/会长"那一行都要按 GUID 查角色名。
// 旧 `sObjectMgr->GetPlayerNameByGUID(guid, out)` 在新核心已挪到角色缓存(CharacterCache)。
std::string PlayerNameByGuid(ObjectGuid guid)
{
    std::string name;
    sCharacterCache->GetCharacterNameByGuid(guid, name);
    return name;
}

// 公会名(Guild 可能已被解散 ⇒ 返回空串; 旧核心靠调用点判空, 这里统一收口)。
std::string GuildName(uint32 guildId)
{
    if (!guildId)
        return "";

    if (Guild* guild = sGuildMgr->GetGuildById(guildId))
        return guild->GetName();

    return "";
}

} // namespace

// ==================================================================================================
//  装载(世界库 `_活动_公会战` + 角色库 `GuildvsGuild` 的唯一一行)
// ==================================================================================================

void GvgSys::Load()
{
    // 旧 `GvgSys.cpp:130 Vgvgconf.clear()` + 逐行 insert。这里先装到局部容器, 最后一次换入 ——
    // 查询失败时保留上一份配置(旧核心会先 clear 再查, 查不到 = 配置全空)。
    std::map<uint32, GvgConf> loaded;

    // 旧 `GvgSys.cpp:131`。该表在旧核心**只有中文名、没有 CONFIG_ZHCN_DB 分支**
    // ⇒ 中文名就是线上真实表名(CONVENTIONS.md §4.6 的 12 张之一), 零迁移。
    // ⚠️ 列名与列序必须与 `sql/base/mod_zh_pvp_world.sql` 的建表列序一致(verify_module.py 第 [6] 项):
    //      0 id / 1 mapid / 2 m_x / 3 m_y / 4 m_z / 5 m_o
    //      6 min_x / 7 max_x / 8 min_y / 9 max_y / 10 min_z / 11 max_z / 12 areaids / 13 itemid
    if (QueryResult result = WorldDatabase.Query(
            "SELECT `id`,`mapid`,`m_x`,`m_y`,`m_z`,`m_o`,"
            "`min_x`,`max_x`,`min_y`,`max_y`,`min_z`,`max_z`,`areaids`,`itemid` FROM `_活动_公会战`"))
    {
        do
        {
            Field* fields = result->Fetch();

            GvgConf conf;
            conf.id    = fields[0].Get<uint32>();
            conf.mapid = fields[1].Get<uint32>();
            conf.m_x   = fields[2].Get<float>();
            conf.m_y   = fields[3].Get<float>();
            conf.m_z   = fields[4].Get<float>();
            conf.m_o   = fields[5].Get<float>();
            conf.min_x = fields[6].Get<float>();
            conf.max_x = fields[7].Get<float>();
            conf.min_y = fields[8].Get<float>();
            conf.max_y = fields[9].Get<float>();
            conf.min_z = fields[10].Get<float>();
            conf.max_z = fields[11].Get<float>();
            conf.areaIds = ParseAreaIds(fields[12].Get<std::string>());
            conf.itemId  = fields[13].Get<uint32>();

            // 重复 id **先到先得** —— 与旧核心 `Vgvgconf.insert(value_type(...))` 同语义。
            // ⚠️ 不能用 `loaded[id] = conf`(operator[] 是"后到覆盖先到", 与旧核心相反)。
            loaded.emplace(conf.id, std::move(conf));
        } while (result->NextRow());
    }

    // 旧 `GvgSys.cpp:163-174`: 占领方 / 挑战者 / 占领时间 存在角色库 `GuildvsGuild` 的**唯一一行**
    // (guid = 1)。该表在旧核心只有英文名、**全仓搜不到任何 DDL** ⇒ 沿用英文原名、零迁移;
    // DDL 由本模块的 `mod_zh_pvp_characters.sql` 提供(2026-09-21 由 verify_exempt 改判为建表),
    // 列名由代码反推、主键为推测(单行语义要求唯一键), 详见该文件「存量表」段。
    uint32 occupier = 0;
    uint32 challenger = 0;
    uint32 occupierSince = 0;
    if (QueryResult result = CharacterDatabase.Query(
            "SELECT `guild1`,`guild2`,`data` FROM `GuildvsGuild` WHERE `guid` = 1"))
    {
        // ⚠️ 旧核心写成 `result->Fetch()[0]` / `[1]` / `[2]` 三次(每次都是同一行的重取, 不推进)。
        //    这里取一次 Field* 再读三列, 结果完全相同。
        Field* fields = result->Fetch();
        occupier      = fields[0].Get<uint32>();
        challenger    = fields[1].Get<uint32>();
        occupierSince = fields[2].Get<uint32>();
    }
    else
    {
        // ⚠️ 更正(2026-09-22): 本分支**只在"表存在但 0 行"时才会走到** ——
        //   旧注释写的"走到这个分支 = 模块 SQL 没导入"是**错的**: 表不存在时
        //   `MySQLConnection::_Query` 在 `mysql_query` 失败后调 `_HandleMySQLErrno`,
        //   `ER_NO_SUCH_TABLE` 落到 `case ER_NO_SUCH_TABLE`(MySQLConnection.cpp:628-635)
        //   ⇒ **LOG_FATAL + ABORT() 直接终止进程** ⇒ worldserver 起不来, 根本走不到这里。
        //   ⇒ 本表**必须存在**(DDL 已并入 `mod_zh_pvp_characters.sql` 的「存量表」段)。
        //   ⚠️ 观测效果: "表存在但只有默认值 0 的行" 与 "表不存在" 本模块都按全 0 处理,
        //      但后者的真实后果是**开不了服**(不是"按 0 处理")。
        LOG_INFO("server.loading", ">> `GuildvsGuild` 表内无数据, 序位 62 的公会战占领方按全 0 处理。");
    }
    // 旧核心的 `else` 分支会 `INSERT INTO GuildvsGuild (guid) VALUES ('1')` 补一行。
    // ⚠️ 本实现**不做**这次插入: 它属于"给这张表建初始行"的职责, 不是迁移职责
    //    (见 mod_zh_pvp_characters.sql 该表的注释)。不插的观测效果完全相同 ——
    //    查不到行 ⇔ 三个值都是 0 ⇔ 那行存在但三列全是默认值 0。

    // 战场定义(id = 3)的预解析(缺陷 [4]): 旧核心把 areaids 存成字符串, 有 5 处逐字相同的
    // `Tokenizer(areaids, '#')` + `std::set` 重建, 其中一处 (`IsInAreaGC`) 在**每一次伤害事件**
    // 上都会跑。这里在装载期解析一次。
    std::set<uint32> zoneAreas;
    bool   zoneValid = false;
    float  zoneMinX = 0.0f, zoneMaxX = 0.0f;
    float  zoneMinY = 0.0f, zoneMaxY = 0.0f;
    float  zoneMinZ = 0.0f, zoneMaxZ = 0.0f;
    if (auto const itr = loaded.find(GVGCONF_ZONE); itr != loaded.end())
    {
        zoneValid = true;
        zoneAreas = itr->second.areaIds;
        zoneMinX  = itr->second.min_x;
        zoneMaxX  = itr->second.max_x;
        zoneMinY  = itr->second.min_y;
        zoneMaxY  = itr->second.max_y;
        zoneMinZ  = itr->second.min_z;
        zoneMaxZ  = itr->second.max_z;
    }
    else
    {
        // 缺陷 [1] 的"早发现"侧: 旧核心要到开战/心跳时才空指针崩, 这里装载即告警。
        LOG_WARN("server.loading",
            ">> `_活动_公会战` 缺少 id = {} 的战场定义行(areaids/矩形/每日收益物品都在该行)"
            " —— 公会战将无法开战(不会崩服, 见 GvgSys.h 缺陷 [1])。", GVGCONF_ZONE);
    }

    size_t count = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);

        m_configs = std::move(loaded);

        m_zoneAreas = std::move(zoneAreas);
        m_zoneValid = zoneValid;
        m_zoneMinX  = zoneMinX;  m_zoneMaxX = zoneMaxX;
        m_zoneMinY  = zoneMinY;  m_zoneMaxY = zoneMaxY;
        m_zoneMinZ  = zoneMinZ;  m_zoneMaxZ = zoneMaxZ;

        m_occupierGuild   = occupier;
        m_challengerGuild = challenger;
        m_occupierSince   = occupierSince;

        // 旧核心只在构造函数里清零 GCpoint / GCevent; `.reload config` 会把它们连带清掉是
        // 旧核心没有的行为 —— 这里**不**清(配置重载不该打断进行中的公会战)。
        count = m_configs.size();
    }

    LOG_INFO("server.loading", ">> 已装载 {} 条公会战配置; 当前占领方公会 = {}, 挑战者 = {}。",
        count, occupier, challenger);
}

// ==================================================================================================
//  配置 / 开关的小工具
// ==================================================================================================

GvgConf const* GvgSys::FindLocked(uint32 id) const
{
    auto const itr = m_configs.find(id);
    return itr != m_configs.end() ? &itr->second : nullptr;
}

uint32 GvgSys::Sv(SwithTypes type)
{
    // 旧核心在调用点做隐式 `int32 -> uint32` 转换, 这里把转换收口到一处(行为等价)。
    return uint32(sSwitch->GetValue(type));
}

// ==================================================================================================
//  角色状态容器
// ==================================================================================================

GvgPlayerState& GvgSys::StateLocked(ObjectGuid guid)
{
    return m_players[guid];
}

GvgPlayerState const* GvgSys::FindStateLocked(ObjectGuid guid) const
{
    auto const itr = m_players.find(guid);
    return itr != m_players.end() ? &itr->second : nullptr;
}

void GvgSys::OnLogin(Player* player)
{
    // 旧 `Player.cpp:18758-18765` 是在 `Player::LoadFromDB` 里与序位 63 CharPvpTop **共用同一条**
    // `SELECT top,toptitle,lasttop,inguildtime,lqguildtime FROM _xlchar WHERE guid = %u`。
    //
    // ★ 2026-09-20 序位 63 落地后, 那条查询已**收归 CharPvpTop 的登录装载口**(它是 `_xlchar`
    //   的唯一读写方), 本序位所需的 `inguildtime` / `lqguildtime` 由它通过 `SetGuildTimes` 推过来
    //   ⇒ 这里**不再查库**, 只保证状态条目存在。
    //
    // ⚠️ 用 `try_emplace`(缺失才建、已存在不动)而不是 `StateLocked`: 这样**两个 OnPlayerLogin
    //    谁先跑都对** —— 先跑的那个建条目, 后跑的 `SetGuildTimes` 把两列补进去;
    //    反过来先 `SetGuildTimes` 再 `OnLogin` 也不会把那两列重置掉。
    std::lock_guard<std::mutex> guard(m_mutex);
    m_players.try_emplace(player->GetGUID());
}

void GvgSys::SetGuildTimes(ObjectGuid guid, uint32 joinTime, uint32 rewardTime)
{
    // [跨序位] 由序位 63 CharPvpTop 在登录读 `_xlchar` 之后调用(见 GvgSys.h 该函数说明)。
    // ⚠️ 这两列在旧核心**从来没有任何写入方**(见 GvgSys.h "★ 已知死路径 1")⇒ 恒为 0。
    //    这里照存而**不**写死 0, 是为了不引入"看不见的差异"(线上库是否被人工改过无法从仓库证实)。
    std::lock_guard<std::mutex> guard(m_mutex);
    GvgPlayerState& state = StateLocked(guid);
    state.guildJoinTime  = joinTime;
    state.lastRewardTime = rewardTime;
}

void GvgSys::OnLogout(Player* player)
{
    // 旧核心**没有**这一步 —— 那 6 个字段挂在 `Player` 对象上, 对象销毁即随之消失。
    // 改成模块自管容器后必须自己回收, 否则 ObjectGuid 键会越积越多(典型的"手动 GC"问题)。
    std::lock_guard<std::mutex> guard(m_mutex);
    m_players.erase(player->GetGUID());
}

void GvgSys::PersistOccupierLocked(bool writeTime)
{
    // 旧核心在 5 处各写一遍同一条 `UPDATE GuildvsGuild ...`(见 GvgSys.h 该函数说明);
    // 这里收敛成一处, 把"要不要动 `data` 列"变成显式参数 —— 该列只在"新取得这座城"时更新。
    if (writeTime)
        CharacterDatabase.Execute(
            "UPDATE `GuildvsGuild` SET `guild1` = {}, `guild2` = {}, `data` = {} WHERE `guid` = 1",
            m_occupierGuild, m_challengerGuild, m_occupierSince);
    else
        CharacterDatabase.Execute(
            "UPDATE `GuildvsGuild` SET `guild1` = {}, `guild2` = {} WHERE `guid` = 1",
            m_occupierGuild, m_challengerGuild);
}

// ==================================================================================================
//  场内判定
// ==================================================================================================

bool GvgSys::IsInZoneArea(Player* player) const
{
    // 旧 `GvgSys.cpp:221-243 IsInAreaGC` —— 只判"area 在不在配置的集合里", 无副作用。
    // 这是**每次伤害事件**都会走的路(旧 `Unit.cpp:866`), 所以这里必须是纯查找。
    std::lock_guard<std::mutex> guard(m_mutex);

    if (!m_zoneValid)
        return false;

    return m_zoneAreas.find(player->GetAreaId()) != m_zoneAreas.end();
}

bool GvgSys::IsInZoneBox(Player* player)
{
    // 旧 `GvgSys.cpp:245-293 IsInDistGC`: 先要求存活, 再要求 area 命中, 最后看矩形;
    // 并且顺带维护 `goindisc` / `livedisc` 两个"是否已经提示过"的标志。
    if (!player->IsAlive())
        return false;

    // ⚠️ 临界区里**只**做读改写, 提示消息放到锁外发(并发红线)。
    enum Notice { NOTICE_NONE, NOTICE_ENTER, NOTICE_LEAVE };
    Notice notice = NOTICE_NONE;
    bool inBox = false;

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        if (!m_zoneValid)
            return false;

        if (m_zoneAreas.find(player->GetAreaId()) == m_zoneAreas.end())
        {
            // 旧: 不在区域 ⇒ `livedisc = true; goindisc = false;` 并返回 false(**不发提示**)。
            GvgPlayerState& state = StateLocked(player->GetGUID());
            state.leftArea = true;
            state.inArea   = false;
            return false;
        }

        inBox = player->GetPositionX() >= m_zoneMinX && m_zoneMaxX >= player->GetPositionX()
             && player->GetPositionY() >= m_zoneMinY && m_zoneMaxY >= player->GetPositionY()
             && player->GetPositionZ() >= m_zoneMinZ && m_zoneMaxZ >= player->GetPositionZ();

        GvgPlayerState& state = StateLocked(player->GetGUID());
        if (inBox)
        {
            if (!state.inArea)
            {
                state.inArea   = true;
                state.leftArea = false;
                notice = NOTICE_ENTER;
            }
        }
        else
        {
            if (!state.leftArea)
            {
                notice = NOTICE_LEAVE;
                state.leftArea = true;
                state.inArea   = false;
            }
        }
    }

    if (notice == NOTICE_ENTER)
        ChatHandler(player->GetSession()).PSendSysMessage(
            "进入工会战区域,现在攻击模式为其他公会成员");
    else if (notice == NOTICE_LEAVE)
        ChatHandler(player->GetSession()).PSendSysMessage("离开工会战区域");

    return inBox;
}

// ==================================================================================================
//  玩家 tick(旧 `Player.cpp:2400-2419`)、区域切换(旧 `Player.cpp:8281-8308`)
// ==================================================================================================

bool GvgSys::IsNearZoneNpc(Player* player) const
{
    // 旧 `GvgSys.cpp:90-108 Player::IsInDistGCNPC`。
    if (!player->GetGuild())
        return false;

    // ⚠️ 旧核心的编号对照是**反的**(变量名误导): `FindNearestCreature(GVG_117)` 配
    //    `GetGuildId() == getGuildId2()`, `(GVG_116)` 配 `getGuildId1()`。
    //    语义别名已按正确的用途命名(见 GvgSys.h 的 SW_NPC_* 注释), 这里照原编号用。
    uint32 const npcAttacker = Sv(SW_NPC_ATTACKER);   // 旧 GVG_117 —— 攻城方接引
    uint32 const npcDefender = Sv(SW_NPC_DEFENDER);   // 旧 GVG_116 —— 占领方接引

    uint32 occupier = 0;
    uint32 challenger = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        occupier   = m_occupierGuild;
        challenger = m_challengerGuild;
    }

    uint32 const guildId = player->GetGuildId();

    if (player->FindNearestCreature(npcAttacker, 2.0f) && guildId == challenger)
        return true;

    if (player->FindNearestCreature(npcDefender, 2.0f) && guildId == occupier)
        return true;

    return false;
}

void GvgSys::TryTeleportFromNpc(Player* player)
{
    // 旧 `GvgSys.cpp:110-126 Player::IsInDistTELENPC`(名为 Is*, 实为"靠近就随机传送")。
    if (!player->GetGuild())
        return;

    uint32 const npcTeleport = Sv(SW_NPC_TELEPORT);

    uint32 challenger = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        challenger = m_challengerGuild;
    }

    if (player->GetGuildId() != challenger)
        return;

    if (!player->FindNearestCreature(npcTeleport, 3.0f))
        return;

    // ⚠️ `urand` 的位置必须与旧核心一致(在"公会/距离"两道判断**之后**) —— 否则会改变
    //    全局随机序列的消耗次数, 进而影响同 tick 里其它玩法(旧核心的随机是全局共享流)。
    uint32 const roll = urand(GVGCONF_TELEPORT_MIN, GVGCONF_TELEPORT_MAX);

    GvgConf dest;
    bool hasDest = false;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (GvgConf const* conf = FindLocked(roll))
        {
            dest = *conf;
            hasDest = true;
        }
    }

    if (hasDest)
        player->TeleportTo(dest.mapid, dest.m_x, dest.m_y, dest.m_z, dest.m_o);
}

void GvgSys::OnPlayerTick(Player* player)
{
    // 旧 `Player.cpp:2400-2419`: `if (GCevent) { if (IsInDistGCNPC()) {...}; IsInDistTELENPC(); }`
    if (!IsEventActive())
        return;

    if (IsNearZoneNpc(player))
    {
        // 旧: 靠近接引 NPC ⇒ 按公会归属传去自己那一方的出生点。
        GvgConf defender, attacker;
        bool hasDefender = false;
        bool hasAttacker = false;
        uint32 occupier = 0;
        uint32 challenger = 0;
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            occupier   = m_occupierGuild;
            challenger = m_challengerGuild;
            if (GvgConf const* conf = FindLocked(GVGCONF_DEFENDER_START))
            {
                defender = *conf;
                hasDefender = true;
            }
            if (GvgConf const* conf = FindLocked(GVGCONF_ATTACKER_START))
            {
                attacker = *conf;
                hasAttacker = true;
            }
        }

        uint32 const guildId = player->GetGuildId();
        if (hasDefender && guildId == occupier)
            player->TeleportTo(defender.mapid, defender.m_x, defender.m_y, defender.m_z, defender.m_o);
        else if (hasAttacker && guildId == challenger)
            player->TeleportTo(attacker.mapid, attacker.m_x, attacker.m_y, attacker.m_z, attacker.m_o);
    }

    TryTeleportFromNpc(player);
}

void GvgSys::OnPlayerAreaChange(Player* player, uint32 newArea, uint32 oldArea)
{
    // 旧 `Player.cpp:8281-8308`(在 `Player::UpdateArea(newArea)` 内, `lastareaid` 即 oldArea)。
    enum Decision { DECISION_NONE, DECISION_ENTER, DECISION_LEAVE };

    Decision decision = DECISION_NONE;
    bool zoneConfigured = false;
    bool eventActive = false;
    uint32 guildId = 0;
    uint32 occupier = 0;
    uint32 challenger = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        zoneConfigured = m_zoneValid;
        if (zoneConfigured)
        {
            bool const newInZone = m_zoneAreas.find(newArea) != m_zoneAreas.end();
            bool const oldInZone = m_zoneAreas.find(oldArea) != m_zoneAreas.end();

            if (newInZone)
                decision = DECISION_ENTER;
            else if (oldInZone)
                decision = DECISION_LEAVE;

            eventActive = m_eventActive.load(std::memory_order_relaxed);
            occupier   = m_occupierGuild;
            challenger = m_challengerGuild;
        }
    }

    if (!zoneConfigured || decision == DECISION_NONE)
        return;

    if (decision == DECISION_LEAVE)
    {
        // 旧: `else if (moderators.find(lastareaid) != end()) GCPlayerInTeam(false);`
        ApplyTeamAppearance(player, false);
        return;
    }

    // 进入公会战区域。
    guildId = player->GetGuildId();
    if (eventActive)
    {
        // 旧: `if (IsGCevent()) { if (IsGuildvsGuild()) { if (本公会 == 占领方 || == 挑战者) GCPlayerInTeam(true); } }`
        bool const isParticipant = (guildId == occupier || guildId == challenger);
        if (occupier && challenger && isParticipant)
            ApplyTeamAppearance(player, true);
    }
    else
    {
        // 旧: 活动没开 ⇒ 提示 + 传送回家绑定点(该地图此时"关闭中")。
        ChatHandler(player->GetSession()).SendNotification("公会战区域地图关闭中。");
        player->TeleportTo(player->m_homebindMapId, player->m_homebindX, player->m_homebindY,
            player->m_homebindZ, player->GetOrientation());
    }
}

// ==================================================================================================
//  阵营外观(旧 `Player::GCPlayerInTeam` + `Player::GetGcRaceOrRace`)
// ==================================================================================================

uint8 GvgSys::ResolveRace(Player* player, bool action)
{
    // 旧 `GvgSys.cpp:49-88 Player::GetGcRaceOrRace`。
    // ⚠️ 名字像取值口, 其实**有副作用**(加/删两枚外观光环)。保留原样(见 GvgSys.h"刻意不修")。
    uint32 occupier = 0;
    uint32 challenger = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        occupier   = m_occupierGuild;
        challenger = m_challengerGuild;
    }

    uint32 const auraDefender = Sv(SW_AURA_DEFENDER);
    uint32 const auraAttacker = Sv(SW_AURA_ATTACKER);

    uint8 playerRace = player->getRace();
    uint32 const guildId = player->GetGuildId();

    if (occupier == guildId)   // 占领方变联盟
    {
        if (player->GetTeamId() == TEAM_HORDE)
            playerRace = RACE_HUMAN;
        else
            playerRace = player->getRace();

        if (auraDefender && action)
            player->AddAura(auraDefender, player);
    }

    if (challenger == guildId) // 挑战方变部落
    {
        if (player->GetTeamId() == TEAM_ALLIANCE)
            playerRace = RACE_ORC;
        else
            playerRace = player->getRace();

        if (auraAttacker && action)
            player->AddAura(auraAttacker, player);
    }

    if (!action)
    {
        // 旧: 离场时无条件摘掉两枚光环(不判"当前阵营是本方还是对方")。
        if (auraDefender)
            player->RemoveAurasDueToSpell(auraDefender);
        if (auraAttacker)
            player->RemoveAurasDueToSpell(auraAttacker);
    }

    return playerRace;
}

void GvgSys::ApplyTeamAppearance(Player* player, bool action)
{
    // 旧 `GvgSys.cpp:27-47 Player::GCPlayerInTeam`。
    if (action)
    {
        // 旧: `if (isfirstingvg) { isfirstingvg = false; m_playereventdam[GVG_109] = 0; }`
        // ⇒ "本次事件里第一次进场时把伤害计数清零"(上一轮结算后置的标记)。
        std::lock_guard<std::mutex> guard(m_mutex);
        GvgPlayerState& state = StateLocked(player->GetGUID());
        if (state.firstInGvg)
        {
            state.firstInGvg = false;
            state.eventDamage[Sv(SW_EVENT_ID)] = 0;
        }
    }

    uint8 const race = ResolveRace(player, action);

    ChrRacesEntry const* raceEntry = sChrRacesStore.LookupEntry(race);
    if (raceEntry && action)
        player->SetFaction(raceEntry->FactionID);
    else
        player->SetFactionForRace(player->getRace());

    if (Pet* pet = player->GetPet())
        pet->SetFaction(player->GetFaction());
}

// ==================================================================================================
//  伤害累计(旧 `Unit.cpp:860-872`, 在 `Unit::DealDamage` 内)
// ==================================================================================================

void GvgSys::AddDamage(Unit* attacker, Unit* victim, uint32 damage)
{
    // 旧核心的调用点位置在 `Unit::DealDamage` **中段**(`health = GetHealth()` 与决斗钳位之后,
    // `if (!damage) return 0;` 之后)。新核心唯一的钩子(`UNITHOOK_ON_DAMAGE`)在函数**最顶部**
    // (`Unit.cpp:998`)⇒ 两处差异各补一条:
    //   * 旧调用点之前有 `if (attacker && attacker != victim)` ⇒ 这里补同样的判据;
    //   * 旧调用点被 `if (!damage) return 0;` 挡在后面 ⇒ `damage == 0` 时旧核心不累计, 这里补守卫;
    //   * [已知差异] 旧核心累计的是**决斗钳位后**的伤害(`damage = health - 1` 那一档),
    //     新钩子在钳位之前 ⇒ 在"决斗中把对手打死"时会多累计那一小截差值。
    //     只影响"是否跨过发奖阈值", 不复制核心的决斗逻辑去凑(见 GvgSys.h)。
    if (!attacker || attacker == victim)
        return;

    Player* killer = attacker->GetCharmerOrOwnerPlayerOrPlayerItself();
    if (!killer)
        return;

    // 无锁快路径: 活动没开时直接返回(这是全服每一次伤害都会走到的入口)。
    if (!IsEventActive())
        return;

    if (!damage)
        return;

    if (!IsInZoneArea(killer))
        return;

    uint32 const eventId = Sv(SW_EVENT_ID);
    std::lock_guard<std::mutex> guard(m_mutex);
    uint32& damageDone = StateLocked(killer->GetGUID()).eventDamage[eventId];
    damageDone += damage;
    if (damageDone >= GVG_DAMAGE_CAP)
        damageDone = GVG_DAMAGE_CAP;
}

// ==================================================================================================
//  GameEvent 起 / 停(旧 `GameEventMgr.cpp:150/208`)
// ==================================================================================================

void GvgSys::Broadcast(std::string const& text)
{
    // 旧 `sWorld->SendServerMessage(SERVER_MSG_STRING, ...)`。
    // 新核心该方法的宿主是 `WorldSessionMgr`(`WorldSessionMgr.h:92`)。
    sWorldSessionMgr->SendServerMessage(SERVER_MSG_STRING, text);
}

void GvgSys::StartEvent(uint16 eventId)
{
    // 旧 `GvgSys.cpp:177-219 GvgSys::StartEventSys`。
    if (eventId != Sv(SW_EVENT_ID))
        return;

    uint32 occupier = 0;
    uint32 challenger = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (!m_occupierGuild || !m_challengerGuild)
            return;

        // 缺陷 [1]: 旧核心在此处**不判空**就用 `Findgvg(3)->areaids`, 配表缺 id = 3 时直接崩服。
        if (!m_zoneValid)
        {
            LOG_WARN("server.loading",
                ">> 公会战开战被跳过: `_活动_公会战` 缺少 id = {} 的战场定义行。", GVGCONF_ZONE);
            return;
        }

        m_eventActive.store(true, std::memory_order_relaxed);
        m_roundSeconds = Sv(SW_ROUND_SECONDS);
        // 旧核心**不清** GCpoint(沿用上一轮的值)。照旧。
        occupier   = m_occupierGuild;
        challenger = m_challengerGuild;
    }

    // 旧顺序: 先遍历全场(变身 + 把非参战者传出场), 最后才发全服公告。
    // ⚠️ 旧核心用 `moderators.find(GetAreaId())`(**区域**判定, 不是矩形)决定"谁在场内"。
    bool const zoneAreasReplaced = true;   // 仅用于阅读: 下面沿用 `IsInZoneArea` 的区域语义
    (void)zoneAreasReplaced;

    sWorldSessionMgr->DoForAllOnlinePlayers([&](Player* player)
    {
        if (!IsInZoneArea(player))
            return;

        ApplyTeamAppearance(player, true);

        uint32 const guildId = player->GetGuildId();
        if (guildId != occupier && guildId != challenger)
        {
            // 非参战者(没公会 / 第三方公会)被传回家绑定点 —— 旧核心同样用 homebind。
            player->TeleportTo(player->m_homebindMapId, player->m_homebindX, player->m_homebindY,
                player->m_homebindZ, player->GetOrientation());
        }
    });

    std::string const occupierName = GuildName(occupier);
    std::string const challengerName = GuildName(challenger);
    if (!occupierName.empty() && !challengerName.empty())
    {
        // 旧 `sString->Format(sString->GetText(GVG_STR_1153), pguild2->GetName(), pguild1->GetName())`
        // ⚠️ 参数顺序是 (挑战者, 占领方) —— 逐字保留。
        // ⚠️ `CoreString::Format` 用的是**静态缓冲**(`MyString.cpp:31`)⇒ 必须立刻拷进 std::string。
        Broadcast(std::string(sString->Format(sString->GetText(GVG_STR_1153),
            challengerName.c_str(), occupierName.c_str())));
    }
}

void GvgSys::StopEvent(uint16 eventId)
{
    // 旧 `GvgSys.cpp:414-471 GvgSys::StopEventSys`。
    // ⚠️ 与 StartEvent 的差异: 本函数**先**判 `GCevent`(旧核心如此), 未开战时直接返回。
    enum Outcome { OUTCOME_ATTACKER_WON, OUTCOME_DEFENDER_HELD };

    bool     needAnnounce = false;
    Outcome  outcome = OUTCOME_DEFENDER_HELD;
    uint32   winnerGuild = 0;
    bool     persistWithTime = false;
    {
        std::lock_guard<std::mutex> guard(m_mutex);

        if (!m_eventActive.load(std::memory_order_relaxed))
            return;

        if (eventId != Sv(SW_EVENT_ID))
            return;

        if (!m_zoneValid)
        {
            // 缺陷 [1] 的第三处: 旧核心在这里也不判空(而且是在**已经**判了 GCevent 之后)。
            LOG_WARN("server.loading",
                ">> 公会战收工被跳过: `_活动_公会战` 缺少 id = {} 的战场定义行。", GVGCONF_ZONE);
            m_eventActive.store(false, std::memory_order_relaxed);
            return;
        }

        if (m_score == 100)
        {
            // 攻城方打满 ⇒ 攻城方胜、易主。
            outcome = OUTCOME_ATTACKER_WON;
            winnerGuild = m_challengerGuild;
            m_occupierGuild   = m_challengerGuild;
            m_challengerGuild = 0;
            m_occupierSince   = uint32(time(nullptr));
            persistWithTime = true;
        }
        else
        {
            // 守方守住。
            // ⚠️ 旧核心这里有一段 `uint32 m_guild1 = getGuildId1();` —— 取了从不使用的死变量,
            //    以及 `setGuildId1(getGuildId1())` 这个自赋值。两者都已删除(纯清理, 无行为变化)。
            outcome = OUTCOME_DEFENDER_HELD;
            winnerGuild = m_occupierGuild;
            m_challengerGuild = 0;
            // ⚠️ **刻意不更新** `m_occupierSince`(守方并没有"新取得"这座城), 见 GvgSys.h"刻意不修"。
        }

        m_eventActive.store(false, std::memory_order_relaxed);
        m_score = 0;
        m_roundSeconds = Sv(SW_ROUND_SECONDS);

        needAnnounce = true;

        // 旧核心: 两个分支都写这一行, 只有 `data` 列的写不写不同。
        PersistOccupierLocked(persistWithTime);
    }

    if (needAnnounce)
    {
        std::string const winnerName = GuildName(winnerGuild);
        if (!winnerName.empty())
            Broadcast(std::string(sString->Format(sString->GetText(GVG_STR_1155),
                winnerName.c_str())));

        // 发奖 + 还原外观 + 收起进度条。旧核心只对"区域内的玩家"做这三件事。
        // ⚠️ 缺陷 [6]: 旧核心只在 **StopEventSys** 里收起进度条; "攻城方打满并倒计时归零"
        //    那条路(UpdateEvent 内)不收起 ⇒ 条留在全服屏幕上。本函数这条路上照旧收起。
        sWorldSessionMgr->DoForAllOnlinePlayers([&](Player* player)
        {
            if (!IsInZoneArea(player))
                return;

            SendEventReward(player);
            ApplyTeamAppearance(player, false);
            player->SendUpdateWorldState(Sv(SW_WS_SHOW), 0);
            player->SendUpdateWorldState(Sv(SW_WS_TITLE), 0);
        });
    }

    (void)outcome;
}

// ==================================================================================================
//  世界 1 秒心跳(旧 `World.cpp:2204-2210` 的 `WUPDATE_1_SECS`)
// ==================================================================================================

void GvgSys::Update(uint32 diff)
{
    // 旧核心把 `sGvgSys->UpdateGvGevent()` 挂在 `World::Update` 的 1 秒定时器里
    // (`World.cpp:2204-2210`)。新核心只给"每次世界更新"的钩子(`diff` 毫秒) ⇒ 自己累加出 1 秒。
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_updateAccumulator += diff;
        if (m_updateAccumulator < 1000)
            return;
        m_updateAccumulator = 0;
    }

    if (!IsEventActive())
        return;

    // ---- 阶段 1(锁内): 取快照 + 推进分数/倒计时 ----
    // 需要遍历全场玩家才能算出"场内只有守方 / 只有攻方", 而遍历期间要发包(进出场提示)、
    // 且 `IsInZoneBox` 自己会取锁 ⇒ 遍历必须放在锁外。因此本函数分三段:
    //   1) 锁内取常量; 2) 锁外遍历出 two 个布尔; 3) 锁内推进状态 + 产出待办; 4) 锁外发包。
    uint32 occupier = 0;
    uint32 challenger = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        if (!m_eventActive.load(std::memory_order_relaxed))
            return;
        occupier   = m_occupierGuild;
        challenger = m_challengerGuild;
    }

    if (!occupier || !challenger)
        return;

    // ---- 阶段 2(锁外): 旧核心的两个"按公会遍历全场"循环, 合并成一次遍历 ----
    // ⚠️ `IsInZoneBox` 有副作用(维护进出场标志并发提示), 旧核心正是在这两个循环里调用它的
    //    ⇒ 只有这两个公会的成员会收到"进入/离开工会战区域"的提示。合并遍历不改变这一点
    //    (两个公会的成员集合互斥)。
    bool hasDefender = false;
    bool hasAttacker = false;
    sWorldSessionMgr->DoForAllOnlinePlayers([&](Player* player)
    {
        uint32 const guildId = player->GetGuildId();
        if (guildId != occupier && guildId != challenger)
            return;

        if (!IsInZoneBox(player))
            return;

        if (guildId == occupier)
            hasDefender = true;
        else
            hasAttacker = true;
    });

    if (!IsEventActive())
        return;   // 遍历期间可能已被 GameEvent 收工

    // ---- 阶段 3(锁内): 推进分数与倒计时, 只产出"要做什么"的标记 ----
    bool attackerCaptured = false;
    bool announceCountdown = false;
    uint32 countdownLeft = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);

        if (!m_eventActive.load(std::memory_order_relaxed))
            return;

        uint32 const scoreStep = Sv(SW_SCORE_STEP);
        uint32 const roundInit = Sv(SW_ROUND_SECONDS);

        // 旧 `GvgSys.cpp:334-351`。双方都在场 / 都不在场 ⇒ 分数与倒计时都不动。
        if (!hasAttacker && hasDefender)
        {
            // 场内只有守方 ⇒ 分数回退、倒计时回补。
            m_score = (m_score >= scoreStep) ? (m_score - scoreStep) : 0;
            if (m_score < 100 && m_roundSeconds < roundInit)
                m_roundSeconds += 1;
        }
        else if (!hasDefender && hasAttacker)
        {
            // 场内只有攻方 ⇒ 分数推进。
            // 缺陷 [2]: 旧核心写的是 `if (GCpoint <= 100 - GVG_111) GCpoint += GVG_111; else GCpoint = 100;`
            //   —— 当 `GVG_111 > 100` 时 `100 - GVG_111` 无符号下溢成接近 2^32, 判据恒真,
            //   于是 GCpoint 直接越过 100, 后面的 `GCpoint == 100` 永不成立(攻方永远赢不了)。
            //   `std::min` 在 `step <= 100` 时与旧写法逐位等价, 又消掉了下溢。
            m_score = std::min<uint32>(100, m_score + scoreStep);
        }

        if (m_score == 100 && m_roundSeconds > 0)
        {
            m_roundSeconds -= 1;

            if (m_roundSeconds <= 10)
            {
                // ⚠️ 缺陷 [7]: 旧核心把 `SendServerMessage(...)` **写在遍历循环体内**
                //    ⇒ 场内每多一个玩家, 全服就多收一条一模一样的倒计时公告(N 人在场 = N 条刷屏)。
                //    这里改成只播一次。
                countdownLeft = m_roundSeconds;
                announceCountdown = true;
            }

            if (m_roundSeconds == 0)
            {
                // 攻方打满 100 且倒计时归零 ⇒ 攻方胜、易主。
                attackerCaptured = true;
                m_roundSeconds = roundInit;
                m_score = 0;
                m_occupierGuild   = m_challengerGuild;
                m_challengerGuild = 0;
                m_occupierSince   = uint32(time(nullptr));
                m_eventActive.store(false, std::memory_order_relaxed);

                // 旧核心在本分支写 `data = time(NULL)`(与 StopEvent 的"攻方胜"分支一致)。
                PersistOccupierLocked(true);
            }
        }
    }

    // ---- 阶段 4(锁外): 发包 / 发奖 ----
    if (announceCountdown)
    {
        Broadcast(std::string(sString->Format(sString->GetText(GVG_STR_1154), countdownLeft)));
    }

    if (attackerCaptured)
    {
        // 旧核心: 世界状态槽在**收工后**仍会被末尾那次循环置成"显示 + 分数 0 + 满时间",
        // 而 `GCevent` 已为 false ⇒ 此后没人再把它收起来(缺陷 [6])。这里改为直接收起。
        sWorldSessionMgr->DoForAllOnlinePlayers([&](Player* player)
        {
            if (!IsInZoneArea(player))
                return;

            SendEventReward(player);
            ApplyTeamAppearance(player, false);
            player->SendUpdateWorldState(Sv(SW_WS_SHOW), 0);
            player->SendUpdateWorldState(Sv(SW_WS_TITLE), 0);

            std::string const winnerName = GuildName(m_occupierGuild);
            (void)winnerName;
        });

        std::string winnerName;
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            winnerName = GuildName(m_occupierGuild);
        }
        if (!winnerName.empty())
            Broadcast(std::string(sString->Format(sString->GetText(GVG_STR_1155),
                winnerName.c_str())));

        return;   // 收工了 ⇒ 本轮不再发进度条(旧核心会发, 见缺陷 [6])
    }

    // 旧 `GvgSys.cpp:400-410`: 活动期间每秒给**全体在线玩家**刷新 4 个世界状态槽。
    // ⚠️ 旧核心确实没有按区域过滤(全服都能看到公会战进度条) —— 这是"全服事件"的观感, 逐字保留。
    uint32 const wsShow  = Sv(SW_WS_SHOW);
    uint32 const wsTitle = Sv(SW_WS_TITLE);
    uint32 const wsScore = Sv(SW_WS_SCORE);
    uint32 const wsTime  = Sv(SW_WS_TIME);

    uint32 score = 0;
    uint32 roundSeconds = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        score = m_score;
        roundSeconds = m_roundSeconds;
    }

    sWorldSessionMgr->DoForAllOnlinePlayers([&](Player* player)
    {
        player->SendUpdateWorldState(wsShow, 1);
        player->SendUpdateWorldState(wsTitle, 1);
        player->SendUpdateWorldState(wsScore, score);
        player->SendUpdateWorldState(wsTime, roundSeconds);
    });
}

// ==================================================================================================
//  发奖(旧 `GvgSys.cpp:473-485 GvgSys::SendGVGItem`)
// ==================================================================================================

void GvgSys::SendEventReward(Player* player)
{
    bool eligible = false;
    uint32 guildId = 0;
    uint32 winnerGuild = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);

        GvgPlayerState& state = StateLocked(player->GetGUID());
        // 旧核心用 `operator[]` 读 ⇒ 键不存在时会插入 0(等价于"本轮没打过")。照旧。
        uint32& damageDone = state.eventDamage[Sv(SW_EVENT_ID)];

        if (damageDone >= Sv(SW_REWARD_MIN_DAMAGE))
        {
            eligible = true;
            guildId = player->GetGuildId();
            winnerGuild = m_occupierGuild;   // 调用点已先把占领方改成胜方(见 Update/StopEvent)
            damageDone = 0;
            state.firstInGvg = true;         // 旧: `pl->isfirstingvg = true;`
        }
    }

    // 旧核心在未达阈值时**直接 return**(连 `isfirstingvg` 都不置)。上面的 `eligible` 保留该语义。
    if (!eligible)
        return;

    // 发物品放在锁外(并发红线)。
    if (guildId == winnerGuild)
        player->AddItem(Sv(SW_REWARD_WINNER), 1);
    else
        player->AddItem(Sv(SW_REWARD_LOSER), 1);
}

// ==================================================================================================
//  接引 NPC(旧 `GCnpcsay`, 脚本名 `gvg_npc`)
// ==================================================================================================

bool GvgSys::NpcGossipHello(Player* player, Creature* creature)
{
    // 旧 `GvgSys.cpp:608-624 GCnpcsay::OnGossipHello`。
    if (player->IsInCombat() || !player->IsAlive())
    {
        player->GetSession()->SendAreaTriggerMessage("您现在无法与我对话.");
        return true;
    }

    // 旧写的是 `player->CLOSE_GOSSIP_MENU()`(发包关菜单), 这里用新架构的"清空 + 重发"
    // (ClearGossipMenuFor + SendGossipMenuFor), 净观感一致, 且避免了关/开两条包。
    ClearGossipMenuFor(player);

    AddGossipItemFor(player, GOSSIP_ICON_CHAT,
        "|TInterface\\ICONS\\Ability_Paladin_ShieldoftheTemplar.blp:30|t公会攻城提交",
        GVGSENDER_SUBMIT, GVGACTION_NONE);

    // 旧核心第二项由 `GVG_120`(每日收益冷却秒数)开关 —— 配 0 就不显示这一项。照旧。
    if (Sv(SW_DAILY_COOLDOWN))
    {
        AddGossipItemFor(player, GOSSIP_ICON_CHAT,
            "|TInterface\\ICONS\\Spell_unused2.blp:30|t公会成员每日收益",
            GVGSENDER_DAILY, GVGACTION_NONE);
    }

    SendGossipMenuFor(player, GVGMENU_TEXT_ID, creature->GetGUID());
    return true;
}

bool GvgSys::NpcGossipSelect(Player* player, Creature* creature, uint32 sender, uint32 action)
{
    // 旧 `GvgSys.cpp:625-752 GCnpcsay::OnGossipSelect`。
    // 分派键是**两个不同的参数**: 展示行用 `sender`(1000 / 1002) 触发"刷新菜单",
    // 真动作行用 `action`(1000 / 1002)。逐位保留(见 GvgSys.h 的 gossip 两列说明)。
    ClearGossipMenuFor(player);

    if (sender == GVGSENDER_SUBMIT)
        ShowSubmitMenu(player, creature);
    else if (sender == GVGSENDER_DAILY)
        ShowDailyMenu(player, creature);

    if (action == GVGACTION_SUBMIT)
    {
        ApplyForAttack(player, creature);
        ShowSubmitMenu(player, creature);
        return true;
    }

    if (action == GVGACTION_DAILY)
    {
        ClaimDailyReward(player, creature);
        ShowDailyMenu(player, creature);
        return true;
    }

    return true;
}

void GvgSys::ShowSubmitMenu(Player* player, Creature* creature)
{
    // 旧 `GvgSys.cpp:489-571 GCtijiao`。
    // 缺陷 [3]: 旧实现用 `new char[800]` + `sprintf` 拼每一行(含公会名 / 会长名 / 物品名,
    // 全都是长度可变的文本)⇒ 合计超 800 字节即堆溢出。这里全程 std::string。
    uint32 occupier = 0;
    uint32 challenger = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        occupier   = m_occupierGuild;
        challenger = m_challengerGuild;
    }

    // 第 1 行: 城主 + 公会名(旧核心查公会会长 GUID 再换名字; 公告栏那条不用 Leader 指针)。
    std::string ownerLine;
    if (Guild* ownerGuild = sGuildMgr->GetGuildById(occupier))
    {
        std::string const leaderName = PlayerNameByGuid(ownerGuild->GetLeaderGUID());
        ownerLine = std::string(kTitleColor) + "城主:[" + kColorReset
                  + kValueColor + leaderName + kColorReset
                  + kTitleColor + "]|r\n" + kTitleColor + "公会:[" + kColorReset
                  + kValueColor + ownerGuild->GetName() + kColorReset
                  + kTitleColor + "]|r";
    }
    else
    {
        ownerLine = std::string(kTitleColor)
            + "城主:[|cFF9900CC 无 |r|cFF0000CC]|r\n|cFF0000CC公会:[|r|cFF9900CC 无 |r|cFF0000CC]|r";
    }

    AddGossipItemFor(player, 0, ownerLine, GVGSENDER_SUBMIT, GVGACTION_NONE);
    AddGossipItemFor(player, 0, kSeparator, GVGSENDER_SUBMIT, GVGACTION_NONE);

    // 第 2 行: 固定说明。
    AddGossipItemFor(player, 0,
        "|cFF0000CC当前申请攻城战公会:|r\n|cFF9900CC每次只能一个公会申请公会战|r",
        GVGSENDER_SUBMIT, GVGACTION_NONE);

    // 第 3 行: 当前挑战者(没有则" 无 ")。
    std::string const challengerName = GuildName(challenger);
    AddGossipItemFor(player, 0,
        std::string(kTitleColor) + "[" + kValueColor
            + (challengerName.empty() ? std::string(" 无 ") : challengerName)
            + kColorReset + kTitleColor + "]",
        GVGSENDER_SUBMIT, GVGACTION_NONE);

    AddGossipItemFor(player, 0, kSeparator, GVGSENDER_SUBMIT, GVGACTION_NONE);

    // 第 4 行: 申请所需物品 + 拥有状态(旧核心用 Ready / NotReady 两张小图表示"有 / 没有")。
    uint32 const applyItem = Sv(SW_APPLY_ITEM);
    std::string itemLine;
    if (ItemTemplate const* proto = sObjectMgr->GetItemTemplate(applyItem))
    {
        char const* icon = kFallbackItemIcon;
        if (ItemDisplayInfoEntry const* display = sItemDisplayInfoStore.LookupEntry(proto->DisplayInfoID))
        {
            if (display->inventoryIcon)
                icon = display->inventoryIcon;
        }

        itemLine = std::string(kTitleColor) + "申请攻城需要物品:" + kColorReset
                 + "\n|TInterface\\Icons\\" + icon + ".blp :30|t" + proto->Name1 + " x1   |T"
                 + (player->HasItemCount(applyItem, 1)
                        ? "Interface\\RAIDFRAME\\ReadyCheck-Ready.blp"
                        : "Interface\\RAIDFRAME\\ReadyCheck-NotReady.blp")
                 + ":16|t";
    }
    else
    {
        itemLine = "|cFF0000CC申请攻城物品配置错误|r";
    }
    AddGossipItemFor(player, 1, itemLine, GVGSENDER_SUBMIT, GVGACTION_NONE);

    AddGossipItemFor(player, 0, kSeparator, GVGSENDER_SUBMIT, GVGACTION_NONE);

    // 第 5 行: 唯一的真动作按钮(sender = 1, action = GVGACTION_SUBMIT)。
    AddGossipItemFor(player, 2,
        "|cFF0000CC我要申请攻打该城市|r\n\n|cFF9900CC申请人必须是公会会长|r",
        GVGSENDER_FREE_ACTION, GVGACTION_SUBMIT);

    SendGossipMenuFor(player, GVGMENU_TEXT_ID, creature->GetGUID());
}

void GvgSys::ShowDailyMenu(Player* player, Creature* creature)
{
    // 旧 `GvgSys.cpp:573-602 GCsy`。
    uint32 occupier = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        occupier = m_occupierGuild;
    }

    std::string headLine;
    if (Guild* ownerGuild = sGuildMgr->GetGuildById(occupier))
    {
        std::string const leaderName = PlayerNameByGuid(ownerGuild->GetLeaderGUID());
        headLine = std::string(kTitleColor) + "当前占领的势力是:" + kColorReset
                 + "\n" + kTitleColor + "会长:[" + kColorReset
                 + kValueColor + leaderName + kColorReset + kTitleColor + "]|r"
                 + "\n" + kTitleColor + "公会:[" + kColorReset
                 + kValueColor + ownerGuild->GetName() + kColorReset + kTitleColor + "]|r";
    }
    else
    {
        headLine = std::string(kTitleColor) + "当前占领势力:[" + kColorReset
                 + kValueColor + "无" + kColorReset + kTitleColor + "]|r";
    }

    AddGossipItemFor(player, 0, headLine, GVGSENDER_DAILY, GVGACTION_NONE);
    AddGossipItemFor(player, 0, kSeparator, GVGSENDER_DAILY, GVGACTION_NONE);
    AddGossipItemFor(player, 2, "|cFF0000CC领取每日奖励|r",
        GVGSENDER_FREE_ACTION, GVGACTION_DAILY);

    SendGossipMenuFor(player, GVGMENU_TEXT_ID, creature->GetGUID());
}

void GvgSys::ApplyForAttack(Player* player, Creature* creature)
{
    // 旧 `GvgSys.cpp:634-707`(OnGossipSelect 的 `action == 1000` 分支)。
    // 缺陷 [5]: 旧核心"检查挑战者位 → 扣申请物品 → 占位"三步非原子, 两个会长同时点会双方都
    // 被扣物品而只有后一个占到位。这里用 `m_applyMutex` 把整个动作串起来(加锁顺序见 GvgSys.h)。
    std::lock_guard<std::mutex> actionGuard(m_applyMutex);

    (void)creature;

    uint32 const applyItem = Sv(SW_APPLY_ITEM);
    uint32 const playerGuildId = player->GetGuildId();

    // 公会与会长身份两道前置(旧核心在两条路径里各写了一遍, 这里收口到前面)。
    Guild* playerGuild = sGuildMgr->GetGuildById(playerGuildId);
    if (!playerGuild)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你没有加入任何公会");
        return;
    }

    uint32 occupier = 0;
    uint32 challenger = 0;
    bool eventActive = false;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        occupier = m_occupierGuild;
        challenger = m_challengerGuild;
        eventActive = m_eventActive.load(std::memory_order_relaxed);
    }

    if (occupier == 0)
    {
        // ---- 城市无主 ⇒ 申请者直接成为占领方(旧核心就这么写的, 没有"打一场"这一步)----
        if (playerGuild->GetLeaderGUID() != player->GetGUID())
        {
            ChatHandler(player->GetSession()).PSendSysMessage("你不是公会会长");
            return;
        }

        if (!player->HasItemCount(applyItem, 1))
        {
            ChatHandler(player->GetSession()).PSendSysMessage("你没有攻城所需物品");
            return;
        }

        player->DestroyItemCount(applyItem, 1, true);

        {
            std::lock_guard<std::mutex> guard(m_mutex);
            m_occupierGuild = playerGuildId;
            m_occupierSince = uint32(time(nullptr));
            PersistOccupierLocked(true);
        }

        Broadcast(std::string(sString->Format(sString->GetText(GVG_STR_1158),
            playerGuild->GetName().c_str())));
        return;
    }

    // ---- 城市已有主 ⇒ 申请成为挑战者 ----
    if (challenger)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("已有其他公会申请攻城");
        return;
    }

    if (eventActive)
    {
        // 旧核心在这里打印并**立刻重画菜单后返回**(跳过后面全部逻辑)。调用方会再画一次 —— 等价。
        ChatHandler(player->GetSession()).PSendSysMessage("公会战进行中,不能提交");
        return;
    }

    if (playerGuildId == occupier)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你不能这样做");
        return;
    }

    if (playerGuild->GetLeaderGUID() != player->GetGUID())
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你不是公会会长");
        return;
    }

    if (!player->HasItemCount(applyItem, 1))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你没有攻城所需物品");
        return;
    }

    player->DestroyItemCount(applyItem, 1, true);

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_challengerGuild = playerGuildId;
        // 旧核心这一分支**不写** `data` 列(只有"取得占领权"那次才写)。照旧。
        PersistOccupierLocked(false);
    }

    std::string const occupierName = GuildName(occupier);
    if (!occupierName.empty())
    {
        Broadcast(std::string(sString->Format(sString->GetText(GVG_STR_1156),
            playerGuild->GetName().c_str(), occupierName.c_str())));
    }
}

void GvgSys::ClaimDailyReward(Player* player, Creature* creature)
{
    // 旧 `GvgSys.cpp:708-749`(OnGossipSelect 的 `action == 1002` 分支)。
    // ⚠️ 缺陷 [8] 无法修复: 门槛依赖 `_xlchar.inguildtime`, 而那一列**从来没有写入方**
    //    (见 GvgSys.h"★ 已知死路径 1")⇒ 恒为 0 ⇒ `if (guildJoinTime && ...)` 恒假 ⇒
    //    发放分支**不可达**, `lastRewardTime = now` 也永远不会执行。
    //    这里**如实复刻**整条判断链(而不是简化成一句"领不了"), 理由: 一旦线上有人给那一列写了值,
    //    这段逻辑立刻按旧核心的方式工作; 简化掉等于把这份语义丢掉。
    std::lock_guard<std::mutex> actionGuard(m_applyMutex);

    (void)creature;

    uint32 occupier = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        occupier = m_occupierGuild;
    }

    Guild* ownerGuild = sGuildMgr->GetGuildById(occupier);
    if (!ownerGuild)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("城市没有被占领");
        return;
    }

    if (!sGuildMgr->GetGuildById(player->GetGuildId()))
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你没有公会");
        return;
    }

    if (player->GetGuildId() != occupier)
    {
        ChatHandler(player->GetSession()).PSendSysMessage("你不是这个公会的成员");
        return;
    }

    uint32 const cooldown = Sv(SW_DAILY_COOLDOWN);
    time_t const now = time(nullptr);

    bool granted = false;
    int64 remaining = 0;
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        GvgPlayerState& state = StateLocked(player->GetGUID());

        if (state.guildJoinTime && state.guildJoinTime < m_occupierSince)
        {
            // ⚠️ 旧核心写 `int32 shengyutime = lqguildtime + GVG_120 - now;` —— `lqguildtime` 是
            //    uint32, 与 int32 的冷却值相加后可能无符号回绕。这里改用 int64 中间量, 只影响
            //    "极端配置下算错剩余时间"这一种情形(发放判据本身不变)。
            remaining = int64(state.lastRewardTime) + int64(cooldown) - int64(now);
            if (remaining < 0)
            {
                granted = true;
                state.lastRewardTime = uint32(now);
            }
        }
        else
        {
            remaining = 0;
        }
    }

    if (granted)
    {
        // 旧: `if (gcnpc && gcnpc->itemid) player->AddItem(gcnpc->itemid, 1);` —— 物品取自
        // 战场定义行(id = 3)的 itemid 列。
        uint32 rewardItem = 0;
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            if (GvgConf const* zone = FindLocked(GVGCONF_ZONE))
                rewardItem = zone->itemId;
        }

        if (rewardItem)
            player->AddItem(rewardItem, 1);
        return;
    }

    if (remaining > 0)
    {
        std::string const left = secsToTimeString(uint64(remaining), true);
        ChatHandler(player->GetSession()).PSendSysMessage("还需要{}才可以领取奖励", left);
        return;
    }

    ChatHandler(player->GetSession()).PSendSysMessage("公会战之前加入公会的玩家才可以领取");
}
