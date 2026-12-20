#ifndef MODZH_ECONOMY_BLACKMARKET_H__
#define MODZH_ECONOMY_BLACKMARKET_H__

// ==================================================================================================
// 黑市 (BlackMarket) —— B6 经济域, 序位 57
//
// 旧核心: xiaohuaiazcore/src/server/scripts/Custom/UI/BlackMarket/{BlackMarket.h,BlackMarket.cpp}
//         + 三个外部入口(见 BlackMarketHooks.cpp 文件头的侵入面表)
//
// 启用性考古结论(2026-09-20, 与序位 55/56 的"未启用"相反 —— 本序位是**真活功能**):
//   ✅ `Load()` 活着且**被** `DataLoader.cpp` 之外的入口调用(GM 命令 / opcode / 登录握手);
//   ✅ 三个入口全部可达, 且**没有**像 55 那样"遍历空容器"的空转;
//   ✅ 与本批次相邻的 56 Market(三层断链) / 58 Armory / 59 LeaderReward(注册断链) 不同,
//      57 **不需要**脚本类注册 —— 它的入口是"GM 命令 + GCAddon 上行协议 + GCAddon 数据段",
//      全部走注册表/命令表, 不依赖任何 `CreatureScript` / `PlayerScript`。
//      ⇒ 这正是它活下来的原因: 56/58/59 恰恰死在"注册行被注释"上。
//
// --------------------------------------------------------------------------------------------------
// 线程模型(决定**不需要**锁)
// --------------------------------------------------------------------------------------------------
//   四条执行路径**全部在世界线程**:
//     ① `Load()`  —— `WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE` / `OnAfterConfigLoad`(世界线程)
//     ② `Update()` —— GCAddon 上行协议 `GC_C_BUY_BLACKMARKET`, 由聊天包驱动(世界线程)
//     ③ `SendData()` —— GCAddon 数据段, 由 `GC_C_RELOAD`(同上, 世界线程)触发
//     ④ `Start()/Stop()` —— GM 命令(世界线程)
//   ⇒ 与序位 49/50 同款, **不引入** `std::mutex`(对比 51 LuckDraw / 54 MountVendor: 它们有
//     `OnPlayerUpdate` 在**地图线程**跑的心跳, 才必须加锁)。
//   旧核心的 `BlackMarketVec` 也是无锁的文件级全局 `std::vector` ⇒ 逐字等价。
//
// --------------------------------------------------------------------------------------------------
// [已知差异] (共 3 条, 均不构成实质行为差异)
// --------------------------------------------------------------------------------------------------
//   (a) `SendData()` 里旧核心有一句 `SendPacket(&pProto->queryData)` —— `ItemTemplate::queryData`
//       在旧核心**从未被填充**(与序位 51 LuckDraw 同一处死代码, 判据见 features.txt 序位 51
//       的"可复用判据 2"), 新核心也没有该成员 ⇒ 空操作, **不迁移**。
//   (b) 旧核心 `Update()` 的"购买"分支**没有** `AddItem` 返回值检查(背包满时物品静默丢失);
//       本序位**逐字保留**该行为 —— 补检查属于"改玩法", 不在迁移范围内。
//   (c) `Start()` 会 `Load()` ⇒ 重新把全部条目的 `enable` 置回 true。GM 反复 `._blackmarket on`
//       会让已售出的条目"复活"(旧核心同样如此)⇒ **逐字保留**, 不擅自加幂等守卫。
// ==================================================================================================

#include <vector>

#include "Define.h"

class Player;

struct BlackMarketTemplate
{
    uint32 id;        // 条目编号(客户端 `GC_S_BLACKMARKET` 第 1 段, 购买时按它匹配)
    uint32 itemId;    // 物品 ID
    uint32 itemCount; // 数量
    uint32 reqId;     // 购买需求模板 ID(`_模板_需求`, 由 framework 的 Req 核对并扣除)
    bool   enable;    // 是否仍可购买(售罄 / 黑市关闭后置 false; **只存内存**, 不落库)
};

class BlackMarket
{
public:
    static BlackMarket* instance()
    {
        static BlackMarket instance;
        return &instance;
    }

    // ---- 装载(世界库 `_ui_blackmarket`) ----
    void Load();

    // ---- GM 命令 `._blackmarket on|off` ----
    void Start();
    void Stop();

    // ---- 上行协议 `GC_C_BUY_BLACKMARKET <id>` ----
    void Update(Player* player, uint32 id);

    // ---- 下行协议 `GC_S_BLACKMARKET`(数据段 "BLACKMARKET") ----
    // 全量: 逐条下发全部条目(登录补发 / `GC_C_RELOAD` 全量刷新)。
    void SendData(Player* player);
    // 单条: 某条目状态变化时向全体补发(购买成功后用)。
    void SendData(Player* player, uint32 id, uint32 itemId, uint32 itemCount, uint32 reqId, bool enable);

private:
    BlackMarket() = default;
    ~BlackMarket() = default;
    BlackMarket(BlackMarket const&) = delete;
    BlackMarket& operator=(BlackMarket const&) = delete;

    // 向**全部在线玩家**补发完整列表(旧核心 `Start/Stop/Update` 里各写一遍的
    // `SessionMap` 遍历循环, 这里收敛成一个私有函数 —— 三处语义完全一致)。
    void SendDataToAll();

    std::vector<BlackMarketTemplate> m_entries;
};

#define sBlackMarket BlackMarket::instance()

#endif // MODZH_ECONOMY_BLACKMARKET_H__
