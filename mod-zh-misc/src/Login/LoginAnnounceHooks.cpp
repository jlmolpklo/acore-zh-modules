// ==================================================================================================
// mod-zh-misc / B8 · 序位 80 登录广播(LoginAnnounce) —— 钩子层
//
// 旧核心侵入面 → 新核心钩子的逐条对照(详细留证见 LoginAnnounce.cpp 文件头):
//
//   旧核心出处                                   新核心落点                              状态
//   ---------------------------------------------------------------------------------------------
//   PlayerScript::OnLogin                       PlayerScript::OnPlayerLogin             已迁移
//     (`World_chat.cpp:167-174`)                  (核心调用点 `CharacterHandler.cpp:1121`;
//                                                 钩子枚举 `PLAYERHOOK_ON_LOGIN`)
//   PlayerScript::OnFirstLogin                  —— **不迁移** ——                      不迁移
//     (`World_chat.cpp:176-180`)                  (旧实现构建了 `text` 却**从未发送**
//                                                 ⇒ 死代码, 零可观测行为。
//                                                 逐条证据 + 复位判据见 LoginAnnounce.cpp (4)a)
//   PlayerScript::OnLogout                      PlayerScript::OnPlayerLogout            **本次不做**
//     (`World_chat.cpp:185-192`)                  (用户明确限定"只做登录广播";
//                                                 复位判据见 LoginAnnounce.cpp (4)b)
//
// ⚠️ 本脚本类**显式列出**了 `enabledHooks`, 因此必须把用到的钩子枚举**列全** ——
//    显式列了却漏掉某个 = 那个钩子静默失效(无编译期报错、运行时行为全无)。
//    详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
//
// ⚠️ 本序位**不注册** MainFunc / GCAddon / codeSender / Req / Rew / 命令 / 事件 的任何键 ——
//    侵入面只有**一个**玩家钩子(登录), 与序位 67 ServerAnnounce(4 处)、
//    序位 69 QuickResponse(4 处)相比是最小的一类。
// ==================================================================================================

#include "LoginAnnounce.h"

#include "Player.h"
#include "ScriptMgr.h"

namespace
{
// 旧 `World_chat.cpp:166` 的 `class LoginAnnounce : PlayerScript`。
class ZhMiscLoginAnnounce_PlayerScript : public PlayerScript
{
public:
    ZhMiscLoginAnnounce_PlayerScript() : PlayerScript("ZhMiscLoginAnnounce_PlayerScript", {
        PLAYERHOOK_ON_LOGIN
    }) { }

    // 旧 `LoginAnnounce::OnLogin`。
    void OnPlayerLogin(Player* player) override
    {
        LoginAnnounce::Broadcast(player);
    }
};
} // namespace

void AddSC_zh_misc_loginannounce()
{
    new ZhMiscLoginAnnounce_PlayerScript();
}
