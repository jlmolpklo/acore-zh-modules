#ifndef MODZH_MISC_LOGINANNOUNCE_H__
#define MODZH_MISC_LOGINANNOUNCE_H__

// 序位 80 登录广播(LoginAnnounce) —— 业务层。
//
// 旧核心: `xiaohuaiazcore/src/server/scripts/Custom/Other/World_chat.cpp:166-193`
//         里的 `class LoginAnnounce : PlayerScript`(**GBK 编码**)。
//         ⚠️ 该文件里**还有一个** `World_Chat` 类(世界频道, 按门派分频道)——
//           那部分**本次不做**, 仍留在 features.txt 的"序位 66 待分配池"里。
// 功能: 玩家登录时全服广播一条"谁来了"; 文案里的 `%s` 由 base 的 `GetPlayerTotalName()`
//       按 `__通用配置` ID=25(`ST_LOG_IN`)配的**名类型串**填充 ⇒ 可带职业/种族/军衔/VIP 图标称号。
// 迁移落点对照、等价性核对、缺陷清单、"不迁移项"逐条留证: 见 LoginAnnounce.cpp 文件头。

class Player;

// 登录广播(旧 `LoginAnnounce::OnLogin` 的函数体)。
//
// 静默条件(与旧核心逐字一致, 都是"什么都不发、不报错"):
//   * `__通用配置` 无 ID=25 行, 或该行开关为 0        ⇒ `sSwitch->GetOnOff(ST_LOG_IN)` 为 false;
//   * `__提示文本` 无 ID=2 行(`STR_LOGIN`)            ⇒ `GetText` 返回空串;
//   * `player` 为空。
//
// ★ 前两条静默**已于 2026-09-24 补了可观测性**: 第一次触发时会往服务器日志打一行
//   `>> ... 序位 80 登录广播不生效。`(新架构加的, 旧核心没有; 逐条理由见 .cpp 文件头 (8))。
class LoginAnnounce
{
public:
    static void Broadcast(Player* player);
};

#endif // MODZH_MISC_LOGINANNOUNCE_H__
