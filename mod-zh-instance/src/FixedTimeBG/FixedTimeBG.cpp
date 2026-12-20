#include "FixedTimeBG.h"

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Battleground.h"
#include "BattlegroundScore.h"
#include "Chat.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Random.h"
#include "Reward.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "WorldSession.h"

// ==================================================================================================
// 定时战场 (FixedTimeBG) —— 序位 47b-1, 数据层 + 业务层
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/FixedTimeBG/FixedTimeBG.cpp(231 行)
//
// 与旧实现的差异(逐条对应 FixedTimeBG.h 文件头的 [已知差异] 与"新落点"):
//   1) 随机光环倒计时不再挂 `Battleground::RandomBuffInterval` 这个自定义字段, 改为本模块自管的
//      `_randomBuffTimers`(按 Battleground 实例索引, 见 FixedTimeBG.h ★);
//   2) 旧核心的 4 个可表达侵入点搬进 `AllBattlegroundScript` 的三个钩子(本文件只实现业务,
//      钩子接线全在 FixedTimeBGHooks.cpp); 另外 6 类侵入点**新核心没有钩子**, 见 [已知差异 1-4];
//   3) 表名只保留中文分支(`__战场`; 旧英文名 `_battleground` 不迁移);
//   4) 字段读取从 `GetUInt32()` / `GetBool()` 改成新核心的 `Get<T>()`(Field.h 已无旧接口);
//   5) 玩家通知从 `WorldSession::SendNotification` 改成
//      `ChatHandler(session).SendNotification(std::string_view)`
//      —— 新核心 WorldSession 上没有这个方法(见 MIGRATION_PROGRESS §4.2)。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// ★ 已修复的旧核心缺陷 (1): `SpellName[4]` 可能是空指针, 旧核心直接塞进 ostringstream
//
//   旧 FixedTimeBG.cpp:211  `oss << iter->second.bgName << " 所有玩家获得随机效果 " << spell->SpellName[4];`
//   新核心 `SpellInfo::SpellName` 是 `std::array<char const*, 16>`(SpellInfo.h:407), 索引 4 是
//   简体中文名。**该条目在 DBC/表里缺 zhCN 名字时是 nullptr** ⇒ `operator<<(const char*)` 会对
//   空指针做 `strlen` = 崩溃。旧核心的两次 `GetSpellInfo` 只保证 `spell` 本身非空, 不保证名字非空。
//   修复: 取名字前判空, 空则退化成空串(播报少一个技能名, 不影响任何状态)。
//   影响面: 仅"随机光环播报文本里技能名缺失"这一种情况; 回退 = 去掉这个三元表达式。
// --------------------------------------------------------------------------------------------------
namespace
{
    char const* SpellNameZh(SpellInfo const* spell)
    {
        return (spell && spell->SpellName[4]) ? spell->SpellName[4] : "";
    }
}

void FixedTimeBG::Load()
{
    // 旧 FixedTimeBG.cpp:16-24 的双分支:
    //     中文 `SELECT 战场类型,... FROM __战场`
    //     英文 `SELECT bgTypeId,... FROM _battleground`
    // 线上跑在 CONFIG_ZHCN_DB = true 下 ⇒ 只读中文表; 英文表 `_battleground` 不迁移。
    //
    // ⚠️ 列序即"位置契约": 旧核心用 `fields[0..17]` 按位置取值, 下面每行的字段顺序必须与
    //    .sql 建表逐字一致(apps/verify_module.py 第 [6] 项会双向核对列序与数量)。
    // ⚠️ 旧核心是 `FixedTimeBGMap.insert(...)` —— **重复的 `战场类型` 只有第一行生效**。
    //    这里同样用 `insert` 而不是 `operator[]`(后者会被后面的行覆盖), 逐字保留。
    std::unordered_map<BattlegroundTypeId, FixedTimeBGTemplate> loaded;

    if (QueryResult result = WorldDatabase.Query(
            "SELECT `战场类型`, `胜利奖励模板ID`, `失败奖励模板ID`, `结束击杀人数`,"
            " `获得奖励最小击杀数`, `获得奖励最小被杀数`, `获得奖励最小伤害值`, `获得奖励最小治疗值`,"
            " `资源或旗帜`, `是否跨阵营`, `最低血量`, `随机光环间隔时间`,"
            " `随机光环ID1`, `随机光环ID2`, `随机光环ID3`, `随机光环ID4`, `随机光环ID5`, `战场名称`"
            " FROM `__战场`"))
    {
        do
        {
            Field* fields = result->Fetch();

            FixedTimeBGTemplate tmpl;

            BattlegroundTypeId const bgTypeId = BattlegroundTypeId(fields[0].Get<uint32>());

            tmpl.winRewardTemplateId  = fields[1].Get<uint32>();
            tmpl.loseRewardTemplateId = fields[2].Get<uint32>();
            tmpl.killsForEnd          = fields[3].Get<uint32>();
            tmpl.killsForReward       = fields[4].Get<uint32>();
            tmpl.killedsForReward     = fields[5].Get<uint32>();
            tmpl.damageForReward      = fields[6].Get<uint32>();
            tmpl.healForReward        = fields[7].Get<uint32>();
            tmpl.resourcesMax         = fields[8].Get<uint32>();
            tmpl.crossFaction         = fields[9].Get<bool>();
            tmpl.limitHP              = fields[10].Get<uint32>();
            tmpl.RandomBuffInterval   = fields[11].Get<uint32>();

            for (std::size_t i = 0; i < MAX_BG_RANDOM_BUFFS; ++i)
                tmpl.randomBuffs[i] = fields[12 + i].Get<uint32>();

            tmpl.bgName = fields[17].Get<std::string>();

            loaded.insert(std::make_pair(bgTypeId, tmpl));
        } while (result->NextRow());
    }

    std::size_t loadedCount = 0;

    {
        std::lock_guard<std::mutex> guard(_dataMutex);
        _map = std::move(loaded);
        loadedCount = _map.size();
    }

    LOG_INFO("server.loading", ">> 已装载定时战场配置(序位 47b-1): {} 条。", loadedCount);

    if (loadedCount == 0)
        LOG_INFO("server.loading", ">> 未装载到 `__战场`, 序位 47b-1 的定时战场不生效。");
}

// --------------------------------------------------------------------------------------------------
// 配置查询口(旧同名函数)
// --------------------------------------------------------------------------------------------------
bool FixedTimeBG::FindTemplate(BattlegroundTypeId bgTypeId, FixedTimeBGTemplate& out) const
{
    // 内部自己加锁: 所有查询口与钩子体都只走这一个入口, 调用方不需要(也不应该)持锁 ——
    // 这样就不会出现"持 _timerMutex 时又进来取 _dataMutex"的嵌套(见 FixedTimeBG.h 的线程安全段)。
    std::lock_guard<std::mutex> guard(_dataMutex);

    auto const itr = _map.find(bgTypeId);
    if (itr == _map.end())
        return false;

    out = itr->second; // 拷出**值**(含 std::string), 锁外随便用
    return true;
}

bool FixedTimeBG::HasConfig(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl);
}

uint32 FixedTimeBG::GetLimitHP(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.limitHP : 0;
}

uint32 FixedTimeBG::GetMaxRes(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.resourcesMax : 0;
}

bool FixedTimeBG::GetCFFlag(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.crossFaction : false;
}

uint32 FixedTimeBG::GetWinRewId(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.winRewardTemplateId : 0;
}

uint32 FixedTimeBG::GetLosRewId(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.loseRewardTemplateId : 0;
}

uint32 FixedTimeBG::GetEndKilss(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.killsForEnd : 0;
}

uint32 FixedTimeBG::GetRewHeal(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.healForReward : 0;
}

uint32 FixedTimeBG::GetRewDmg(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.damageForReward : 0;
}

uint32 FixedTimeBG::GetRewKills(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.killsForReward : 0;
}

uint32 FixedTimeBG::GetRewKilleds(BattlegroundTypeId bgTypeId) const
{
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.killedsForReward : 0;
}

uint32 FixedTimeBG::GetRandomBuffInterval(BattlegroundTypeId bgTypeId) const
{
    // ⚠️ 旧核心在这一处**乘了 IN_MILLISECONDS**(表里是秒, 返回是毫秒), 逐字保留 ——
    //    改掉会让"随机光环间隔时间"整体快/慢 1000 倍。
    FixedTimeBGTemplate tmpl;
    return FindTemplate(bgTypeId, tmpl) ? tmpl.RandomBuffInterval * IN_MILLISECONDS : 0;
}

void FixedTimeBG::RewardPlayer(Player* player, BattlegroundTypeId bgTypeId, bool win)
{
    if (!player)
        return;

    // `sRew` 是 mod-zh-framework 的奖励注册表(`Rew(Player*, rewId, muilt)`), 不是领域直调 ——
    // 与旧核心 `sRew->Rew(...)` 同名同义。
    if (win)
        sRew->Rew(player, GetWinRewId(bgTypeId));
    else
        sRew->Rew(player, GetLosRewId(bgTypeId));
}

// --------------------------------------------------------------------------------------------------
// 随机光环(旧 AddRandomBuff / RemoveRandomBuff)
// --------------------------------------------------------------------------------------------------
void FixedTimeBG::AddRandomBuff(Battleground* bg, uint32 diff)
{
    if (!bg)
        return;

    // 第一段: 只碰计时器(持 _timerMutex, **不**在里面调任何会取 _dataMutex 的东西)
    bool due = false;

    {
        std::lock_guard<std::mutex> guard(_timerMutex);

        // 旧 `bg->RandomBuffInterval -= diff;`(int32 -= uint32)。见 FixedTimeBG.h ★ 的说明:
        // 这里显式转成 int32 再减, 结果与旧核心的二进制回绕逐位相同, 但不依赖隐式转换。
        int32& timer = _randomBuffTimers[bg];
        timer -= static_cast<int32>(diff);
        due = (timer <= 0);
    }

    if (!due)
        return;

    BattlegroundTypeId const bgTypeId = bg->GetBgTypeID();

    // 第二段: 取配置(内部取 _dataMutex —— 此时 _timerMutex 已释放, 两把锁不嵌套)
    uint32 const interval = GetRandomBuffInterval(bgTypeId);

    // 第三段: 写回计时器。旧核心是先赋值再判 0 ⇒ 间隔为 0 时计时器留在 0, 逐字保留。
    {
        std::lock_guard<std::mutex> guard(_timerMutex);
        _randomBuffTimers[bg] = static_cast<int32>(interval);
    }

    if (interval == 0)
        return;

    // 第四段: 取本战场的配置并挑一个有效光环(锁外)
    FixedTimeBGTemplate tmpl;

    if (!FindTemplate(bgTypeId, tmpl))
        return;

    std::vector<uint32> buffVec;

    for (std::size_t i = 0; i < MAX_BG_RANDOM_BUFFS; ++i)
        if (sSpellMgr->GetSpellInfo(tmpl.randomBuffs[i]))
            buffVec.push_back(tmpl.randomBuffs[i]);

    if (buffVec.empty())
        return;

    // 旧核心的两段式(先过滤再随机)逐字保留, 见 FixedTimeBG.h [已知差异 5]。
    uint32 const spellId = buffVec[urand(0, buffVec.size() - 1)];

    std::string notice;

    if (SpellInfo const* spell = sSpellMgr->GetSpellInfo(spellId))
        notice = Acore::StringFormat("{} 所有玩家获得随机效果 {}", tmpl.bgName, SpellNameZh(spell));

    // 第五段: 遍历玩家上光环 + 发通知。旧核心遍历的是 `bg->GetPlayers()` 里**所有**玩家,
    //         只跳过 `!player || !player->IsInWorld()` 两种, 不做阵营/存活过滤 ⇒ 逐字保留。
    for (auto const& pair : bg->GetPlayers())
    {
        Player* player = pair.second;

        if (!player || !player->IsInWorld())
            continue;

        for (std::size_t i = 0; i < buffVec.size(); ++i)
            player->RemoveAura(buffVec[i]);

        player->AddAura(spellId, player);

        // 旧核心: `player->GetSession()->SendNotification(oss.str().c_str());`
        // 新核心 WorldSession 上没有 SendNotification ⇒ 走 ChatHandler。
        // ⚠️ 参数必须显式是 `std::string_view`: ChatHandler 还有一个
        //    `SendNotification(char const* fmt, Args&&...)` 的变参重载, 传 `const char*` 会被它
        //    吃掉并把文案当 fmt 解析(见 MIGRATION_PROGRESS §4.2)。
        if (WorldSession* session = player->GetSession())
            ChatHandler(session).SendNotification(std::string_view(notice));
    }
}

void FixedTimeBG::RemoveRandomBuff(Battleground* bg, Player* player)
{
    if (!bg || !player)
        return;

    FixedTimeBGTemplate tmpl;

    if (!FindTemplate(bg->GetBgTypeID(), tmpl))
        return;

    // 旧核心不过滤 0: 未配置的槽位是 0, `RemoveAura(0)` 是空操作, 逐字保留。
    for (std::size_t i = 0; i < MAX_BG_RANDOM_BUFFS; ++i)
        player->RemoveAura(tmpl.randomBuffs[i]);
}

// --------------------------------------------------------------------------------------------------
// 战场结束时按战绩门槛补发奖励(旧 Battleground.cpp:1032-1040 胜方 / 1049-1057 败方)
// --------------------------------------------------------------------------------------------------
void FixedTimeBG::OnEndReward(Battleground* bg, Player* player, TeamId winnerTeamId)
{
    if (!bg || !player)
        return;

    BattlegroundTypeId const bgTypeId = bg->GetBgTypeID();

    // 旧核心的门槛: `FixedTimeBGMap.find(GetBgTypeID()) != FixedTimeBGMap.end()`
    FixedTimeBGTemplate tmpl;

    if (!FindTemplate(bgTypeId, tmpl))
        return;

    // ⚠️ `BattlegroundScoreMap` 在新核心是 `Battleground` 的**成员 typedef**(Battleground.h:420,
    //    在 `public:` 段内)。旧核心同样放在 `Battleground::` 里, 但旧调用点**本身就在 Battleground
    //    的成员函数里**(旧 Battleground.cpp:1032), 裸名能解析; 本模块的函数不在那个作用域
    //    ⇒ 必须写全限定 `Battleground::BattlegroundScoreMap`。
    //    与序位第三批 CustomEvent.cpp 的 `SessionMap` 同一族问题: 迁移时做了 API 改名
    //    (`sWorld->` -> `sWorldSessionMgr->`) 却漏了类型限定(**改名与限定必须成对做**)。
    //    MSVC 报 C2440 时文案里已写出全限定名(`const Battleground::BattlegroundScoreMap *`),
    //    照抄即可 —— 见 MIGRATION_PROGRESS.md 判据 7。
    Battleground::BattlegroundScoreMap const* scores = bg->GetPlayerScores();

    if (!scores)
        return;

    auto const itr = scores->find(player->GetGUID().GetCounter());

    if (itr == scores->end() || !itr->second)
        return;

    BattlegroundScore const* score = itr->second;

    // ⚠️ 旧核心读的是 `BattlegroundScore` 的**公开成员**(DamageDone / HealingDone / KillingBlows /
    //    Deaths); 新核心把这些成员收进了 `protected`(BattlegroundScore.h:67), 公开面**只剩三个**
    //    取值器: `GetKillingBlows()` / `GetDamageDone()` / `GetHealingDone()`(同文件 63-65 行)。
    //
    // ⚠️⚠️ `GetDeaths()` **也是 `protected`**(BattlegroundScore.h:105, 与成员 `Deaths` 同在
    //      :67 起的 protected 区里, 其后没有第二个 `public:`) ⇒ 模块侧**读不到被杀数**。
    //      核心内部唯一读点是 Battleground.cpp:959, 靠 `friend class Battleground`(同文件 :60)。
    //      已核: 整个 `src/server/game/Battlegrounds/` 只有这一处读出, **不存在公开读路**
    //      (`GetPlayerScores()` 只给出 `BattlegroundScore*`; 另一条"公开"路径
    //      `BuildPvPLogDataPacket()` 每个条目的长度随各战场子类的 `BuildObjectivesBlock` 变化
    //      ⇒ 无法通用解析)。
    //
    //      ⇒ 第 4 项 `Deaths >= 被杀数` 按「**代入 0**」等价替代:
    //        `被杀数 == 0` 时 `Deaths >= 0` 对 uint32 **恒真** ⇒ 用常量 true 替代, **零差异**;
    //        `被杀数 > 0` 时该项**不可表达**, 退化为只按伤害/治疗/击杀三条判定
    //        (已登记: features.txt 序位 47b-1「已知差异 5」, 含影响面与回退方案)。
    //      ⚠️ MIGRATION_PROGRESS.md 判据 6 原写"四个 `Get*()` 直接调用即可", **实测不含
    //         `GetDeaths()`** —— 该判据已在本次修复中勘误(改为"三个公开取值器")。
    //
    // ⚠️ 四个条件是 `||` 关系, 且**任一项阈值为 0 时整条 `||` 链恒真**(旧核心如此:
    //    `x >= 0` 对 uint32 恒成立) ⇒ 逐字保留, 不做"顺手加个 >0 守卫"。
    // 替补旧核心的 `score->GetDeaths() >= tmpl.killedsForReward`(被杀数读不到, 按 0 代入)。
    bool const deathsQualified = (tmpl.killedsForReward == 0);

    if (score->GetDamageDone()   >= tmpl.damageForReward
        || score->GetHealingDone() >= tmpl.healForReward
        || score->GetKillingBlows() >= tmpl.killsForReward
        || deathsQualified)
    {
        // 旧核心同一处的胜负判据是 `bgTeamId == GetTeamId(winnerTeamId)`(旧 :892),
        // 钩子已经把它换算成 TeamId ⇒ 等价写成 `GetBgTeamId() == winnerTeamId`。
        RewardPlayer(player, bgTypeId, player->GetBgTeamId() == winnerTeamId);
    }
}

void FixedTimeBG::OnDestroyBattleground(Battleground* bg)
{
    if (!bg)
        return;

    // 旧核心的计时器是 Battleground 自己的字段, 对象销毁即消失。新架构按 `Battleground*` 存表
    // ⇒ 必须在这里 erase, 否则地址被后续新建的同址战场复用时, 会错误地继承上一场的倒计时残值。
    std::lock_guard<std::mutex> guard(_timerMutex);
    _randomBuffTimers.erase(bg);
}
