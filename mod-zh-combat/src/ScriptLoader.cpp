#include "ZhCombatScriptLoader.h"

#include "ScriptMgr.h"

// 各功能注册函数(在各自 .cpp 内实现, 与 mod-zh-base / mod-zh-framework / mod-zh-items 的惯例一致)
//
// 红线: 此处只允许调用 features.txt 中状态为 active 的注册函数。
//       未落地的功能必须保持注释, 否则会产生未定义符号导致链接失败。
//
// 另注(易踩的坑): 脚本类若 override 了钩子, 必须把自己用到的钩子枚举逐条列在构造函数
// 第二个参数 enabledHooks 里。AzerothCore 的 CALL_ENABLED_HOOKS 只遍历
// ScriptRegistry<T>::EnabledHooks[hook], 而该表仅由该参数填充 —— 不列 = 钩子静默失效
// (无编译期报错, 运行时行为全无)。详见 MIGRATION_PROGRESS.md §5.1.1。
void AddSC_zh_combat_zoneaura();   // ZoneAura.cpp + ZoneAuraHooks.cpp (序位 21)
void AddSC_zh_combat_petmod();     // PetMod.cpp + PetModHooks.cpp     (序位 22)
void AddSC_zh_combat_antifarm();   // AntiFarm.cpp + AntiFarmHooks.cpp (序位 23)
void AddSC_zh_combat_anticheat();  // AntiCheat.cpp + AntiCheatHooks.cpp (序位 24)
void AddSC_zh_combat_charmod();    // CharMod.cpp + CharModHooks.cpp     (序位 25)
void AddSC_zh_combat_creaturemod();// CreatureMod.cpp + CreatureModHooks.cpp (序位 26)
void AddSC_zh_combat_spellmod();   // SpellMod.cpp + SpellModHooks.cpp     (序位 27)

void Addmod_zh_combatScripts()
{
    AddSC_zh_combat_zoneaura();
    AddSC_zh_combat_petmod();
    AddSC_zh_combat_antifarm();
    AddSC_zh_combat_anticheat();
    AddSC_zh_combat_charmod();
    AddSC_zh_combat_creaturemod();
    AddSC_zh_combat_spellmod();
}
