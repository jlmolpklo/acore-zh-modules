#include "SignIn.h"

// ==================================================================================================
// 序位 31 SignIn —— 核心钩子接入
//
// ★ 本序位在旧核心里是**整体停用**的(详见 SignIn.h 文件头), 因此本文件**不注册任何脚本**,
//   与旧核心 AddSC_SignIn() 的"空函数体"逐字一致:
//
//     旧 SignIn.cpp:168-171
//     void AddSC_SignIn()
//     {
//         //new SignInPlayerScript();
//     }
//
//   ⇒ 不挂 WorldScript(旧 DataLoader.cpp:246 的 sSignIn->Load() 也在注释块里,
//     且 SignIn::Load() 自身就是停用态), 也不挂 PlayerScript。
//
// 将来若要启用签到, 需要同时做三件事(缺一不可):
//   1) SignIn.cpp::Load() 解除注释并填 `_签到_奖励` 表;
//   2) 本文件里补 WorldScript(WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE -> sSignIn->Load())
//      与 PlayerScript(PLAYERHOOK_ON_LOGIN / PLAYERHOOK_ON_LOGOUT), 并**把钩子枚举逐条列进
//      enabledHooks**(否则钩子静默失效, 见 MIGRATION_PROGRESS.md §5.1.1);
//   3) SignIn::SendPacket() 的下发语句解除注释, 并在 GCAddon 注册对应数据段。
// ==================================================================================================

void AddSC_zh_chars_signin()
{
    // 与旧核心 AddSC_SignIn() 一致: 不注册任何脚本(整体停用态)。
}
