#ifndef MODZH_FRAMEWORK_MAINFUNC_H__
#define MODZH_FRAMEWORK_MAINFUNC_H__

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"
#include "SharedDefines.h"

class Object;
class Player;

// 菜单载体类型 (`__主功能配置` 表 `类型` 列)
enum MFAgentTypes
{
    MF_TYPE_NONE,
    MF_TYPE_ITEM,        // Item
    MF_TYPE_GAMEOBJECT,  // GameObject
    MF_TYPE_CREATURE,    // NPC
};

// 功能选择 (MFTypes 枚举, 对应 `__主功能配置` 表 `功能选择` 列)
enum MFTypes
{
    MF_NONE,
    MF_MAIN_MENU,               // 主菜单
    MF_BACK_MENU,               // 返回上级菜单
    MF_MOD_CHAR_NAME,           // 角色改名
    MF_MOD_CHAR_RACE,           // 角色改种族
    MF_MOD_CHAR_FACTION,        // 角色改阵营
    MF_MOD_CHAR_CUSTOMIZE,      // 角色改外观
    MF_RESET_TALENTS,           // 重置天赋
    MF_UPGRADE_WEAPON_SKILLS,   // 武器技能全满
    MF_QUERY_TOKEN,             // 积分查询
    MF_COMBATE_STOP,           // 脱战
    MF_ABTAIN_TIME_REWARD,      // 泡点(在线时长奖励)
    MF_BUY_LOTTERY,             // 彩票
    MF_SHOW_ACTIVE_EVENTS,      // 活动列表
    MF_UPGRADE_HR,             // 军衔菜单
    MF_RECRUIT,                // 招募
    MF_QUEST_TELE,            // 任务传送
    MF_UPGRADE_VIP,           // VIP 菜单
    MF_REINCARNATION,          // 转生
    MF_RESET_INSTANCE,        // 重置特定副本
    MF_CUSTOM_SKILL,           // 自定义商业技能
    MF_RANK,                   // 自定义等级
    MF_FACTION,                // 自定义阵营
    MF_RESET_DAILY_QUEST,      // 重置日常任务
    MF_LUCKDRAW,             // 幸运抽奖
    MF_TALISMAN,               // 法宝
    MF_RECOVERY,              // 物品回收
    MF_STATPOINTS,            // 斗气
    MF_RANDOM_QUEST,           // 随机任务
    MF_RESET_INSTANCE_ALL,    // 重置所有副本
    MF_HOME_BIND,            // 绑定炉石点
    MF_HOME_TELE,             // 传送炉石点
    MF_REPAIR,                // 修理
    MF_BANK,                  // 银行
    MF_MAIL,                  // 邮箱
    MF_ALT_CLASS,            // 转职
    MF_CDK,                  // 兑换码
};

// 单条菜单配置 (对应 `__主功能配置` 一行)
struct MainFuncTemplate
{
    MFAgentTypes AgentType;
    uint32       Entry;
    uint32       CurMenu;
    uint32       PreMenu;
    TeamId       team;         // TEAM_ALLIANCE / TEAM_HORDE / TEAM_NEUTRAL
    MFTypes      FuncType;
    std::string  Command;      // GM 命令组
    uint32       ReqId;
    uint32       RewId;
    uint8        SmallIcon;
    std::string  BigIcon;
    std::string  Text;
    uint32       PosA;        // 联盟传送坐标 ID
    uint32       PosH;        // 部落传送坐标 ID
    std::string  PopText;     // 弹窗文本
};

extern std::vector<MainFuncTemplate> MainFuncVec;

// 功能处理器: 各领域模块(会员/军衔/法宝/抽奖…)注册自己的菜单动作
using MFHandler = std::function<void(Player* pl, Object* obj, uint32 sender, uint32 action)>;
// 特殊发送器处理器: 模块自建子菜单(如 HR 升级)通过 sender 注册
using MFSenderHandler = std::function<void(Player* pl, Object* obj, uint32 sender, uint32 action)>;

// 输入框(code)处理器: 带 box 的 gossip 条目(`AddGossipItemFor(..., box, money, coded = true)`)
// 提交的文本通过此签名分发。旧核心是三个载体各写一遍 `if (sRecruit->RecruitFriend(player,
// sender, code)) return;` 式的直调, 新架构改为按 sender 注册。
// 顺序位 37(招募)引入; 兑换码(MF_CDK)/ 彩票等同类子功能可直接复用。
using MFCodeHandler = std::function<void(Player* pl, Object* obj, uint32 sender, uint32 action, char const* code)>;

class MainFunc
{
public:
    static MainFunc* instance()
    {
        static MainFunc instance;
        return &instance;
    }

    enum
    {
        SENDER_MAIN_MENU = 1,   // 与旧核心一致的 gossip 发送器基数
        SENDER_MAIN_ENTRY = 0,  // 主菜单 0 号
    };

    // ---- 注册表 (跨模块) ----
    void RegisterHandler(MFTypes type, MFHandler handler, std::string name = "");
    void RegisterSender(uint32 sender, MFSenderHandler handler, std::string name = "");
    // 注册输入框(code)处理器。未注册的 sender 走"仅清除对话"兜底(保持原有行为)。
    void RegisterCodeSender(uint32 sender, MFCodeHandler handler, std::string name = "");

    // ---- 数据加载 ----
    void Load();

    // ---- 菜单构建 / 动作分发 ----
    void AddGossip(Player* pl, Object* obj, uint32 preMenu);
    void DoAction(Player* pl, Object* obj, uint32 sender, uint32 action);
    // 输入框分支的分发入口(与 DoAction 平级, 走独立的 code 注册表)。
    void DoActionCode(Player* pl, Object* obj, uint32 sender, uint32 action, char const* code);
    void ClearMenu(Player* pl);
    void CloseMenu(Player* pl);
    bool GetExtraData(Object* obj, uint32 curMenu, uint32 preMenu, MainFuncTemplate& data) const;
    bool Pop(uint32 reqId) const;
    // 该载体(Item/NPC/GO)是否配置了任意菜单(用于 All* 挂载脚本判断是否接管)
    bool HasGossipData(Object* obj) const;

    // 供 菜单/选购物品 goshop 使用统配图标
    std::string OneIconText(std::string bigIcon, std::string text) const;

    static uint32 HL(uint32 h, uint32 l) { return ((h << 16) | (l & 0xFFFF)); }
    static uint32 H(uint32 hl) { return (hl >> 16); }
    static uint32 L(uint32 hl) { return (hl & 0xFFFF); }

private:
    MainFunc() = default;
    ~MainFunc() = default;
    MainFunc(MainFunc const&) = delete;
    MainFunc& operator=(MainFunc const&) = delete;

    // ---- 内置功能(无需模块注册即可生效) ----
    void HandleCharModify(Player* pl, MFTypes funcType, uint32 sender, uint32 action);
    void HandleHomeBind(Player* pl);
    void HandleCombatStop(Player* pl);

    struct HandlerEntry
    {
        MFHandler handler;
        std::string name;
    };

    struct SenderEntry
    {
        MFSenderHandler handler;
        std::string name;
    };

    struct CodeEntry
    {
        MFCodeHandler handler;
        std::string name;
    };

    std::unordered_map<MFTypes, HandlerEntry>        m_handlers;
    std::unordered_map<uint32, SenderEntry>          m_senders;
    std::unordered_map<uint32, CodeEntry>            m_codeSenders;

    // 脱战功能冷却 (ObjectGuid -> 冷却结束时间戳)
    std::unordered_map<ObjectGuid, uint32>           m_stopCombatCooldown;
};

#define sMF MainFunc::instance()

#endif