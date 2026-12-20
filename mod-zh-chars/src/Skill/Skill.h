#ifndef MODZH_CHARS_SKILL_H__
#define MODZH_CHARS_SKILL_H__

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Define.h"
#include "ObjectGuid.h"

class Object;
class Player;

// ==================================================================================================
// 序位 32 Skill —— 自定义商业技能
//
// ★ 本序位在旧核心里是**半停用态**(与序位 31 SignIn 的"整体停用"不同, 注意区别):
//   a) CustomSkill::Load() 的两段查询体**整段被注释**(旧 Skill.cpp:17-28 / :31-45)
//      ⇒ CustomSkillVec / CustomSkillCategoryVec 恒为空;
//   b) 但 AddSC_CUSTOM_SKILL() **确实注册了** custom_skill_char(旧 Skill.cpp:265-268)
//      ⇒ 登录钩子是活的;
//   c) MainFunc 里的两个 case 也是活的(旧 MainFunc.cpp:531 / :345);
//   d) DataLoader 里 sCustomSkill->Load() 也是活的(旧 DataLoader.cpp:248) —— 只是空转。
//
//   ⇒ 线上实际可观测行为: 主菜单里"自定义商业技能"这一项存在, 点进去是**空菜单**
//     (AddGossip 的循环体因 vec 空而不执行, 直接 SEND_GOSSIP_MENU(DEFAULT_GOSSIP_MESSAGE));
//     玩家每次登录会多发一条 `SELECT skill FROM character_custom_skill` 查询, 结果因 vec 空
//     被全部丢弃(旧 Skill.cpp:167-169 的 push_back 只在 vec 里命中时才执行)。
//
// 旧核心的实现方式(3 处侵入):
//   1) Player.h 加了 `std::vector<uint32> PCustomSkillVec`(旧 Player.h:1375 附近);
//   2) 全局两个 vector `CustomSkillVec` / `CustomSkillCategoryVec`(旧 Skill.cpp:8-9);
//   3) MainFunc 里硬编码两个 case(见上)。
//
// 新核心(零核心改动)的替代:
//   - PCustomSkillVec        -> 本模块自管 _skills(GUID -> 已学技能ID 列表), 登出 erase;
//   - 两个全局 vector        -> 收进类内私有成员 _vec / _categories;
//   - MainFunc 的两处 case   -> framework 的注册表:
//                                sMF->RegisterHandler(MF_CUSTOM_SKILL, ...)  (旧 MainFunc.cpp:531)
//                                sMF->RegisterSender(7777, ...)              (旧 MainFunc.cpp:345)
//
// ⚠️ 本序位**不建表**(理由见 Skill.cpp 文件尾的"数据表决策"):
//   世界库 _skill / _skill_category 只在被注释的代码里出现过 ⇒ 线上大概率不存在, 凭空建表
//   等于发明数据; 角色库 character_custom_skill 是旧核心遗留的**存量表**(有活的 REPLACE INTO
//   预编译语句 + 删角色时清理) ⇒ **沿用线上真实表名**, DDL 由本模块 SQL
//   `mod_zh_chars_characters.sql` 提供(2026-09-21 由 verify_exempt 改判为建表)。
// ==================================================================================================

// 旧 Skill.h:1-9 的同名结构体(成员与旧核心一一对应)
struct CustomSkillTemplate
{
    uint32      skillId;
    std::string skillName;
    uint32      categoryId;
    uint32      reqId;
    uint32      rewId;
    std::string skillIcon;
};

// 旧 Skill.h:13-18 的同名结构体(`icategoryIcon` 这个略别扭的名字是既有拼写, 保留)
struct CustomSkillCategoryTemplate
{
    uint32      categoryId;
    std::string categoryName;
    std::string icategoryIcon;
};

class CustomSkill
{
public:
    static CustomSkill* instance()
    {
        static CustomSkill instance;
        return &instance;
    }

    // 旧 FunctionCollection.h:6 的 SENDER_CUSTOM_SKILL
    static constexpr uint32 SENDER_CUSTOM_SKILL = 7777;

    // ---- 数据加载(旧 DataLoader.cpp:248 sCustomSkill->Load()) ----
    // ⚠️ 停用态: 与旧核心一样只清空两个 vector, 不查表(旧核心的查询体是注释掉的)。
    void Load();

    // ---- 旧核心接口逐字对应 ----
    void        LearnSkill(Player* player, uint32 skillId, bool learn = true);
    std::string GetSkillName(uint32 skillId);
    uint32      GetReqId(uint32 skillId);
    uint32      GetRewId(uint32 skillId);
    uint32      GetCategoryId(uint32 skillId);
    std::string GetCategoryName(uint32 skillId);
    std::string GetSkillIcon(uint32 skillId);

    void CharLoadSkill(Player* player);  // 旧 custom_skill_char::OnLogin -> CharLoadSkill
    void OnLogout(Player* player);       // 新增: 旧核心挂在 Player 字段上, 新核心需显式清理

    void AddGossip(Player* player, Object* obj);
    void Action(Player* player, uint32 action, Object* obj);

    // ---- 注册到 framework 的 MainFunc 注册表 ----
    void RegisterToMainFunc();

private:
    CustomSkill() = default;
    ~CustomSkill() = default;
    CustomSkill(CustomSkill const&) = delete;
    CustomSkill& operator=(CustomSkill const&) = delete;

    // 旧核心的两个全局 vector(旧 Skill.cpp:8-9), 收进类内
    std::vector<CustomSkillTemplate>         _vec;
    std::vector<CustomSkillCategoryTemplate> _categories;

    // 旧 player->PCustomSkillVec。PlayerScript 的登录/登出钩子跑在世界会话线程上,
    // gossip 分发跑在玩家所在地图的更新线程上(MapUpdater 多线程并行) ⇒ 必须加锁。
    std::unordered_map<ObjectGuid, std::vector<uint32>> _skills;
    mutable std::mutex                                  _mutex;
};

#define sCustomSkill CustomSkill::instance()

#endif // MODZH_CHARS_SKILL_H__
