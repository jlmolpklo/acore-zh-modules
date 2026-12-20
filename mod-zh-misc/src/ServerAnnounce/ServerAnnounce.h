#ifndef MODZH_MISC_SERVERANNOUNCE_H__
#define MODZH_MISC_SERVERANNOUNCE_H__

// 序位 67 ServerAnnounce(全服提示) —— 业务层。
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/ServerAnnounce/`(ServerAnnounce.h 24 行 /
//         ServerAnnounce.cpp 152 行, .cpp 是 **GBK** 编码)。
// 迁移落点对照、等价性核对、缺陷清单、"不迁移项"的逐条留证: 见 ServerAnnounce.cpp 文件头。

#include "Define.h"

#include <mutex>
#include <string>
#include <vector>

class Player;

// 「动作类型」列(`__全服提示.动作类型`, 旧核心结构体字段名 `flag`) —— 决定"什么事件会触发这一行"。
//
// ⚠️ 旧核心有四个取值, 本模块**只迁移前三个**。`3 生物刷新` 在新核心没有等价触发点
//    ⇒ 定案不迁移(逐条理由见 ServerAnnounce.cpp 文件头 (5))。枚举里仍保留该取值, 是为了让
//    "线上表里那个 3 是什么" 有据可查 —— 代码任何地方都**不会**把它当成可触发值。
enum ServerAnnounceFlag : uint8
{
    SERVER_ANNOUNCE_OPEN_GAMEOBJECT = 0,    // 玩家打开某个 gameobject 的拾取界面
    SERVER_ANNOUNCE_OPEN_ITEM       = 1,    // 玩家打开某个物品(容器 / 可拾取物)
    SERVER_ANNOUNCE_OBTAIN_ITEM     = 2,    // 玩家获得某个物品
    SERVER_ANNOUNCE_CREATURE_SPAWN  = 3,    // 生物刷新 —— 旧核心专有, 本模块不迁移(见上注)
};

// 「提示位置」列(`__全服提示.提示位置`, 旧核心结构体字段名 `announceType`)。
//
// ⚠️ 这一列在旧核心的**两条链路里是两套不同的语义**(生物刷新型另有 `0 = 全服聊天框` /
//    `1 = 屏幕上方` / `3 = 两者都发`)。生物刷新型不迁移 ⇒ 本模块只需前两个取值。
//    值一概未改(旧核心就是这么编码的), 不做归一。
enum ServerAnnouncePosition : uint8
{
    SERVER_ANNOUNCE_BOTTOM_LEFT = 0,    // 左下角系统消息(SMSG_SERVER_MESSAGE, 全服广播)
    SERVER_ANNOUNCE_SCREEN_MID  = 1,    // 屏幕中间(CHAT_MSG_RAID_BOSS_EMOTE, 全服广播)
};

// `__全服提示` 的一行配置。
struct ServerAnnounceEntry
{
    uint32      entry{0};       // 物品或物体ID
    uint8       flag{0};        // 动作类型(ServerAnnounceFlag)
    uint8       position{0};    // 提示位置(ServerAnnouncePosition)
    std::string text;           // 提示文本(可含至多 2 个 `%s` 占位符, 见 .cpp 的替换规则)
};

// 全服提示(旧核心 `ServerAnnounce` 单例)。
//
// ★ 线程模型(与 features.txt 的"并发红线"一致):
//     `Load()`    跑在**世界线程**(启动装载 / 手工 `.reload config`), 只写 `_entries`;
//     `Announce()` 跑在**玩家所在地图的更新线程**(MapUpdater 多线程并行), 只读 `_entries`。
//   ⇒ 两者分属不同线程, 用 `std::mutex` 保护; 临界区**只取快照**, 发包/查表一律在锁外
//     (与 AntiCheat / AntiFarm 的"锁内纯判定 / 锁外副作用"同款)。
class ServerAnnounce
{
public:
    static ServerAnnounce* instance()
    {
        static ServerAnnounce instance;
        return &instance;
    }

    // 装载世界库 `__全服提示`。启动与手工 `.reload config` 都会调用(旧核心两者也都调 —— 见 .cpp)。
    void Load();

    // 播报 `(entry, flag)` 命中的**全部**配置行(旧核心允许同一组合配多行 ⇒ 逐行都发)。
    // `announcer` = 触发这次播报的玩家, 其显示名替换文案里的第 1 个 `%s`。
    void Announce(Player* announcer, uint32 entry, uint8 flag);

private:
    // 取 `(entry, flag)` 命中的行的**副本**(整个循环在锁内完成, 返回后调用方可安全使用)。
    [[nodiscard]] std::vector<ServerAnnounceEntry> FindLocked(uint32 entry, uint8 flag) const;

    // 触发者显示名 —— 走 base 接缝 `sCF->GetPlayerTotalName`, 与旧核心同源(见 .cpp (3))。
    [[nodiscard]] static std::string BuildAnnouncerName(Player* player);

    // 把配置文案里的 `%s` 依次替换为「触发者显示名」「物品/物体名」。
    // ★ 替代旧核心那个"返回局部数组地址"的 `Format()` —— 见 .cpp 缺陷 (a)(b)。
    [[nodiscard]] static std::string SubstitutePlaceholders(std::string const& text,
        std::string const& announcerName, std::string const& objectName);

    // 按 `flag` 取"被操作的物品/物体"的显示文本(物品 = 带品质色的物品链接)。
    [[nodiscard]] static std::string BuildObjectName(uint32 entry, uint8 flag);

    mutable std::mutex               _mutex;     // 保护 _entries(装载线程写 / 地图线程读)
    std::vector<ServerAnnounceEntry> _entries;
};

#define sServerAnnounce ServerAnnounce::instance()

#endif // MODZH_MISC_SERVERANNOUNCE_H__
