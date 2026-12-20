#include "ZhItemsScriptLoader.h"

#include "ScriptMgr.h"

// 各功能注册函数(在各自 .cpp 内实现, 与 mod-zh-framework 的 ScriptLoader 惯例一致)
// 红线: 此处只允许调用 features.txt 中状态为 active 的注册函数。
//       未落地的功能必须保持注释, 否则会产生未定义符号导致链接失败。
//
// 另注(易踩的坑): 脚本类若 override 了钩子, 必须把自己用到的钩子枚举逐条列在构造函数
// 第二个参数 enabledHooks 里。AzerothCore 的 CALL_ENABLED_HOOKS 只遍历
// ScriptRegistry<T>::EnabledHooks[hook], 而该表仅由该参数填充 —— 不列 = 钩子静默失效
// (无编译期报错, 运行时行为全无)。详见 2026-09-16 复盘记录。
void AddSC_zh_items_sqlbootstrap();    // SqlBootstrap/ (世界库自检自建, 2026-10-12) —— ⚠️ 必须最先注册
void AddSC_zh_items_gs();
void AddSC_zh_items_itemset();
void AddSC_zh_items_transmog();         // Transmogrification.cpp
void AddSC_zh_items_transmogitem();     // TransmogrificationItem.cpp
void AddSC_zh_items_extraequipment();   // ExtraEquipment.cpp + ExtraEquipmentNpc.cpp
void AddSC_zh_items_randomenchant();    // RandomEnchant.cpp
void AddSC_zh_items_itemmod();          // ItemMod*.cpp (序位 20, 含 ItemModHooks.cpp 的核心钩子接入)
void AddSC_zh_items_command();          // Command/ItemsCommandScript.cpp (命令批次, 2026-09-26)

void Addmod_zh_itemsScripts()
{
    AddSC_zh_items_sqlbootstrap();
    AddSC_zh_items_gs();
    AddSC_zh_items_itemset();
    AddSC_zh_items_transmog();
    AddSC_zh_items_transmogitem();
    AddSC_zh_items_extraequipment();
    AddSC_zh_items_randomenchant();
    AddSC_zh_items_itemmod();
    AddSC_zh_items_command();
}
