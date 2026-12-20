#ifndef MODZH_CHARS_SIGNIN_H__
#define MODZH_CHARS_SIGNIN_H__

#include <ctime>
#include <mutex>
#include <string>
#include <unordered_map>

#include "Define.h"
#include "ObjectGuid.h"

class Player;

// ==================================================================================================
// 序位 31 SignIn —— 每日签到
//
// ★ 本序位在旧核心里是**整体停用**的, 本模块按"原样保留停用态"迁移(不要顺手启用):
//
//   a) 旧 SignIn::Load() 的查询体**整段被注释掉**(SignIn.cpp:17-31) ⇒ SignInMap 恒为空
//      ⇒ GetRewId() 恒返回 0;
//   b) 旧 AddSC_SignIn() 的函数体也被注释掉(SignIn.cpp:170) ⇒ SignInPlayerScript 从未注册,
//      登录钩子不生效;
//   c) SignIn::SendPacket() 末尾的下发语句同样被注释(SignIn.cpp:76);
//   d) 全库唯一的两个入口调用点(旧 FunctionCollection.cpp:222 sSignIn->OpenPanel 与
//      :231 sSignIn->AddGossip)也都在注释块里 ⇒ DoAction / OpenPanel 无任何调用点。
//
//   迁移处理(与 B2 的 GS / ItemSet "Load 保留停用态"、B3 的 FixtimeBG 同一约定):
//   - 代码整体搬入本模块并适配新 API, 但**不注册任何脚本**(AddSC_zh_chars_signin 为空函数,
//     与旧 AddSC_SignIn 的空函数体一致);
//   - Load() 保留"停用"注释, 启用方式写在函数体注释里。
//
// 旧核心的实现方式(供将来启用时参考):
//   1) Player.h:1463-1464 加了 `time_t signinTime` / `uint32 signinDays`(构造函数置 0);
//   2) characters 表加了 signin_time / signin_days 两列;
//   3) 角色库预编译语句 CHAR_UPD_SIGN_IN 写这两列(旧 CharacterDatabase.cpp:602)。
//
// 新核心替代: 字段 -> 本模块自管 _states; characters 两列 -> 模块自管角色库表 `_签到`。
// ==================================================================================================

// 旧 Player 上两个字段的等价物
struct SignInState
{
    time_t time = 0;  // 旧 Player::signinTime
    uint32 days = 0;  // 旧 Player::signinDays
};

class SignIn
{
public:
    static SignIn* instance()
    {
        static SignIn instance;
        return &instance;
    }

    // 旧 SignIn::Load() —— 停用态(查询体在旧核心被整段注释)
    void Load();

    uint32      GetRewId(uint32 day);
    void        GetInfo(Player* player, time_t& signinTime, uint32& signinDays);
    bool        CanSignIn(Player* player);
    void        DoAction(Player* player);
    uint32      GetDiffDay(time_t time1, time_t time2);
    std::string GetTimeString(time_t time);
    void        SendPacket(Player* player);
    void        OpenPanel(Player* player);

    // 旧 SignInPlayerScript::OnLogin —— 旧核心未注册该脚本, 本模块同样不注册
    void OnLogin(Player* player);
    // 新核心需显式清理(旧核心状态挂在 Player 字段上, 随对象销毁)
    void OnLogout(Player* player);

private:
    SignIn() = default;
    ~SignIn() = default;
    SignIn(SignIn const&) = delete;
    SignIn& operator=(SignIn const&) = delete;

    SignInState GetState(Player* player) const;
    void        SetState(Player* player, SignInState const& state);

    // 旧全局 `extern std::unordered_map<uint32, uint32> SignInMap`(天数 -> 奖励模板ID)
    std::unordered_map<uint32, uint32> _map;

    // 旧 player->signinTime / signinDays
    std::unordered_map<ObjectGuid, SignInState> _states;
    mutable std::mutex                          _mutex;
};

#define sSignIn SignIn::instance()

#endif // MODZH_CHARS_SIGNIN_H__
