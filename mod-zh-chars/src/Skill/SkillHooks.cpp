#include "Skill.h"

#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 32 Skill —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                            | 级别
//   --------------------------------------------------|---------------------------------------|------
//   DataLoader.cpp:248   sCustomSkill->Load()          | WorldScript::OnLoadCustomDatabaseTable | (A)
//   Skill.cpp:259        custom_skill_char::OnLogin    | PlayerScript::OnPlayerLogin            | (A)
//   MainFunc.cpp:531     case MF_CUSTOM_SKILL          | sMF->RegisterHandler(MF_CUSTOM_SKILL)  | (A)
//   MainFunc.cpp:345     case SENDER_CUSTOM_SKILL      | sMF->RegisterSender(7777)              | (A)
//
// 四处 (A) 级: 新 MainFunc::DoAction 先查 sender 注册表、再按 FuncType 兜底分发, 与旧核心
// 两个 switch 的先后顺序一致。
//
// ★ 注意本序位与序位 31 SignIn 的区别: SignIn 是"整体停用"(AddSC 空函数、不注册任何脚本),
//   而本序位是"半停用"—— AddSC_CUSTOM_SKILL() 在旧核心里**确实注册了** custom_skill_char
//   (旧 Skill.cpp:265-268), MainFunc 的两个 case 也是活的, 只有 Load() 的查询体被注释。
//   ⇒ 本文件照旧核心如实注册脚本与分发点, 不"顺手停用"。
//
// 无 [已知差异]: 停用态下 CustomSkillVec/CustomSkillCategoryVec 恒空 ⇒
//   - AddGossip 只发一个空菜单(DEFAULT_GOSSIP_MESSAGE), 与旧核心一致;
//   - CharLoadSkill 的那条 SELECT 结果被全部丢弃, 与旧核心一致;
//   - Action 的 250 / 252 分支都是空循环 + 空菜单, 251 分支因菜单恒空而不可达。
// ==================================================================================================

class ZhCharsSkill_WorldScript : public WorldScript
{
public:
    ZhCharsSkill_WorldScript() : WorldScript("ZhCharsSkill_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        // ⚠️ 停用态: 该调用在旧核心是活的(旧 DataLoader.cpp:248), 但 Load() 内部不加载任何配置。
        //    保留调用链是为了将来运维解除 Load() 的注释后**无需再改钩子**。
        sCustomSkill->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    // ⚠️ 本分支今天**是空操作**(`CustomSkill::Load()` 是停用态, 只 clear 两个恒空的 vector);
    //    仍然补上, 是为了兑现上面那句"解除注释后**无需再改钩子**"—— 一旦运维启用 Load() 的查询体,
    //    `.reload config` 会立即生效。风险为零(`Load()` 自己加 `_mutex`, 且无数据源)。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sCustomSkill->Load();
    }
};

class ZhCharsSkill_PlayerScript : public PlayerScript
{
public:
    ZhCharsSkill_PlayerScript() : PlayerScript("ZhCharsSkill_PlayerScript", {
        PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT
    }) { }

    void OnPlayerLogin(Player* player) override
    {
        sCustomSkill->CharLoadSkill(player);
    }

    // 旧核心把已学技能挂在 Player 字段(player->PCustomSkillVec)上, 随对象销毁;
    // 新核心是模块自管容器, 必须显式清理, 否则长期运行会泄漏按 GUID 的条目。
    void OnPlayerLogout(Player* player) override
    {
        sCustomSkill->OnLogout(player);
    }
};

void AddSC_zh_chars_skill()
{
    new ZhCharsSkill_WorldScript();
    new ZhCharsSkill_PlayerScript();

    // 旧 MainFunc 里硬编码的两个 case, 改为向 framework 的 MainFunc 注册表注册
    // (注册点只执行一次, 与 Reincarnation / AntiFarm 的写法一致)。
    sCustomSkill->RegisterToMainFunc();
}
