#ifndef ZHBASE_DataLoader_h__
#define ZHBASE_DataLoader_h__

#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"

class Player;

// ==================================================================================================
// ★ 热重载: 本模块 6 张表的同步策略分两类
// --------------------------------------------------------------------------------------------------
//   A. 只读表(5 张) —— "原子换指针 + 旧表永不释放"(同 base 的 CoreString / Switch):
//        KillerStreakMap / MountAllowedMap / BuyTransItemMap / AreaVisibilityDistMap / DirtyWordVector
//      已从 `extern` 全局改为**类内访问器**(见下方 `DataLoader::GetXxx()`): 返回**当前表**的
//      const 引用(零拷贝); 旧表进墓地永不释放 ⇒ 引用跨越 reload 依然有效。
//      ⚠️ 跨模块读者(economy/MountVendor、items/TransmogrificationItem)必须走访问器。
//   B. 可写表(1 张) —— `PlayerDropRateMap`: 运行期被 `AddLootPl()`(GM 命令 `._set acc`)修改,
//      **不是不可变表** ⇒ 用互斥量保护(读写都在锁内), 故仍以 `extern` 导出。
// ==================================================================================================

// 玩家掉率倍率 —— B 类可写表, 见上方说明。
extern std::unordered_map<uint32, float> PlayerDropRateMap;

// 连杀 (A 类只读表, 见 `DataLoader::GetKillerStreakMap()`)
struct KillerStreakTemplate
{
    uint32 rewId;
    uint32 rewFlag;
    uint32 endRewId;
    uint32 endRewFlag;
    uint32 announceFlag;
};

// 坐骑使用区域 (A 类只读表, 见 `DataLoader::GetMountAllowedMap()`)
#define BAN_MAP_MAX 10

struct MountAllowedTemplate
{
    bool indoor;
    bool instance;
    bool battleground;
    int BanMap[BAN_MAP_MAX];
};

// 数据加载（骨架：LoadAll 已拆到各功能模块自管，此处只加载本模块自管数据）
class DataLoader
{
public:
    static DataLoader* instance()
    {
        static DataLoader instance;
        return &instance;
    }

    void AddLootPl(Player* target, uint32 mod);
    void Load();

    // ★ 热重载(A 类只读表): 返回**当前表**的 const 引用(零拷贝); 旧表永不释放
    //   ⇒ 引用跨越 reload 依然有效。跨模块读者必须走这里, 不要再直接访问容器。
    static std::unordered_map<uint32, KillerStreakTemplate> const& GetKillerStreakMap();
    static std::unordered_map<uint32, MountAllowedTemplate> const& GetMountAllowedMap();
    static std::unordered_map<uint32, uint32> const& GetBuyTransItemMap();
    static std::unordered_map<uint32, float> const& GetAreaVisibilityDistMap();
    static std::vector<std::string> const& GetDirtyWordVector();

    // 聊天屏蔽词替换。
    // 旧核心在**核心文件** `src/server/game/Handlers/ChatHandler.cpp:305-306` 里直接做:
    //     for (auto itr = DirtyWordVector.begin(); itr != DirtyWordVector.end(); itr++)
    //         sString->Replace(msg, *itr, "***");
    // 新架构零核心改动 ⇒ 改由 `PlayerScript::OnPlayerBeforeSendChatMessage` 调用本函数
    // （触发点 src/server/game/Handlers/ChatHandler.cpp:364，`msg` 是非 const 引用可改写）。
    void SanitizeChatMessage(std::string& msg) const;
};

#define sDataLoader DataLoader::instance()

#endif
