#include "ZhCharsScriptLoader.h"

#include "ScriptMgr.h"

// 各功能注册函数(在各自 .cpp 内实现, 与 mod-zh-base / mod-zh-framework / mod-zh-items /
// mod-zh-combat 的惯例一致)
//
// 红线: 此处只允许调用 features.txt 中状态为 active 的注册函数。
//       未落地的功能必须保持注释, 否则会产生未定义符号导致链接失败。
//
// 另注(易踩的坑): 脚本类若 override 了钩子, 又**显式列出**了 enabledHooks 集合, 就必须把
// 用到的钩子枚举列全。AzerothCore 的 CALL_ENABLED_HOOKS 只遍历
// ScriptRegistry<T>::EnabledHooks[hook], 而该表仅由该参数填充 —— 显式列了却漏掉某个 =
// 那个钩子静默失效(无编译期报错, 运行时行为全无)。
// 反之, **完全不传**第二个参数是安全的: 基类构造函数里
// `if (enabledHooks.empty()) for (i = 0; i < XXXHOOK_END; ++i) enabledHooks.emplace_back(i);`
// 会把全部钩子打开(见 WorldScript.cpp:87-95 / PlayerScript.cpp:957-965)。
// 详见 MIGRATION_PROGRESS.md §5.1.1 与 apps/verify_module.py 第 [4] 项。
void AddSC_zh_chars_spiritpower();  // SpiritPower.cpp + SpiritPowerHooks.cpp (序位 28)
void AddSC_zh_chars_reincarnation();// Reincarnation.cpp + ReincarnationHooks.cpp (序位 29)
void AddSC_zh_chars_talentreq();    // TalentReq.cpp + TalentReqHooks.cpp     (序位 30)
void AddSC_zh_chars_signin();       // SignIn.cpp + SignInHooks.cpp           (序位 31)
void AddSC_zh_chars_skill();        // Skill.cpp + SkillHooks.cpp             (序位 32)
void AddSC_zh_chars_rune();         // Rune.cpp + RuneHooks.cpp               (序位 33)
void AddSC_zh_chars_soulstone();    // SoulStone.cpp + SoulStoneHooks.cpp     (序位 34)
void AddSC_zh_chars_soulstoneex();  // SoulStoneEx.cpp + SoulStoneExHooks.cpp (序位 35)
void AddSC_zh_chars_talisman();     // Talisman.cpp + TalismanHooks.cpp       (序位 36)
void AddSC_zh_chars_recruit();      // Recruit.cpp + RecruitHooks.cpp         (序位 37)
void AddSC_zh_chars_statpoints();   // StatPoints.cpp + StatPointsHooks.cpp   (序位 38)
void AddSC_zh_chars_honorrank();    // HonorRank.cpp + HonorRankHooks.cpp     (序位 39)
void AddSC_zh_chars_rank();         // Rank.cpp + RankHooks.cpp               (序位 40)
void AddSC_zh_chars_vip();          // VIP.cpp + VIPHooks.cpp                 (序位 41)
void AddSC_zh_chars_command();      // Command/CharsCommandScript.cpp          (命令批次, 2026-09-26)

void Addmod_zh_charsScripts()
{
    AddSC_zh_chars_spiritpower();
    AddSC_zh_chars_reincarnation();
    AddSC_zh_chars_talentreq();
    AddSC_zh_chars_signin();
    AddSC_zh_chars_skill();
    AddSC_zh_chars_rune();
    AddSC_zh_chars_soulstone();
    AddSC_zh_chars_soulstoneex();
    AddSC_zh_chars_talisman();
    AddSC_zh_chars_recruit();
    AddSC_zh_chars_statpoints();
    AddSC_zh_chars_honorrank();
    AddSC_zh_chars_rank();
    AddSC_zh_chars_vip();
    AddSC_zh_chars_command();
}
