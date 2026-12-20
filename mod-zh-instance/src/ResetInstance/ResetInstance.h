// ==================================================================================================
// mod-zh-instance / B5 · 序位 42 ResetInstance(副本重置)—— 头文件
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/ResetInstance/{ResetInstance.h,.cpp}(190 行)
//
// ★ 旧核心侵入面(逐条 -> 新落点, 详见 features.txt 序位 42 与 ResetInstanceHooks.cpp 头注释):
//   1) ResetInstance.cpp:24   `WorldDatabase.PQuery(CONFIG_ZHCN_DB ? 中文 : 英文)` -> Load()
//      (挂 OnLoadCustomDatabaseTable)。**只按中文表名 `_副本_重置需求` 读**。
//   2) ResetInstance.cpp:94   `sInstanceSaveMgr->PlayerGetBoundInstances(player->GetGUIDLow(), ...)`
//      -> 同函数的新签名 `(ObjectGuid, Difficulty)`(旧核心传的是 uint32 low GUID)。
//   3) ResetInstance.cpp:106  `player->ADD_GOSSIP_ITEM_EXTENDED(...)` -> `AddGossipItemFor(...)`
//      (7 参版本与旧的 (icon, text, sender, action, boxText, moneyCost, coded) 逐位对应)。
//   4) ResetInstance.cpp:113/115 `player->SEND_GOSSIP_MENU(...)` -> `SendGossipMenuFor(...)`。
//   5) ResetInstance.cpp:131  `player->GetSession()->SendNotification("请先离开副本！")`
//      -> `ChatHandler(player->GetSession()).SendNotification("{}", "请先离开副本！")`
//      (新核心把 SendNotification 挪到了 ChatHandler 上; 旧 WorldSession::SendNotification 已被上游删除)。
//   6) ResetInstance.cpp:157  `PlayerUnbindInstance(guidLow, mapid, diff, true, player)`
//      -> 新签名收 `(ObjectGuid, uint32, Difficulty, bool, Player*)`, 且难度传**循环下标 i**(见 .cpp 注释)。
//   7) ResetInstance.cpp:167  `class ResetInsNPC : public CreatureScript("ResetInsNPC")`
//      -> 同类同名(脚本名与线上 `creature_template.ScriptName` 逐字一致, 见 ResetInstanceHooks.cpp)。
//   8) MainFunc.cpp:528       `case MF_RESET_INSTANCE: sResetIns->AddGossip(pl, obj);`
//      -> sMF->RegisterHandler(MF_RESET_INSTANCE, ...)。
//   9) MainFunc.cpp:331       `case SENDER_RESET_INS: sResetIns->Action(pl, action); CloseMenu(pl);`
//      -> sMF->RegisterSender(SENDER_RESET_INS = 8888, ...)。
//  10) FunctionCollection.h:7 `#define SENDER_RESET_INS 8888` -> 本头文件的 constexpr。
//
// ★ 刻意**不**接手的一条(避免重复实现):
//      MainFunc.cpp:564 `case MF_RESET_INSTANCE_ALL:` 在 B1 迁框架时已经落地
//      (mod-zh-framework/src/MainFunc/MainFunc.cpp:503, 走 `sCustomCommand->DoCommand(pl, ".instance unbind all")`)。
//      那条路不经过本模块, 本序位不重复注册。
//
// ★ 旧核心缺陷记录(本项目已授权"只不改 src/, 行为可改"):
//      见 .cpp 里带 `★ 已修复的旧核心缺陷` 标记的两处(难度 -1 越界索引 / save 空指针解引用)。
//
// 线程安全: 配置表 `_vec` 由 Load() 在世界初始化时写入, 之后只读;
//   读写都用 `_dataMutex` 保护(house style 同 mod-zh-chars 的 Rank/HonorRank)。
//   本序位**没有**逐角色内存状态(旧核心也没有), 因此不需要 per-player 锁。
// ==================================================================================================

#ifndef MODZH_INSTANCE_RESETINSTANCE_H__
#define MODZH_INSTANCE_RESETINSTANCE_H__

#include "Define.h"

#include <mutex>
#include <string>
#include <vector>

class Object;
class Player;

struct ResetInsTemplate
{
    uint32 mapid{0};
    uint8  diff{0};
    uint32 reqId{0};
};

class ResetIns
{
public:
    static ResetIns* instance()
    {
        static ResetIns instance;
        return &instance;
    }

    // action 打包/解包: 高 8 位难度 + 低 24 位地图 ID(旧核心 ResetInstance.h 的同名三函数)
    uint8  GetDiff(uint32 action);
    uint32 GetMapId(uint32 action);
    uint32 ActionValue(uint8 diff, uint32 mapid);

    void Load();
    uint32 GetReqId(uint32 mapid, uint8 diff);
    std::string GetGossipText(uint32 mapid, uint8 diff);

    void AddGossip(Player* player, Object* obj);
    void Action(Player* player, uint32 action);

    // `diff` 用 int32 而不是 Difficulty: 旧核心的 `diff == -1`(全难度)在旧签名下**不可达**
    // (getDiff 只产出 0..3), 但旧代码把它当成合法语义写着 —— 保留这个语义表达, 见 .cpp 的修复说明。
    void ResetInstance(Player* player, int32 diff, uint32 mapId);

    void RegisterToMainFunc();

private:
    ResetIns() = default;

    std::vector<ResetInsTemplate> _vec;
    mutable std::mutex _dataMutex;
};

#define sResetIns ResetIns::instance()

// 旧 FunctionCollection.h:7 `#define SENDER_RESET_INS 8888`。
// 这是**玩家客户端回包的 gossip sender 值**, 逐字保留旧值(改值等于改协议)。
constexpr uint32 SENDER_RESET_INS = 8888;

#endif // MODZH_INSTANCE_RESETINSTANCE_H__
