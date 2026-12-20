#include "Deadline.h"

#include <string>

#include "Chat.h"
#include "CommonFunc.h"
#include "DatabaseEnv.h"
#include "DBCEnums.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "MyString.h"
#include "Player.h"
#include "QueryResult.h"
#include "Reward.h"
#include "Switch.h"
#include "WorldSession.h"

// ==================================================================================================
// 限时模式 (Deadline) —— 序位 44, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/Deadline/Deadline.cpp(169 行)
//
// 与旧实现的差异(逐条对应 Deadline.h 文件头的 [已知差异] 与"新落点"):
//   1) 限时状态不再挂 `Map::countDown` / `deadlineActive` / `deadlineFailed` / `minuteCountDown`
//      四个自定义字段, 改为本模块自管的 `_states`(按 Map 实例索引, 见 Deadline.h ★);
//   2) 倒计时 tick 从 `Map::Update` 里搬进 `AllMapScript::OnMapUpdate`(本文件只实现业务,
//      钩子接线全在 DeadlineHooks.cpp);
//   3) 表名只保留中文分支(`_副本_限时模式`; 旧英文名 `_deadline` 不迁移);
//   4) `副本挑战等级` 由 **base 的中立注册表**提供(`sCF->GetMapChallengeLevel`, 序位 46 注册;
//      未注册时返回 0 ⇒ 关掉 Challenge 与迁移前行为一致), 见 Deadline.h [已知差异 1];
//   5) 广播改走 `ChatHandler::PSendSysMessage(std::string_view)`(见 Announce 的注释)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 装载
// --------------------------------------------------------------------------------------------------
void Deadline::Load()
{
    std::lock_guard<std::mutex> guard(_dataMutex);

    _deadlineVec.clear();

    // 旧核心双分支(Deadline.cpp:13-15):
    //   中文 `SELECT 地图ID,时间,通关奖励模板ID,通关需击杀生物ID,副本挑战等级,事件状态ID,
    //              通关召唤物体ID,副本难度 FROM _副本_限时模式`
    //   英文 `SELECT mapId,countDown,rewId,killedEntry,challengeLv,worldStat,gobEntry,diff FROM _deadline`
    // 线上库跑在 CONFIG_ZHCN_DB = true 下 ⇒ 真实表名是中文那个; 本模块**只按中文名读写**
    // (英文表 `_deadline` 不迁移, 线上未使用)。
    // 列序即"位置契约": 旧核心用 fields[0..7] 按位置取值, 与 sql/base 的建表列序逐字一致
    // (apps/verify_module.py 第 [6] 项会双向核对)。
    if (QueryResult result = WorldDatabase.Query(
            //  0      1     2              3                  4            5            6              7
            "SELECT 地图ID,时间,通关奖励模板ID,通关需击杀生物ID,副本挑战等级,事件状态ID,通关召唤物体ID,副本难度"
            " FROM `_副本_限时模式`"))
    {
        do
        {
            Field* fields = result->Fetch();

            DeadlineTemplate temp;
            temp.mapId       = fields[0].Get<uint32>();
            // 旧代码: `Temp.countDown = fields[1].GetUInt32() * MINUTE * IN_MILLISECONDS;`
            // 表里存的是**分钟**, 装载时转成毫秒(与倒计时 tick 的单位统一)。
            temp.countDown   = int32(fields[1].Get<uint32>() * MINUTE * IN_MILLISECONDS);
            temp.rewId       = fields[2].Get<uint32>();
            temp.killedEntry = fields[3].Get<uint32>();
            // 旧代码是 `fields[4].GetInt32()` 赋给 uint32 成员 ⇒ -1 会变成 0xFFFFFFFF(永不命中)。
            // 逐字保留该转换(见 Deadline.h [已知差异 1])。
            temp.challengeLv = uint32(fields[4].Get<int32>());
            temp.worldStat   = fields[5].Get<uint32>();
            temp.gobEntry    = fields[6].Get<uint32>();
            temp.diff        = fields[7].Get<uint8>();

            _deadlineVec.push_back(temp);
        } while (result->NextRow());
    }
    else
        // ⚠️ 本分支**只在"表存在但 0 行"时**才会走到 —— 表**不存在**时 `MySQLConnection::_HandleMySQLErrno`
        //   对 `ER_NO_SUCH_TABLE` 会 `LOG_FATAL + ABORT()` **直接终止进程**(2026-09-22 定案) ⇒ worldserver 起不来。
        LOG_INFO("server.loading", ">> `_副本_限时模式` 表内无数据, 序位 44 的限时模式不生效。");
}

// 按"地图 + 挑战等级 + 难度"找**第一行**并拷出 —— 旧核心的 3 个循环(SetActive / Reward /
// SetWorldState)用的是同一个匹配条件 + `break`(取第一行), 这里收敛成一个帮手。
//
// ★ `challengeLv` 由**调用方**算好传进来(旧核心那三处读的都是 `map->challengeLv` / `killer->GetMap()->challengeLv`)。
//   ⚠️ 为什么不在这里现取: 本函数**总是**在调用方的 `_dataMutex` 里被调, 而
//   `sCF->GetMapChallengeLevel` 内部要取 Challenge 的 `_stateMutex` ⇒ 在这里取就成了"两把锁嵌套"。
//   调用方在**加锁之前**取好(见 SetActive / Reward / SetWorldState)。
bool Deadline::FindTemplate(Map* map, uint32 challengeLv, DeadlineTemplate& out) const
{
    if (!map)
        return false;

    uint32 const mapId = map->GetId();
    uint32 const diff  = uint32(map->GetDifficulty());

    for (auto const& temp : _deadlineVec)
        if (temp.mapId == mapId && temp.challengeLv == challengeLv && uint32(temp.diff) == diff)
        {
            out = temp;
            return true;
        }

    return false;
}

// --------------------------------------------------------------------------------------------------
// 激活
// --------------------------------------------------------------------------------------------------
// 旧 core: Map.cpp:519 `sDeadline->SetActive(this);`(在 Map::AddPlayerToMap 的末尾)
void Deadline::SetActive(Map* map)
{
    if (!map)
        return;

    // ① 先在配置锁下把命中的行拷出来。**不在这里同时持状态锁**(两把锁绝不嵌套, 见 Deadline.h)。
    //    旧核心是"先判 active/failed 守卫, 再遍历找行"; 这里反过来 —— 找不到行时两条路都
    //    没有任何副作用, 语义等价。
    //    ⚠️ 挑战等级在**加锁之前**取(Challenge 内部要取它自己的 `_stateMutex`, 见 FindTemplate ★)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(map);

    DeadlineTemplate tmpl;
    bool found = false;
    {
        std::lock_guard<std::mutex> dataGuard(_dataMutex);
        found = FindTemplate(map, challengeLv, tmpl);
    }

    if (!found)
        return;

    // ② 守卫 + 状态写入放在状态锁内一次完成(同一张图可能被多个线程同时加人)
    {
        std::lock_guard<std::mutex> stateGuard(_stateMutex);

        MapState& state = _states[map];

        // 旧核心: `if (map->deadlineActive || map->deadlineFailed) return;`
        if (state.active || state.failed)
            return;

        // 旧核心此处还有两行被注释掉的难度门控(`if (map->GetDifficulty() != DUNGEON_DIFFICULTY_HEROIC)
        // return;`) ⇒ 限时对所有难度都生效, 见 Deadline.h [已知差异 3]。
        state.countDownMs = tmpl.countDown;
        state.active      = true;
        // ⚠️ `minuteCountDownMs` **不重置**(旧核心也没重置), 见 Deadline.h ★
    }

    // ③ 副作用(遍历玩家发包)放锁外; 顺序与旧核心一致: 先广播开始, 再发世界状态
    Announce(map, sString->GetText(STR_DEADLINE_START));
    SetWorldState(map, uint32(tmpl.countDown / DEADLINE_ONE_MINUTE_MS));
}

// --------------------------------------------------------------------------------------------------
// 倒计时 tick(旧 Map.cpp:856-878, 位于 `sScriptMgr->OnMapUpdate(this, t_diff)` 之后)
// --------------------------------------------------------------------------------------------------
void Deadline::Update(Map* map, uint32 diff)
{
    if (!map)
        return;

    bool   failedNow  = false;
    bool   minuteTick = false;
    uint32 leftTime   = 0;

    {
        std::lock_guard<std::mutex> stateGuard(_stateMutex);

        auto itr = _states.find(map);

        // 旧核心: 整个倒计时块包在 `if (deadlineActive)` 里 ⇒ 未激活(或已失败)的图什么都不做。
        if (itr == _states.end() || !itr->second.active)
            return;

        MapState& state = itr->second;

        state.countDownMs       -= int32(diff);
        state.minuteCountDownMs -= int32(diff);

        // 旧核心的两个分支是 `if (countDown < 0) {...; return;} if (minuteCountDown < 0) {...}`
        // —— 同一 tick 内两个都越界时, 前者先 return ⇒ 这里必须写成 else if 才等价。
        if (state.countDownMs < 0)
        {
            state.active = false;
            state.failed = true;
            failedNow    = true;
        }
        else if (state.minuteCountDownMs < 0)
        {
            state.minuteCountDownMs = DEADLINE_ONE_MINUTE_MS;
            minuteTick              = true;
            leftTime                = uint32(state.countDownMs / DEADLINE_ONE_MINUTE_MS + 1);
        }
    }

    // 副作用放锁外(见 Deadline.h 线程安全 2)
    if (failedNow)
    {
        // 旧核心的注释: `//失败`
        // ⚠️ 旧核心在这个分支里 `return` 掉了 Map::Update 的剩余语句(事件/竞技场/区域光环),
        //    新架构钩子无法阻止 ⇒ 见 Deadline.h [已知差异 2]。
        Announce(map, sString->GetText(STR_DEADLINE_FAILED));
        SetWorldState(map, 0);
        return;
    }

    if (minuteTick)
    {
        SetWorldState(map, leftTime);

        if (sSwitch->GetOnOff(ST_DEADLINE_TIME_NOTICE))
        {
            // `sString->Format` 返回的是**它自己的静态缓冲区**(MyString.cpp:31 `static char str[2048]`)
            // ⇒ 立刻拷成 std::string 再交给 Announce(多张图并行时窗口最小化, 见 Deadline.h 的说明)。
            std::string const text = sString->Format(sString->GetText(STR_DEADLINE_TIME_LEFT), leftTime);
            Announce(map, text);
        }
    }
}

// --------------------------------------------------------------------------------------------------
// 发奖(旧 Deadline::Reward)
// --------------------------------------------------------------------------------------------------
void Deadline::Reward(Player* killer)
{
    if (!killer)
        return;

    Map* map = killer->GetMap();

    if (!map)
        return;

    // 旧核心的匹配条件: 地图ID + 挑战等级 + 难度(**不含**生物ID —— 那是 OnCreatureKill 判的)。
    // 旧代码用的是 `killer->GetMapId()`, 这里用 `map->GetId()`: 对"已在世界里的玩家"两者相等,
    // 而后者与 SetActive / SetWorldState 共用同一个 FindTemplate(旧核心那两处也是 `map->GetId()`)。
    // ⚠️ 挑战等级在**加锁之前**取(见 FindTemplate ★)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(map);

    DeadlineTemplate tmpl;
    bool found = false;
    {
        std::lock_guard<std::mutex> dataGuard(_dataMutex);
        found = FindTemplate(map, challengeLv, tmpl);
    }

    if (!found || tmpl.rewId == 0)
        return;

    // 旧核心: 有队伍就给全队在世界的成员各发一份, 否则只发击杀者本人。
    // `sRew` 是 mod-zh-framework 的奖励注册表(`Rew(Player*, rewId)`), 不是领域直调 ——
    // 与旧核心 `sRew->Rew(...)` 同名同义。
    if (Group* group = killer->GetGroup())
    {
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            if (Player* member = itr->GetSource())
                if (member->IsInWorld())
                    sRew->Rew(member, tmpl.rewId);
    }
    else
        sRew->Rew(killer, tmpl.rewId);
}

// --------------------------------------------------------------------------------------------------
// 广播(旧 Deadline::Announce)
// --------------------------------------------------------------------------------------------------
void Deadline::Announce(Map* map, std::string_view text)
{
    if (!map)
        return;

    Map::PlayerList const& players = map->GetPlayers();

    for (Map::PlayerList::const_iterator itr = players.begin(); itr != players.end(); ++itr)
    {
        Player* player = itr->GetSource();

        if (!player)
            continue;

        // 旧核心: `ChatHandler(player->GetSession()).PSendSysMessage(text);`
        // 新核心的 `PSendSysMessage(char const* fmt, ...)` 模板会把入参当**格式串**解释
        // (文案里若出现 `{` 或 `}` 就会炸/串) ⇒ 走 `std::string_view` 那个重载, 原样发送。
        ChatHandler(player->GetSession()).PSendSysMessage(text);
    }
}

// --------------------------------------------------------------------------------------------------
// 世界状态(旧 Deadline::SetWorldState)
// --------------------------------------------------------------------------------------------------
void Deadline::SetWorldState(Map* map, uint32 value)
{
    if (!map)
        return;

    // 旧核心在这里**又遍历了一遍配置表**取 `事件状态ID`(匹配条件同 SetActive)。
    // ⚠️ 挑战等级在**加锁之前**取(Challenge 内部要取它自己的 `_stateMutex`, 见 FindTemplate ★)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(map);

    DeadlineTemplate tmpl;
    bool found = false;
    {
        std::lock_guard<std::mutex> dataGuard(_dataMutex);
        found = FindTemplate(map, challengeLv, tmpl);
    }

    if (!found || tmpl.worldStat == 0)
        return;

    Map::PlayerList const& players = map->GetPlayers();

    for (Map::PlayerList::const_iterator itr = players.begin(); itr != players.end(); ++itr)
    {
        Player* player = itr->GetSource();

        if (!player)
            continue;

        player->SendUpdateWorldState(tmpl.worldStat, value);
    }
}

// --------------------------------------------------------------------------------------------------
// 旧 Deadline.cpp:128 DeadlineKill::OnCreatureKill
//
// ⚠️ 两个钩子(直接击杀 / 宠物击杀)都转发到这里 —— 旧核心 `Unit::Kill` 在两种情况下都会调
//    `OnCreatureKill`, 新核心拆成了 `OnPlayerCreatureKill` 与 `OnPlayerCreatureKilledByPet`。
//    只接前者会造成"用宠物打死目标怪拿不到通关奖励"(静默功能缺失), 见 Deadline.h ★。
// --------------------------------------------------------------------------------------------------
void Deadline::OnCreatureKill(Player* killer, Creature* killed)
{
    if (!killer || !killed)
        return;

    Map* map = killer->GetMap();

    if (!map)
        return;

    // 旧核心: `if (killer->GetMap()->deadlineFailed) return;`
    // ⚠️ 注意它**只**判"已失败", **不**判"本图是否处于限时中"(见 Deadline.h [已知差异 4] ——
    //    只要图里死了配置的 entry 就发奖, 旧核心如此, 逐字保留)。
    {
        std::lock_guard<std::mutex> stateGuard(_stateMutex);

        auto itr = _states.find(map);

        if (itr != _states.end() && itr->second.failed)
            return;
    }

    // 旧核心的匹配条件与其它 3 处**不同**: 只有 生物ID + 挑战等级(既不判地图也不判难度)。
    // 逐字保留(见 Deadline.h [已知差异 4])。
    uint32 const killedEntry = killed->GetEntry();

    // 旧核心这处读的是 `killer->GetMap()->challengeLv`。改走 base 的中立注册表(见文件头差异 4)。
    // ⚠️ 取值在**任何锁之外** —— 上一段的 `_stateMutex` 已放锁, 下一段的 `_dataMutex` 尚未加锁;
    //    在锁内取会与 Challenge 的 `_stateMutex` 形成嵌套(house style: 绝不嵌套)。
    uint32 const challengeLv = sCF->GetMapChallengeLevel(map);

    DeadlineTemplate tmpl;
    bool found = false;
    {
        std::lock_guard<std::mutex> dataGuard(_dataMutex);

        for (auto const& temp : _deadlineVec)
            if (temp.killedEntry == killedEntry && temp.challengeLv == challengeLv)
            {
                tmpl  = temp;
                found = true;
                break;
            }
    }

    if (!found)
        return;

    // ⚠️ 必须放在 dataGuard 之后: Reward() 自己会取 `_dataMutex`(两把锁绝不嵌套)。
    Reward(killer);

    // 旧核心: 在尸体位置召唤 `通关召唤物体ID`(如通关宝箱)。第 10 个实参 respawnTime = 0,
    // 与旧核心逐字一致(新核心的同名函数只多了两个带默认值的形参, 不传即等价)。
    killer->SummonGameObject(tmpl.gobEntry, killed->GetPositionX(), killed->GetPositionY(),
                             killed->GetPositionZ(), killed->GetOrientation(),
                             0.0f, 0.0f, 0.0f, 0.0f, 0);
    Announce(map, sString->GetText(STR_DEADLINE_SUCCESS));
}

// --------------------------------------------------------------------------------------------------
// 旧 Deadline.cpp:143 DeadlineKill::OnMapChanged(+ 旧 Map::AddPlayerToMap 里紧跟其后的 SetActive)
// --------------------------------------------------------------------------------------------------
void Deadline::OnPlayerMapChanged(Player* player)
{
    if (!player)
        return;

    Map* map = player->GetMap();

    if (!map)
        return;

    int32 countDown = 0;
    {
        std::lock_guard<std::mutex> stateGuard(_stateMutex);

        auto itr = _states.find(map);

        // 没有状态 = 旧核心的 `countDown == 0`(未激活)
        if (itr != _states.end())
            countDown = itr->second.countDownMs;
    }

    // 旧核心: `if (!map || map->countDown == 0) return;`
    if (countDown != 0)
    {
        if (countDown < 0)
        {
            // 已失败: 每次有人进图都重新播报一次(旧核心如此, 逐字保留)
            Announce(map, sString->GetText(STR_DEADLINE_FAILED));
            SetWorldState(map, 0);
        }
        else
        {
            uint32 const leftTime = uint32(countDown / DEADLINE_ONE_MINUTE_MS + 1);
            SetWorldState(map, leftTime);

            if (sSwitch->GetOnOff(ST_DEADLINE_TIME_NOTICE))
            {
                // 同 Update(): Format 用的是静态缓冲区, 先拷成 std::string 再传(见 Deadline.h)
                std::string const text = sString->Format(sString->GetText(STR_DEADLINE_TIME_LEFT), leftTime);
                Announce(map, text);
            }
        }
    }

    // ★ 旧核心 `Map::AddPlayerToMap` 在 `sScriptMgr->OnPlayerEnterMap(...)` 之后紧跟一句
    //   `sDeadline->SetActive(this);`。新核心没有那个调用位置 ⇒ 挂在本函数的**末尾**,
    //   以保证"先 OnMapChanged(此时尚未激活 ⇒ 直接 return)、后 SetActive(激活 + 广播开始)"
    //   这个顺序与旧核心逐字一致(见 Deadline.h ★ 的完整论证)。
    SetActive(map);
}

// --------------------------------------------------------------------------------------------------
// 新架构新增: Map 销毁时丢弃它的状态
// --------------------------------------------------------------------------------------------------
// 旧核心的状态是 Map 自己的字段, 随对象销毁自动消失; 新架构按 `Map*` 存, 必须显式清理,
// 否则会留下悬空键 —— 而且 `Map*` 的地址可能被后续新建的地图复用(那时会错误地继承旧状态)。
void Deadline::OnDestroyMap(Map* map)
{
    if (!map)
        return;

    std::lock_guard<std::mutex> stateGuard(_stateMutex);
    _states.erase(map);
}
