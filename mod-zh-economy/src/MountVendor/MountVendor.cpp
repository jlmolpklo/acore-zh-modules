#include "MountVendor.h"

#include <algorithm>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Chat.h"
#include "Common.h"
#include "Creature.h"
#include "DataLoader.h"
#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "Log.h"
#include "Player.h"
#include "QueryResult.h"
#include "Requirement.h"
#include "SpellAuraDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"

// ==================================================================================================
// 坐骑商人 (MountVendor) —— B6 经济域, 序位 54
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/MountVendor/{MountVendor.h,MountVendor.cpp}
//         + 核心 Player.h:1530-1533 的 4 个字段 + Player.cpp:891-895 的置初值
//         + Player.cpp:2265-2274 的试乘心跳 + CommonFunc.cpp 的 `case 997` 回执
//
// 侵入面映射、假面板 997 的核对、锁的选型见 MountVendor.h 与本文件的分段注释。
// ==================================================================================================

// --------------------------------------------------------------------------------------------------
// 装载 `_坐骑_预览与售卖`。调用点 = 旧 `DataLoader.cpp` 的 `LoadAll() -> sMountVendor->Load()`。
//
// ⚠️ 旧核心是 `CONFIG_ZHCN_DB ? 中文 : 英文` 双分支(MountVendor.cpp:13-15):
//       中文 `SELECT 坐骑技能ID,购买需求模板ID,是否售卖 FROM _坐骑_预览与售卖`
//       英文 `SELECT mountSpellId,reqId,onSale FROM _mount_vendor`
//    线上跑在 `CONFIG_ZHCN_DB = true` 下 ⇒ 真实表名是中文那个。
//    与其它已迁模块同款: **只按中文名读写**, 英文分支 `_mount_vendor` 不迁移。
//
// ⚠️ 旧核心是 `do { ... } while (NextRow())` **遍历全表**, 且用 `MountVendorVec.push_back(...)`
//    ⇒ **保留重复行**(与序位 51 LuckDraw 的 `insert` 相反, 与序位 52 Gift 的 push_back 相同)。
//    `OnSale` / `GetReqId` 都是"从前往后取第一个匹配" ⇒ 重复行的实际效果是"后面的行读不到"。
//    这里逐字保留 `push_back`。
// --------------------------------------------------------------------------------------------------
void MountVendor::Load()
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_mounts.clear();

    QueryResult result = WorldDatabase.Query("SELECT 坐骑技能ID, 购买需求模板ID, 是否售卖 FROM _坐骑_预览与售卖");
    if (!result)
    {
        LOG_WARN("modules.mod-zh-economy", "MountVendor: `_坐骑_预览与售卖` 为空或未导入 —— 坐骑商人不可用");
        return;
    }

    do
    {
        Field* fields = result->Fetch();

        // ⚠️ 新核心 `Field`(src/server/database/Database/Field.h) **已无** `GetUInt32()` /
        //    `GetBool()` 这类旧取值器, 只剩模板 `Get<T>()`。列↔类型对应见 Field.h 文件头:
        //    INT -> Get<uint32>, TINYINT -> Get<bool>。
        MountVendorTemplate temp;
        temp.spellId = fields[0].Get<uint32>();
        temp.reqId   = fields[1].Get<uint32>();
        temp.onSale  = fields[2].Get<bool>();

        m_mounts.push_back(temp);
    } while (result->NextRow());

    LOG_INFO("modules.mod-zh-economy", "MountVendor: 已装载 {} 条坐骑配置", m_mounts.size());
}

// --------------------------------------------------------------------------------------------------
// 旧 `MountVendorScript::OnSale(uint32)`(MountVendor.cpp:159-170) 的逐字等价实现。
// 旧代码遍历全表、**命中第一条即返回** `onSale`; 未命中返回 false。
// ⚠️ 是"命中第一条即返回", 不是"最后一条胜出" ⇒ 用 find_if 保序。
// --------------------------------------------------------------------------------------------------
bool MountVendor::IsOnSale(uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    auto itr = std::find_if(m_mounts.begin(), m_mounts.end(), [spellId](MountVendorTemplate const& mount)
    {
        return mount.spellId == spellId;
    });

    return itr != m_mounts.end() && itr->onSale;
}

// 旧 `MountVendorScript::GetReqId(uint32)`(MountVendor.cpp:185-196): 同样"命中第一条即返回",
// 未命中返回 0。
uint32 MountVendor::GetRequirementId(uint32 spellId) const
{
    std::lock_guard<std::mutex> guard(m_mutex);

    auto itr = std::find_if(m_mounts.begin(), m_mounts.end(), [spellId](MountVendorTemplate const& mount)
    {
        return mount.spellId == spellId;
    });

    return itr != m_mounts.end() ? itr->reqId : 0;
}

// --------------------------------------------------------------------------------------------------
// 旧 `MountVendorScript::IsFlyMount(uint32)`(MountVendor.cpp:172-183)。
// 判据 = 该法术的**任一**效果带 `SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED`。
// ⚠️ 旧代码是 `for (i < MAX_SPELL_EFFECTS) if (...) return true;` —— "任一命中即为飞行"。
//    新核心 `SpellInfo::Effects` 是 `std::array<SpellEffectInfo, MAX_SPELL_EFFECTS>`
//    (SpellInfo.h:417) ⇒ 用 any_of 表达, 语义逐字一致。
//    法术不存在时返回 false(旧 `if (!spellInfo) return false;`)。
// --------------------------------------------------------------------------------------------------
bool MountVendor::IsFlyingMount(uint32 spellId) const
{
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
    if (!spellInfo)
        return false;

    return std::any_of(spellInfo->Effects.begin(), spellInfo->Effects.end(), [](SpellEffectInfo const& effect)
    {
        return effect.ApplyAuraName == SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED;
    });
}

// 旧 `GetMountName(uint32)`(MountVendor.cpp:198-204)。`SpellName` 是
// `std::array<char const*, 16>`(SpellInfo.h:407), 客户端语系索引 4 = 简体中文。
std::string MountVendor::GetMountName(uint32 spellId) const
{
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
    return spellInfo ? spellInfo->SpellName[4] : std::string();
}

// --------------------------------------------------------------------------------------------------
// 旧 `GetMountDescription(uint32)`(MountVendor.cpp:206-271) 的逐字等价实现。
//
// 三处逐字保留的细节:
//   ① 速度是**两次**循环、后者覆盖前者(先取陆地速度, 再取飞行速度) ⇒ 合并成一个循环并用
//      `=` 赋值即可(同一效果不可能同时属于两个 AuraType, 故等价);
//   ② `BasePoints + 1` 后直接拼百分号(旧 `"移动速度提高|cFFFF1717" << speed << "|r%%."`);
//   ③ 禁用区域**只在 `MountAllowedMap` 命中时**拼接, 未命中直接返回短描述。
//
// ⚠️ `BanMap` 是 `int[10]`(DataLoader.h:34), 旧代码用 `BAN_MAP_MAX` 上限遍历且**不过滤 -1**
//    —— 靠 `sMapStore.LookupEntry` 对越界 id 返回 nullptr 自然跳过(DBCStore.h:69 对
//    `id >= _indexTableSize` 返回 nullptr, 而 -1 转 uint32 后是极大值 ⇒ 必然 nullptr)。
//    这里保留同样的写法, 不额外加判断, 以免改变边界行为。
// --------------------------------------------------------------------------------------------------
std::string MountVendor::GetMountDescription(uint32 spellId) const
{
    // ★ 热重载: 走 base 的访问器取"当前表"引用
    //   (旧的 `extern MountAllowedMap` 已改为 `DataLoader` 内的"原子换指针 + 墓地"双缓冲)。
    auto const& MountAllowedMap = DataLoader::GetMountAllowedMap();
    SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
    if (!spellInfo)
        return std::string();

    uint32 speed = 0;

    for (SpellEffectInfo const& effect : spellInfo->Effects)
    {
        if (effect.ApplyAuraName == SPELL_AURA_MOD_INCREASE_MOUNTED_SPEED ||
            effect.ApplyAuraName == SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED)
            speed = effect.BasePoints + 1;
    }

    std::ostringstream oss;
    oss << "[|cFFFF1717" << spellInfo->SpellName[4] << "|r]";

    if (IsFlyingMount(spellId))
        oss << " 飞行坐骑，";
    else
        oss << " 陆地坐骑，";

    oss << "移动速度提高|cFFFF1717" << speed << "|r%。";

    auto iter = MountAllowedMap.find(spellInfo->Id);
    if (iter == MountAllowedMap.end())
        return oss.str();

    bool ban = false;

    for (uint32 i = 0; i < BAN_MAP_MAX; i++)
    {
        if (MapEntry const* mapEntry = sMapStore.LookupEntry(iter->second.BanMap[i]))
        {
            ban = true;
            oss << "[|cFFFF1717" << mapEntry->name[4] << "|r]";
        }
    }

    if (!iter->second.indoor)
    {
        ban = true;
        oss << "[" << "|cFFFF1717室内|r" << "]";
    }

    if (!iter->second.instance)
    {
        ban = true;
        oss << "[" << "|cFFFF1717副本|r" << "]";
    }

    if (!iter->second.battleground)
    {
        ban = true;
        oss << "[" << "|cFFFF1717战场|r" << "]";
    }

    if (ban)
        oss << "无法使用这种坐骑。";

    return oss.str();
}

// --------------------------------------------------------------------------------------------------
// 旧 `AddMountList(Player*, bool flymount)`(MountVendor.cpp:121-157) 的逐字等价实现。
//
// 逐字保留的三处:
//   ① 先跳过"法术不存在"与"玩家已学会"的项;
//   ② 计数 `flycount++` / `noflycount++` 在**判断之前** ⇒ 上限是"第 32 个不被加入",
//      即**最多 31 项**(`if (flycount < 32)`)—— 这是真实的行为边界, 不要改成 `<= 32`;
//   ③ 陆地/飞行是**二选一**遍历(命中一类就 continue 掉另一类), 不是两次遍历。
//
// 锁: 本函数跑在**世界会话线程**(gossip 由 `WorldSession::Update` 处理)。
//    ⚠️ 临界区**只**从 `m_mounts` 拷出可显示的 `(spellId, 名字)` 列表;
//       真正的核心调用 `AddGossipItemFor`(会写 `PlayerTalkClass`)放在**锁外** ——
//       与 MIGRATION_PROGRESS.md §5.5 的"临界区只做读改写 + 拷出决策"一致,
//       也避免在持锁期间回调进核心。
// --------------------------------------------------------------------------------------------------
void MountVendor::AddMountMenuItems(Player* player, bool flying) const
{
    std::vector<std::pair<uint32, std::string>> visible;

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        uint32 flyCount = 0;
        uint32 noFlyCount = 0;

        for (MountVendorTemplate const& mount : m_mounts)
        {
            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(mount.spellId);
            if (!spellInfo)
                continue;

            if (player->HasSpell(spellInfo->Id))
                continue;

            if (flying)
            {
                if (!IsFlyingMount(mount.spellId))
                    continue;

                flyCount++;

                if (flyCount < 32)
                    visible.emplace_back(mount.spellId, spellInfo->SpellName[4]);
            }
            else
            {
                if (IsFlyingMount(mount.spellId))
                    continue;

                noFlyCount++;

                if (noFlyCount < 32)
                    visible.emplace_back(mount.spellId, spellInfo->SpellName[4]);
            }
        }
    }

    for (auto const& entry : visible)
        AddGossipItemFor(player, GOSSIP_ICON_VENDOR, entry.second, MOUNT_SENDER_DETAIL, entry.first);
}

// 旧 `case GOSSIP_SENDER_MAIN + 1` / `case GOSSIP_SENDER_MAIN + 2`(MountVendor.cpp:58-65):
// 清空菜单 -> AddMountList -> 发包。这里只做前两步, 发包交给脚本层(与旧代码的语句切分一致)。
void MountVendor::ShowMountList(Player* player, bool flying) const
{
    ClearGossipMenuFor(player);
    AddMountMenuItems(player, flying);
}

// 旧 `case GOSSIP_SENDER_MAIN` / `case GOSSIP_SENDER_MAIN + 3` 里的三项菜单
// (MountVendor.cpp:52-55 / :68-71)。sender 用 MountVendorSender 的具名常量。
//
// ⚠️ "查看"项的 sender 是 `MOUNT_SENDER_VIEW`(= GOSSIP_SENDER_MAIN + 3) —— 这是旧核心
//    刻意的两层设计: 点列表项(sender = GOSSIP_SENDER_MAIN)只发详情菜单,
//    点详情里的"查看"(sender = +3)才试乘。
void MountVendor::AddDetailMenuItems(Player* player, uint32 spellId) const
{
    AddGossipItemFor(player, GOSSIP_ICON_TAXI, "查看", MOUNT_SENDER_VIEW, spellId);

    if (IsOnSale(spellId))
        AddGossipItemFor(player, GOSSIP_ICON_TRAINER, "购买", MOUNT_SENDER_BUY, spellId);

    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "返回", MOUNT_SENDER_RETURN, spellId);
}

void MountVendor::ShowMountDetails(Player* player, Creature* creature, uint32 spellId) const
{
    ClearGossipMenuFor(player);
    AddDetailMenuItems(player, spellId);
    SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());
}

// --------------------------------------------------------------------------------------------------
// 旧 `case GOSSIP_SENDER_MAIN + 3` 的**后半段**(MountVendor.cpp:73-88) 的逐字等价实现:
//
//      if (player->HasAura(action)) break;
//      if (player->IsMounted()) { player->Dismount(); player->RemoveAurasByType(SPELL_AURA_MOUNTED); }
//      SendNotification("该坐骑效果将在5S后去除");
//      player->AddAura(action, player);
//      player->mountSpellId = action; isTryMount = true; mountTimer = 0;
//      ChatHandler(...).PSendSysMessage(GetMountDescription(action));
//
// ⚠️ 三处逐字保留:
//   ① `HasAura(action)` 命中就**不试乘**(直接返回; 详情菜单已由 ShowMountDetails 发出);
//   ② 先 `AddAura` 再写状态(旧代码就是这个顺序);
//   ③ 提示文案里的秒数来自 `MountTryTime`(= 5), 且用大写 `S`。
//
// 锁: 本函数跑在**世界会话线程**, 而心跳 `UpdateTrial` 在**地图线程** ⇒ 状态表必须加锁。
//    核心调用(AddAura / Dismount / RemoveAurasByType 会触发光环脚本回调)一律放**锁外**,
//    锁内只做状态表写入。
// --------------------------------------------------------------------------------------------------
void MountVendor::StartTrial(Player* player, uint32 spellId)
{
    if (player->HasAura(spellId))
        return;

    if (player->IsMounted())
    {
        player->Dismount();
        player->RemoveAurasByType(SPELL_AURA_MOUNTED);
    }

    std::ostringstream oss;
    oss << "该坐骑效果将在" << MOUNT_TRIAL_SECONDS << "S后去除";
    ChatHandler(player->GetSession()).SendNotification(oss.str());

    player->AddAura(spellId, player);

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        MountTrialState& state = m_trials[player->GetGUID()];
        state.spellId = spellId;
        state.elapsedMs = 0;
        state.active = true;
    }

    ChatHandler(player->GetSession()).PSendSysMessage(GetMountDescription(spellId));
}

// --------------------------------------------------------------------------------------------------
// 旧 `case GOSSIP_SENDER_MAIN + 4`(MountVendor.cpp:91-98) 的等价实现:
//
//      player->mountReqId = GetReqId(action);
//      player->mountSpellId = action;
//      std::string notice = sReq->Notice(player, player->mountReqId, "购买\n", GetMountName(action));
//      sCF->SendAcceptOrCancel(player, 997, notice);
//
// ⚠️ `SendAcceptOrCancel(player, 997, ...)` 是旧核心的**假面板 + menuId 分派**:
//    回执由 `CommonFunc::DoAciotnAfterAccept` 的 `case 997` 接住。新核心该分派点不存在 ——
//    `HandleGossipSelectOptionOpcode` 在脚本分派之前有三道硬校验(菜单项必须存在 /
//    senderGUID 必须相符 / guid 为自身时 menuId 必须与 PlayerTalkClass 记录一致), 而假面板是
//    **裸封包、从不写 PlayerTalkClass** ⇒ menuId=997 的回执永远不会触发。
//    ⇒ 改为在 NPC 的**真实 gossip 菜单**上做两步确认(与幻化 999 同款, 见 mod-zh-items 的
//      TransmogrificationItem.cpp): 先存待确认状态, 再重建带 popupText 的确认菜单。
//    ⚠️ 需求提示原样走 `sReq->Notice`; 旧核心把它当 popupText 传给假面板(纯展示),
//       这里改走聊天框(保证可见), 并把简短确认语放进 popupText。
// --------------------------------------------------------------------------------------------------
void MountVendor::PreparePurchase(Player* player, Creature* creature, uint32 spellId)
{
    uint32 const reqId = GetRequirementId(spellId);

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        MountPurchaseState& state = m_pendingPurchases[player->GetGUID()];
        state.reqId = reqId;
        state.spellId = spellId;
    }

    std::string notice = sReq->Notice(player, reqId, "购买\n", GetMountName(spellId));

    ClearGossipMenuFor(player);
    AddGossipItemFor(player, GOSSIP_ICON_MONEY_BAG, "确认购买", MOUNT_SENDER_CONFIRM, GOSSIP_ACTION_INFO_DEF,
        "确认购买该坐骑？", 0, false);
    AddGossipItemFor(player, GOSSIP_ICON_CHAT, "取消", MOUNT_SENDER_CANCEL, GOSSIP_ACTION_INFO_DEF);
    SendGossipMenuFor(player, creature->GetEntry(), creature->GetGUID());

    if (!notice.empty())
        ChatHandler(player->GetSession()).SendNotification(notice);
}

// --------------------------------------------------------------------------------------------------
// 旧 `CommonFunc::DoAciotnAfterAccept` 的 `case 997` 逐字等价实现(CommonFunc.cpp:188-198):
//
//      if (sReq->Check(player, player->mountReqId))
//      {
//          sReq->Des(player, player->mountReqId);
//          player->learnSpell(player->mountSpellId);
//          player->mountSpellId = 0;
//          player->mountReqId = 0;
//      }
//
// ⚠️ 校验**失败时不扣费也不学技能**, 但状态照样丢弃(旧核心靠 `OnGossipSelect` 开头那行
//    `mountReqId = 0` 清零)⇒ 这里无论成功失败都已 erase。
// ⚠️ 锁: 核心调用(sReq->Check / Des / learnSpell)一律放**锁外**, 锁内只做"取出 + 删除"。
// --------------------------------------------------------------------------------------------------
bool MountVendor::CompletePurchase(Player* player)
{
    MountPurchaseState pending;

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        auto itr = m_pendingPurchases.find(player->GetGUID());
        if (itr == m_pendingPurchases.end())
            return false;

        pending = itr->second;
        m_pendingPurchases.erase(itr);
    }

    if (sReq->Check(player, pending.reqId))
    {
        sReq->Des(player, pending.reqId);
        player->learnSpell(pending.spellId);
    }

    return true;
}

// 对应旧核心 `OnGossipSelect` 开头那行 `player->mountReqId = 0;`
// (逐字保留"每次选菜单都清空待购买状态, 只有'购买'那一次会重新写入"的语义)。
void MountVendor::CancelPurchase(ObjectGuid guid)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_pendingPurchases.erase(guid);
}

// --------------------------------------------------------------------------------------------------
// 旧 `Player::Update` 里的试乘心跳(Player.cpp:2265-2274) 的逐字等价实现:
//
//      if (isTryMount)
//      {
//          mountTimer += p_time;
//          if (mountTimer > MountTryTime * IN_MILLISECONDS)   // ★ 严格大于
//          {
//              isTryMount = false;
//              mountTimer = 0;
//              RemoveAura(mountSpellId);
//          }
//      }
//
// ⚠️ 判据是 **`>`** 而不是 `>=` ⇒ 5 秒是"第 5 秒之后", 逐字保留。
// ⚠️ 锁: 本函数跑在**地图线程**(`Map::Update` -> `Player::Update`), 与 gossip 处理
//    (世界会话线程)并发 ⇒ 必须加锁; 且 `RemoveAura`(会触发光环脚本回调)放**锁外**,
//    锁内只做"累积 + 判定 + 摘状态", 把要摘的光环 id 拷出来。
// --------------------------------------------------------------------------------------------------
void MountVendor::UpdateTrial(Player* player, uint32 diff)
{
    uint32 expiredSpellId = 0;

    {
        std::lock_guard<std::mutex> guard(m_mutex);

        auto itr = m_trials.find(player->GetGUID());
        if (itr == m_trials.end() || !itr->second.active)
            return;

        itr->second.elapsedMs += diff;

        if (itr->second.elapsedMs > MOUNT_TRIAL_SECONDS * IN_MILLISECONDS)
        {
            expiredSpellId = itr->second.spellId;

            itr->second.active = false;
            itr->second.elapsedMs = 0;
        }
    }

    if (expiredSpellId)
        player->RemoveAura(expiredSpellId);
}

// --------------------------------------------------------------------------------------------------
// 登出清理(旧核心不需要: 那些字段是 Player 的成员, 随对象销毁)。
//
// ⚠️ 本序位**必须**清理 —— 迁移后状态在本模块的 `unordered_map<ObjectGuid, ...>` 里,
//    不清理就是"悬空键 + 内存泄漏"(见 MIGRATION_PROGRESS.md §5.5 的"手动实现 GC")。
// --------------------------------------------------------------------------------------------------
void MountVendor::ClearPlayer(ObjectGuid guid)
{
    std::lock_guard<std::mutex> guard(m_mutex);

    m_trials.erase(guid);
    m_pendingPurchases.erase(guid);
}
