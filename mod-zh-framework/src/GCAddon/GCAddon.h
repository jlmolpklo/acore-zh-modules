#ifndef MODZH_FRAMEWORK_GCADDON_H__
#define MODZH_FRAMEWORK_GCADDON_H__

#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Define.h"

class Item;
class Player;
class WorldSession;

// GC 上行协议处理器: 各领域模块(法宝/斗气/幻化/魂玉/黑市…)注册自己的 opcode 处理
// 客户端以 LANG_ADDON 聊天形式上行, 格式 "opcode 参数1 参数2 ..."
// 返回 true 表示已处理并消费该条消息(不再进入聊天广播)。
using GCAddonHandler = std::function<bool(Player* player, std::string const& msg)>;

// GC 下行数据段: 各功能模块注册"向客户端补发一整段数据"的函数(如积分/幻化/黑市等),
// 在客户端请求全量刷新(GC_C_RELOAD)或登录补发时由 SendAllData 统一依次调用。
using GCDataSender = std::function<void(Player*)>;

class GCAddon
{
public:
    static GCAddon* instance()
    {
        static GCAddon instance;
        return &instance;
    }

    // ---- 注册表 (跨模块) ----
    // 各领域模块注册自己的上行 opcode 处理; opcode 例如 "GC_C_TRANSMOG"。
    void RegisterHandler(std::string opcode, GCAddonHandler handler, std::string name = "");
    // 上行入口: 解析首词为 opcode, 命中已注册处理则执行; 未命中返回 false(消息继续走正常聊天)。
    bool OnRecv(Player* player, std::string msg);

    // ---- 下行发送 (服务端 -> GC 客户端) ----
    // 以 LANG_ADDON whisper 形式回传协议数据, 格式 "opcode\t数据"
    void SendPacketTo(Player const* player, std::string opcode, std::string msg) const;

    // ---- 全量刷新 (客户端 GC_C_RELOAD -> SendAllData) ----
    // 各领域模块注册自己的数据段名与下发函数, 注册名如 "REQ"/"REW"/"TOKEN"/"TRANSMOG"。
    void RegisterDataSender(std::string const& name, GCDataSender sender);
    // 依次调用全部已注册数据段, 并附带框架内置的 Req/Rew 段
    void SendAllData(Player* player);

    // ---- 积分(Token)下发 (由积分/经济模块注册数据提供者后可用) ----
    void RegisterTokenDataSender(GCDataSender sender);
    void SendTokenData(Player* player);
    void SendTokenUpdateData(Player* player, int64 count, bool add);

    // ---- 框架内置数据段 (需求/奖励模板, 数据源在本模块 Req/Rew) ----
    void SendReqData(Player* player);
    void SendRewData(Player* player);
    // 单项需求核对 (地图/任务/技能/成就), 供客户端弹窗与底部面板使用
    void SendReqCheck(Player* player, uint32 reqId, bool pop);

    // ---- 需求/奖励的展示串 (供脚本/UI 拼装) ----
    std::string GetReqString(Player* player, uint32 reqId) const;
    std::string GetRewString(Player* player, uint32 rewId) const;

    // ---- 工具 (供各模块解析/构造协议串) ----
    std::string SplitStr(std::string msg, uint32 index) const;
    std::string GetStrByIndex(uint32 index, std::string buff) const;

    uint32 GetItemEntry(std::string itemLink) const;
    std::string GetItemLink(Item* item, WorldSession* session) const;
    std::string GetItemIcon(uint32 entry) const;

    // 框架内置: 注册 3 个内置 opcode (GC_C_RELOAD / GC_C_CHECK_REQ_POP / GC_C_CHECK_REQ_PANEL) 与默认数据段。
    // 由 AddSC_zh_framework_gcaddon() 在启动时调用一次。
    void RegisterFramework();

private:
    GCAddon() = default;
    ~GCAddon() = default;
    GCAddon(GCAddon const&) = delete;
    GCAddon& operator=(GCAddon const&) = delete;

    struct HandlerEntry
    {
        GCAddonHandler handler;
        std::string name;
    };

    std::unordered_map<std::string, HandlerEntry> m_handlers;
    std::vector<std::pair<std::string, GCDataSender>> m_dataSenders;
    GCDataSender m_tokenSender;
};

#define sGCAddon GCAddon::instance()

#endif