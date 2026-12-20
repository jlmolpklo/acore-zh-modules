// ==================================================================================================
// mod-zh-misc / B8 · 序位 72 Quest(任务增强) —— 业务层
//
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/Quest/`
//         (QuestMod.h 40 行 UTF-8 / QuestMod.cpp 268 行 **GBK** / QuestScripts.cpp 278 行 **GBK**)
//
// ★ 旧 `Quest/` 目录含**两类完全无关**的东西, 本文件只承载第一类:
//     A) `QuestMod` —— 数据表驱动的"任务增强"单例(QuestMod.h + 本文件 + QuestHooks.cpp);
//     B) `QuestScripts.cpp` 的两个**内容脚本**(`NPC_Quest` 翡翠四龙 / `npc_remulus` 净化灰烬使者),
//        与 QuestMod **零共享**(不共用表、不共用单例) ⇒ 见 QuestScripts.h / QuestScripts.cpp。
// ==================================================================================================
//
// (1) 旧核心形态与侵入面(共 6 处)
// --------------------------------------------------------------------------------------------------
//   `QuestMod` 是单例, 持有两个**文件级全局**容器:
//     `QuestModMap`    : 任务ID -> { reqId, desReq, telePosId, randomRewId[4], rewChance[4] }
//     `QuestRandomMap` : 任务ID -> 接到几率
//   由 `DataLoader.cpp:218 sQuestMod->Load()` 从世界库装载。六个侵入面:
//     a) `Player.cpp:16335`      `Player::CanAddQuest()` 顶部 → 需求门槛(可拒绝接任务)   【改核心】
//     b) `GossipDef.cpp:376`     `PlayerMenu::SendQuestGiverQuestDetails()` → 详情附加文本【改核心】
//     c) `QuestHandler.cpp:298`  `HandleQuestgiverChooseRewardOpcode()` → 交任务随机奖励 【改核心】
//     d) `MainFunc.cpp:520`      `case MF_QUEST_TELE`     → `AddTeleGossip(pl, obj)`
//     e) `MainFunc.cpp:328`      `case SENDER_QUEST_TELE` → `Tele(pl, action)`
//     f) `MainFunc.cpp:561`      `case MF_RANDOM_QUEST`   → `AddAllRandomQuest(pl)`
//   ⚠️ `FunctionCollection.cpp:140/163/590` 另有三处 `sQuestMod->…` 调用, 但**全部在注释里**
//      ⇒ 不构成侵入面(与序位 67 的 `SpellHandler.cpp` 死 include 同类)。
//
// (2) 新核心落点对照
// --------------------------------------------------------------------------------------------------
//   a) + b) → **无钩子** ⇒ 不迁移, 逐条留证见 (3)。
//   c)      → `CreatureScript::OnQuestReward` + `GameObjectScript::OnQuestReward`
//             (核心调用点 `QuestHandler.cpp:297` / `:329`, 在 `Player::RewardQuest()` 之后、
//              发"下一个任务"之前)。
//             ⚠️ 旧核心那次调用在 `switch (object->GetTypeId())` **之前**、对**所有**类型执行;
//                新核心的钩子只覆盖 `TYPEID_UNIT` / `TYPEID_GAMEOBJECT` 两支。判据: 该 CMSG
//                处理器(`HandleQuestgiverChooseRewardOpcode`)的 switch **只有这两支**
//                ⇒ 覆盖面对玩家侧**完全等价**。
//             ⚠️ 不覆盖"GM 命令 `.quest complete`"等非 CMSG 路径 —— 旧核心同样不覆盖
//                (它只改了这个 CMSG 处理器) ⇒ 仍等价。
//   d)      → `sMF->RegisterHandler(MF_QUEST_TELE, ...)`
//             ⚠️ `MF_QUEST_TELE` 枚举**已在** framework
//                (`mod-zh-framework/src/MainFunc/MainFunc.h:44`, 序位 13 照搬旧枚举),
//                但**全仓零 handler 注册** ⇒ 本序位落地前该菜单项是**死的**
//                (判据 12 第四种形态: "分发点已就位 + 订阅方不存在")。
//   e)      → `sMF->RegisterSender(QUEST_TELE_SENDER = 7000, ...)`
//             (旧 `FunctionCollection.h:5 #define SENDER_QUEST_TELE 7000`)
//   f)      → `sMF->RegisterHandler(MF_RANDOM_QUEST, ...)`(同上, 枚举在 framework `:56`)
//
// (3) **不迁移**的两个子功能 —— 逐条留证(用户 2026-09-21 拍板: 迁 c/d/e/f, 不迁 a/b)
// --------------------------------------------------------------------------------------------------
//   ① 接任务前需求判定(旧 `QuestMod::CanTakeQuest`, 侵入面 a)
//      旧实现: `Player::CanAddQuest` 顶部 `if (!sQuestMod->CanTakeQuest(this, questId)) return false;`
//              —— 不满足 `sReq->Check(reqId)` 就**拒绝接任务**; `desReq` 为真时再 `sReq->Des()`
//              消耗那份需求。
//      ★ 新核心 `Player::CanAddQuest`(`src/server/game/Entities/Player/PlayerQuest.cpp:266`)
//        函数体内**一处 `sScriptMgr->` 都没有**; `Player::CanTakeQuest`(`:250`)同理 ——
//        它只串联一串内置 `SatisfyQuest*` 校验。
//      ★ 钩子清单(`ScriptDefines/PlayerScript.h` 全文 858 行)**没有** `CanAddQuest` /
//        `CanTakeQuest` 之类的可拦截钩子; `CreatureScript::OnQuestAccept` 的返回值在
//        `Player::AddQuestAndCheckCompletion`(`PlayerQuest.cpp:437/444/463`)里被**丢弃**
//        ⇒ 无法拒绝。
//      ⇒ **[不可表达]**。**不做**"先放行再 `RemoveActiveQuest`"式的补救: 那是**发明行为**
//        (任务日志会闪一下、自动完成型任务可能已 `CompleteQuest`、gossip 里那条任务仍可见),
//        与旧核心语义不等价。
//      ★ 运营替代方案(**不需代码**): 把这类门槛写进核心的 `conditions` 表 —— 它由
//        `Player::CanTakeQuest` → `SatisfyQuestConditions` 消费。但表达力只有**重叠子集**
//        (等级/任务/物品/声望/阵营/职业/种族/成就/光环…), **没有**自定义体系那几项
//        (军衔 / 会员 / 自定义等级 / 转生 / 灵力 / 积分 / 自定义阵营)。
//
//   ② 任务详情附加描述(旧 `QuestMod::GetExtraDes`, 侵入面 b)
//      旧实现: `PlayerMenu::SendQuestGiverQuestDetails` 里
//              `data << questDetails + sQuestMod->GetExtraDes(...)` —— 在任务详情正文后追加
//              "接受任务需要满足(并消耗) …" 与 "完成任务有 N% 几率获得 …" 两段。
//      ★ 新核心 `PlayerMenu::SendQuestGiverQuestDetails`(`GossipDef.cpp:388`)函数体内只有
//        `OnPlayerShouldBeRewardedWithMoneyInsteadOfExp` 与 `OnPlayerQuestComputeXP` 两个钩子,
//        **没有任何"改详情文本"的钩子**; `PlayerScript.h` 全文也没有。
//      ⇒ **[不可表达]**。**运营替代方案**: 把说明**静态**写进 `quest_template` 的
//        `Details` / `Objectives` 字段(纯数据, 不需代码); 代价是"按玩家当前状态动态计算"
//        那部分没了(旧核心会按 `sReq->GetDescription` 列出玩家还差什么)。
//
//   ★ 表侧影响: `_任务` 的 `接受任务需求模板ID` / `是否消耗需求` 两列**保留但无消费者**
//     (保留是为了与线上表逐字一致, 也为了将来新核心补出钩子时能直接复活)。
//     详见 `sql/base/mod_zh_misc_world.sql` 的 `_任务` 注释。
//
//   ★ 复位判据: 若新核心将来在 `Player::CanAddQuest` / `SendQuestGiverQuestDetails` 里补出
//     脚本钩子(上游有相关讨论), 恢复方式 = 本模块加两个钩子实现:
//       ① 钩子里查 `_任务.接受任务需求模板ID` → `sReq->Check` / `sReq->Des`;
//       ② 钩子里拼 `sReq->GetDescription` + `sRew->GetDescription` 追加到详情文本。
//     届时**表侧不需要任何改动**(两列一直都在)。
//
// (4) 已修复的旧核心缺陷
// --------------------------------------------------------------------------------------------------
//   (a) **文件级全局容器 + 完全无锁**。旧核心把 `QuestModMap` / `QuestRandomMap` 定义在 .cpp
//       顶层, `Load()` 清空重填, 而 `RandomReward()` 跑在**地图线程**、MainFunc 三个入口跑在
//       **世界会话线程** ⇒ 与 `Load()`(世界线程)并发读写 `unordered_map` = 未定义行为
//       (迭代器失效 / 崩溃)。本模块改为**私有成员 + `std::mutex`**。
//   (b) **随机任务池耗尽时静默失败**。旧 `AddRandomQuest()`: 若所有候选都已在任务日志里
//       (`randomMap` 为空), 则 `sum = 0` ⇒ `frand(0, 0) = 0` ⇒ 加权循环的 `rand < sum`
//       (`0 < 0`)恒假 ⇒ `questId` 停在 0 ⇒ `GetQuestTemplate(0)` 返回 `nullptr` ⇒
//       **`return false` 且不发任何提示**。玩家点了菜单项**没有任何反应**。
//       本模块补一条同风格提示(属**修复**, 不是发明新功能)。
//   (c) **`std::sort` 的比较器返回 `int` 而不是 `bool`**(旧 `QuestMod.cpp:214`)。`std::sort`
//       要求比较器 bool-convertible; 返回 `int` 虽能编过, 但违反契约。本模块改为 `bool`。
//       ⚠️ **排序本身保留** —— 它对加权抽取的**分布没有影响**(累加和法对任意顺序等价),
//       但删掉会改变"同一个随机数命中哪个任务" ⇒ 为与旧核心**逐字等价**而保留。
//   (d) **`count` 一个变量兼三种语义**。旧变量初值 1, 每遇一个"进行中"的任务 `++`, 最终既当
//       上限判据、又当显示序号 ⇒ 极易读错。本模块拆成 `inProgressCount`(进行中个数)与
//       `ordinal = inProgressCount + 1`(本次这一个的序号), **取值与旧核心逐字一致**。
//   (e) **`Load()` 用 `insert`, 重复 `任务ID` 时静默保留先出现的行**。运维**修正**一行配置后
//       新值会被静默忽略(改了半天没生效, 且无任何日志) —— 这是真会咬人的坑。本模块改为
//       后行覆盖(`map[key] = value`), 并登记为**有意的行为差异**。
//   (f) **`CanAddQuest` 失败时仍然报"领取成功"**。旧核心
//       `if (player->CanAddQuest(...)) player->AddQuestAndCheckCompletion(...);` **不看返回值**,
//       无论成败都往下发 `"领取随机任务 [X] (N/5)"` 并 `return true` ⇒ 任务日志已满时玩家收到
//       假提示, 且 `AddAllRandomQuest()` 会白转 5 圈。本模块改为失败即 `return false`(不再发提示),
//       这正是 `AddAllRandomQuest()` 的循环本来就期望的语义。
//   ⚠️ 以下两条**不计入缺陷数**(属既有基线, 或刻意保留):
//       * `_任务_随机配置.接到几率` 对**负数 / 0** 无防护(负几率会让累加和倒退 ⇒ 该任务几乎
//         抽不到)。本模块保持同一行为(不发明校验), 属**运营数据自洽性**问题。
//       * "该任务是否由物品发起"的检查(`Finder<...>(questId, &ItemTemplate::StartQuest)`)
//         要**遍历全部物品模板**; 本模块保持原样 —— 建反向索引需要假定"物品模板先于本表装载"
//         这一**装载顺序**, 而 `OnLoadCustomDatabaseTable` 的调用时机不由本模块决定
//         ⇒ 宁可保留 O(N) 扫描, 也不引入顺序依赖。
//
// (5) 数据库侧
// --------------------------------------------------------------------------------------------------
//   两张表都取自旧核心 SELECT 的**中文分支**(`sWorld->getBoolConfig(CONFIG_ZHCN_DB) ? …`):
//     `_任务`          ← `_quest_mod`    (12 列; 本模块消费其中 10 列)
//     `_任务_随机配置` ← `_quest_random` (2 列)
//   线上跑在 `CONFIG_ZHCN_DB = true` 下 ⇒ 中文名**就是**线上真实表名
//   ⇒ **零迁移**(不改名、不搬数据、不 DROP; 与序位 67 `__全服提示` / 69 `__抢答` 同一判据)。
//   中英对照登记见 `mod-zh-base/CONVENTIONS.md` §4.5 的 `_任务` / `_任务_随机配置` 两行。
//   依赖的 framework 接缝(均已落地): `_模板_坐标`(`sCustomScript->GetCoord`, 序位 12)、
//   `_模板_需求`(`sReq`, 序位 9)、`_模板_奖励`(`sRew`, 序位 10)。
//
// (6) 并发模型
// --------------------------------------------------------------------------------------------------
//   见 `QuestMod.h` 的私有成员注释。总原则: **锁内只做容器读改写, 锁外做一切核心调用 /
//   发奖 / 发包** —— `sObjectMgr->GetQuestTemplate` / `player->IsActiveQuest` /
//   `AddGossipItemFor` / `sRew->Rew` / `player->TeleportTo` 一律在锁外。
// ==================================================================================================

#include "QuestMod.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "Chat.h"            // ChatHandler(SendNotification / PSendSysMessage)
#include "DatabaseEnv.h"     // WorldDatabase
#include "GossipDef.h"       // PlayerTalkClass / DEFAULT_GOSSIP_MESSAGE
#include "ItemTemplate.h"    // ItemTemplateContainer / ItemTemplate::ItemId
#include "Language.h"        // LANG_COMMAND_QUEST_STARTFROMITEM
#include "Log.h"             // LOG_INFO / LOG_ERROR
#include "Object.h"          // Object
#include "ObjectMgr.h"       // sObjectMgr
#include "Player.h"
#include "QueryResult.h"     // QueryResult / Field
#include "QuestDef.h"        // Quest / QUEST_STATUS_REWARDED
#include "Reward.h"          // sRew(framework 序位 10 的 `_模板_奖励`)
#include "ScriptedGossip.h"  // AddGossipItemFor
#include "Scripts.h"         // sCustomScript->GetCoord(framework 序位 12 的 `_模板_坐标`)
#include "SharedDefines.h"   // GOSSIP_ICON_CHAT / LANG_UNIVERSAL
#include "StringFormat.h"    // Acore::StringFormat
#include "Util.h"            // Finder
#include "WorldSession.h"    // WorldSession::SendAreaTriggerMessage

namespace
{
// 世界库 `_任务` / `_任务_随机配置`。列名与列序必须与 `sql/base/mod_zh_misc_world.sql` 的
// 建表**逐字一致**(apps/verify_module.py 第 [6] 项双向核对)。
//
// ⚠️ 表名是**中文**。旧核心 `QuestMod.cpp:18/45` 是
//     `sWorld->getBoolConfig(CONFIG_ZHCN_DB) ? "…FROM _任务" : "…FROM _quest_mod"`
//     的三元式, 线上跑中文分支 ⇒ 中文名就是线上真实表名(CONVENTIONS.md §4.5 / §4.6)。
//     英文表 `_quest_mod` / `_quest_random` **不迁移**(线上未使用; 与序位 37 `__招募` /
//     60 `__玩家掉落` / 61 `__自定义阵营` / 67 `__全服提示` / 69 `__抢答` 同一判据)。
//
// ⚠️ 这里用**裸 SQL** 而不是 `PreparedStatement`: 语句枚举(`WORLD_SEL_*`)在核心源码里,
//     本模块不许改核心 ⇒ 加不了语句 ID(与 B5 序位 47b-3 / B6 各序位同一判据)。
//     两张表都是运维手工维护的少量配置行, 且只在启动 / 手工 `.reload config` 时查一次。
//
// ⚠️ `_任务` 的 SELECT **刻意省略** `接受任务需求模板ID` / `是否消耗需求` 两列 —— 它们属
//     "不迁移的子功能 ①"(见文件头 (3)), 本模块无消费者。省略后剩余列仍是建表列序的
//     **有序子序列**(verify_module.py 第 [6] 项明确允许这种写法)。
char const* const kSelectQuestModSql =
    "SELECT `任务ID`,`任务传送坐标ID`,"
    "`随机奖励模板ID1`,`随机奖励模板ID2`,`随机奖励模板ID3`,`随机奖励模板ID4`,"
    "`随机奖励几率1`,`随机奖励几率2`,`随机奖励几率3`,`随机奖励几率4` FROM `_任务`";

char const* const kSelectQuestRandomSql =
    "SELECT `任务ID`,`接到几率` FROM `_任务_随机配置`";
} // namespace

void QuestMod::Load()
{
    // 先装到局部容器, 最后一次换入(与序位 67 ServerAnnounce 同款: 不会出现"清了一半再失败"
    // 的半截状态, 也不会让并发读者看到空容器)。
    std::unordered_map<uint32, QuestModTemplate> loadedMod;
    std::unordered_map<uint32, float>            loadedRandom;

    if (QueryResult result = WorldDatabase.Query(kSelectQuestModSql))
    {
        do
        {
            Field* fields = result->Fetch();

            // ⚠️ 新核心 `Field`(`src/server/database/Database/Field.h`)**已无** `GetUInt32()` /
            //    `GetFloat()` 这类旧取值器, 只剩模板 `Get<T>()`(`Field.h:112/118`) ⇒
            //    旧核心的 `fields[i].GetUInt32()` 一律写成 `fields[i].Get<uint32>()`。
            //    列↔类型: INT UNSIGNED -> `Get<uint32>()`, FLOAT -> `Get<float>()`。
            //    (与已迁模块 mod-zh-economy/Gift.cpp:56 / mod-zh-items/ItemMod.cpp:43 同款写法。)
            uint32 const questId = fields[0].Get<uint32>();

            QuestModTemplate temp;
            temp.telePosId = fields[1].Get<uint32>();
            for (uint32 i = 0; i < QUEST_MOD_REW_COUNT; ++i)
                temp.randomRewId[i] = fields[2 + i].Get<uint32>();
            for (uint32 i = 0; i < QUEST_MOD_REW_COUNT; ++i)
                temp.rewChance[i] = fields[6 + i].Get<uint32>();

            // ★ 已修复的旧核心缺陷 (e): 旧核心用 `insert`, 重复 `任务ID` 时**静默保留先出现的行**
            //   ⇒ 运维修正一行配置后新值被静默忽略。这里改为后行覆盖。
            loadedMod[questId] = temp;
        } while (result->NextRow());
    }

    if (QueryResult result = WorldDatabase.Query(kSelectQuestRandomSql))
    {
        do
        {
            Field* fields = result->Fetch();

            uint32 const questId = fields[0].Get<uint32>();
            float const  chance  = fields[1].Get<float>();

            // 旧核心同判据: 任务模板不存在 ⇒ 跳过(该行是脏数据, 进容器也永远抽不中)。
            if (!sObjectMgr->GetQuestTemplate(questId))
                continue;

            loadedRandom[questId] = chance;
        } while (result->NextRow());
    }

    size_t modCount    = 0;
    size_t randomCount = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _questModMap.swap(loadedMod);
        _questRandomMap.swap(loadedRandom);
        modCount    = _questModMap.size();
        randomCount = _questRandomMap.size();
    }

    LOG_INFO("module.mod-zh-misc",
        ">> 已装载 {} 条任务增强配置(`_任务`) / {} 条随机任务配置(`_任务_随机配置`)。",
        modCount, randomCount);
}

// --------------------------------------------------------------------------------------------------
// 只读出口(锁内完成; 供钩子层在锁外做副作用)
// --------------------------------------------------------------------------------------------------

std::vector<uint32> QuestMod::GetTeleportableQuestIds() const
{
    std::lock_guard<std::mutex> lock(_mutex);

    std::vector<uint32> questIds;
    questIds.reserve(_questModMap.size());

    for (auto const& [questId, config] : _questModMap)
    {
        // 旧 `AddTeleGossip` 循环内的守卫 `itr->second.telePosId != 0` —— 收进快照,
        // 让调用方拿到的就是"可传送"的行。
        if (config.telePosId != 0)
            questIds.push_back(questId);
    }

    return questIds;
}

uint32 QuestMod::GetTelePosId(uint32 questId) const
{
    std::lock_guard<std::mutex> lock(_mutex);

    auto const itr = _questModMap.find(questId);
    return itr == _questModMap.end() ? 0 : itr->second.telePosId;
}

QuestModTemplate QuestMod::GetRandomRewards(uint32 questId) const
{
    std::lock_guard<std::mutex> lock(_mutex);

    auto const itr = _questModMap.find(questId);
    // 未配 ⇒ 返回全 0 的默认值。调用方 `RollChance(0)` 恒假 ⇒ 与旧核心 `itr == end()` 时
    // "什么都不做"**观测等价**(省掉一个 `bool` 返回值)。
    return itr == _questModMap.end() ? QuestModTemplate{} : itr->second;
}

std::vector<std::pair<uint32, float>> QuestMod::SnapshotRandomQuests() const
{
    std::lock_guard<std::mutex> lock(_mutex);

    // ⚠️ 遍历顺序 = `unordered_map` 的迭代顺序 —— 与旧核心 `for (it = QuestRandomMap.begin(); …)`
    //    完全一致。后面那次按几率排序会把它变成确定顺序, 但**并列几率的相对次序**仍取决于这里
    //    ⇒ 保留同一遍历方式是为了让"同一个随机数命中哪个任务"与旧核心逐字等价。
    std::vector<std::pair<uint32, float>> entries;
    entries.reserve(_questRandomMap.size());

    for (auto const& [questId, chance] : _questRandomMap)
        entries.emplace_back(questId, chance);

    return entries;
}

// --------------------------------------------------------------------------------------------------
// ① 任务传送(旧 `AddTeleGossip()` / `Tele()`)
// --------------------------------------------------------------------------------------------------

void QuestMod::AddTeleGossip(Player* player, Object* obj)
{
    if (!player || !obj)
        return;

    // 锁内取快照; `IsActiveQuest` / `GetQuestTemplate` / gossip 调用一律在锁外(见文件头 (6))。
    for (uint32 const questId : GetTeleportableQuestIds())
    {
        if (!player->IsActiveQuest(questId))
            continue;

        Quest const* quest = sObjectMgr->GetQuestTemplate(questId);
        if (!quest)
            continue;   // 旧核心同判据: 任务模板不存在 ⇒ 不列该条目

        AddGossipItemFor(player, GOSSIP_ICON_CHAT, quest->GetTitle(), QUEST_TELE_SENDER, questId);
    }

    // 旧核心 `SEND_GOSSIP_MENU` 宏 ⇒ 新核心 `PlayerMenu::SendGossipMenu`。
    // 旧核心对"生物载体"用 `obj->GetEntry()`(NPC 的 gossip 菜单 id), 其余载体用
    // `DEFAULT_GOSSIP_MESSAGE`(0xffffff) —— 逐字保留。
    if (obj->ToCreature())
        player->PlayerTalkClass->SendGossipMenu(obj->GetEntry(), obj->GetGUID());
    else
        player->PlayerTalkClass->SendGossipMenu(DEFAULT_GOSSIP_MESSAGE, obj->GetGUID());
}

void QuestMod::Tele(Player* player, uint32 questId)
{
    if (!player)
        return;

    uint32 const posId = GetTelePosId(questId);
    if (posId == 0)
        return;

    // 坐标走 framework 序位 12 的公开接缝(旧核心直接读全局 `PosMap` —— 那正是"领域直读框架
    // 全局容器"的写法, 新架构下改为查接口)。
    CoordTemplate coord;
    if (!sCustomScript->GetCoord(posId, coord))
        return;   // 坐标未配 ⇒ 静默(旧核心 `it == PosMap.end()` 时同样什么都不做)

    player->TeleportTo(coord.MapId, coord.X, coord.Y, coord.Z, coord.O);
}

// --------------------------------------------------------------------------------------------------
// ② 交任务随机奖励(旧 `RandomReward()`)
// --------------------------------------------------------------------------------------------------

void QuestMod::RandomReward(Player* player, uint32 questId)
{
    if (!player)
        return;

    // 锁内取快照(至多 4 条); 掷骰与发奖在锁外 —— `sRew->Rew()` 会进 DB / 其它模块,
    // 属"长路径", 绝不在锁内调用(见文件头 (6))。
    QuestModTemplate const config = GetRandomRewards(questId);

    for (uint32 i = 0; i < QUEST_MOD_REW_COUNT; ++i)
    {
        if (RollChance(config.rewChance[i]))
            sRew->Rew(player, config.randomRewId[i]);
    }
}

bool QuestMod::RollChance(uint32 chance)
{
    // 旧 `CanRandomReward()`: `urand(1, 100) <= chance` —— 逐字保留。
    // ⚠️ 两个边界都与旧核心一致: `chance >= 100` ⇒ 恒真; `chance == 0` ⇒ 恒假(`urand` 下界为 1)。
    return urand(1, 100) <= chance;
}

// --------------------------------------------------------------------------------------------------
// ③ 随机任务(旧 `AddRandomQuest()` / `AddAllRandomQuest()`)
// --------------------------------------------------------------------------------------------------

bool QuestMod::AddRandomQuest(Player* player)
{
    // `ChatHandler(...).SendNotification` 内部是 `m_session->SendPacket(...)`(**无判空**)
    // ⇒ 这里必须守住 session(本路径由 MainFunc 菜单触发, 玩家必然在线, 属防御)。
    if (!player || !player->GetSession())
        return false;

    std::vector<std::pair<uint32, float>> const randomQuests = SnapshotRandomQuests();
    if (randomQuests.empty())
    {
        // 旧核心是 `sLog->outString("_quest_random未配置随机任务")` + `return false`(玩家侧无提示)
        // —— 日志等级从"通用输出"提到 ERROR, 便于运维发现配置缺失。
        LOG_ERROR("module.mod-zh-misc", ">> `_任务_随机配置` 未配置随机任务, 无法发放。");
        return false;
    }

    // 旧核心把两个语义混在一个 `count` 里(见文件头缺陷 (d)):
    //   `inProgressCount` = 任务日志里"属于随机任务池且尚未领奖"的个数;
    //   `ordinal`         = 本次要发的这一个的序号(= inProgressCount + 1), 用于显示 "(N/5)"。
    uint32 inProgressCount = 0;

    // 可领的候选: 没接过 或 已领奖(随机任务**可重复领** —— 旧核心同判据)。
    std::vector<std::pair<uint32, float>> candidates;
    candidates.reserve(randomQuests.size());

    auto const& statusMap = player->getQuestStatusMap();
    for (auto const& [questId, chance] : randomQuests)
    {
        auto const itr = statusMap.find(questId);
        if (itr == statusMap.end())
            candidates.emplace_back(questId, chance);       // 从未接过 ⇒ 可领
        else if (itr->second.Status != QUEST_STATUS_REWARDED)
            ++inProgressCount;                              // 进行中 ⇒ 占一个名额
        else
            candidates.emplace_back(questId, chance);       // 已领奖 ⇒ 可再领
    }

    if (inProgressCount + 1 > QUEST_RANDOM_QUEST_LIMIT)
    {
        // 旧核心文案: `"你不能领取更多随机任务 (5/5)"`(两个数都写死 MAX)。
        ChatHandler(player->GetSession()).SendNotification(
            Acore::StringFormat("你不能领取更多随机任务 ({}/{})",
                QUEST_RANDOM_QUEST_LIMIT, QUEST_RANDOM_QUEST_LIMIT));
        return false;
    }

    // ★ 已修复的旧核心缺陷 (b): 候选为空(池子里的任务全在进行中)时, 旧核心会一路走到
    //   `GetQuestTemplate(0)` 拿到 `nullptr` 再静默 `return false` —— 玩家点了菜单项
    //   **没有任何反应**。这里补一条同风格提示。
    if (candidates.empty())
    {
        ChatHandler(player->GetSession()).SendNotification(
            "没有可领取的随机任务(该领的任务都在进行中)。");
        return false;
    }

    // 加权抽取(旧 `QuestMod.cpp:209-235`)。
    // ⚠️ 旧核心在抽取前对 `vtMap` 做了一次 `sort`(比较器还错写成返回 `int`) —— 这里**保留排序**:
    //    它不影响分布(累加和法对任意顺序等价), 但删掉会改变"同一个随机数命中哪个任务"
    //    ⇒ 为逐字等价而保留; 只把比较器返回类型修成 `bool`(见文件头缺陷 (c))。
    std::sort(candidates.begin(), candidates.end(),
        [](std::pair<uint32, float> const& lhs, std::pair<uint32, float> const& rhs) -> bool
        {
            return lhs.second < rhs.second;
        });

    float sum = 0.0f;
    for (auto const& candidate : candidates)
        sum += candidate.second;

    float const roll = frand(0, sum);

    uint32 questId = 0;
    sum = 0.0f;
    for (auto const& candidate : candidates)
    {
        sum += candidate.second;
        if (roll < sum)
        {
            questId = candidate.first;
            break;
        }
    }

    Quest const* quest = sObjectMgr->GetQuestTemplate(questId);
    if (!quest)
        return false;   // 旧核心同判据(抽到 0 / 任务模板不存在 ⇒ 静默失败)

    // 旧核心的守卫: 该任务若**由物品发起**(`ItemTemplate::StartQuest`), 不通过本菜单发放
    // —— 否则那个起始物品会失去意义。⚠️ 这是对**全部物品模板**的线性扫描, 见文件头 (4) 末注。
    ItemTemplateContainer const* itemTemplates = sObjectMgr->GetItemTemplateStore();
    auto const itr = std::find_if(itemTemplates->begin(), itemTemplates->end(),
        Finder<uint32, ItemTemplate>(questId, &ItemTemplate::StartQuest));
    if (itr != itemTemplates->end())
    {
        ChatHandler(player->GetSession()).PSendSysMessage(LANG_COMMAND_QUEST_STARTFROMITEM,
            questId, itr->second.ItemId);
        return false;
    }

    // ★ 已修复的旧核心缺陷 (f): 旧核心 `if (player->CanAddQuest(...)) AddQuestAndCheckCompletion(...)`
    //   **不看返回值**, 无论成败都往下发"领取成功"的提示并 `return true` ⇒ 任务日志已满时
    //   玩家收到假提示, 且 `AddAllRandomQuest()` 会白转 5 圈。这里失败即返回。
    if (!player->CanAddQuest(quest, true))
        return false;

    player->AddQuestAndCheckCompletion(quest, nullptr);

    // 旧核心文案: `"领取随机任务 [" << title << "] (" << count << "/" << MAX << ")"`,
    // 其中 `count` = 本次这一个的序号。
    player->GetSession()->SendAreaTriggerMessage("领取随机任务 [{}] ({}/{})",
        quest->GetTitle(), inProgressCount + 1, QUEST_RANDOM_QUEST_LIMIT);

    return true;
}

void QuestMod::AddAllRandomQuest(Player* player)
{
    // 旧 `QuestMod.cpp:263-268`: 最多发 `MAX_RANDOM_QUEST_COUNT` 个, 失败即停。
    for (uint32 i = 0; i < QUEST_RANDOM_QUEST_LIMIT; ++i)
    {
        if (!AddRandomQuest(player))
            break;
    }
}
