// ==================================================================================================
// mod-zh-instance / B5 · 序位 47b-3 SACity(僵尸围城) —— 常量头
//
// 旧核心位置: xiaohuaiazcore/src/server/scripts/Custom/CustomEvent/SACity/SA.h(17 行, 实测活行 13)
//             业务/脚本体在 SACityHooks.cpp(旧 `SAScripts.cpp`, 226 行, 实测活行 197)。
//
// --------------------------------------------------------------------------------------------------
// ★ 旧 `SA.h` 里那个 `SACity` 单例**不迁移** —— 它是**死代码**
//
//   旧 `SA.h:5-17`:
//       class SACity
//       {
//       public:
//           static SACity* instance() { static SACity instance; return &instance; }
//       private:
//       };                              // ← 类体是**空的**: 没有任何成员、方法、状态
//       #define sSACity SACity::instance()
//
//   全旧核 grep 的结论(逐条列出, 不留"可能是别处用了"的疑问):
//       `sSACity`   → 命中 1 处, **只有** `SA.h:17` 自己的宏定义;
//       `SACity`    → 命中 6 处, 除 `SA.h` 自身的 4 处(类名 / instance / 宏)之外只有
//                     `Event.cpp:14` 与 `CustomEvent.cpp:14` 两个 `#include "SACity/SA.h"`;
//                     而这两个文件**都没有**用到 `sSACity`(它们要的是下面两个宏)。
//   ⇒ 该单例的"用户数 = 0", 且没有状态可迁 ⇒ **不迁移**(与 47b-2 对 `UkBGTriggerAI` 里
//     "声明但全文件从未使用"的 `SummonList Summons;` 同款处置)。
//   ⚠️ 反过来说: 如果将来有人需要它, 那时再按需加 —— 现在凭空保留一个空单例只会让人误以为
//      "这里面有共享状态, 改它要加锁", 是**误导**。
//
// --------------------------------------------------------------------------------------------------
// ★ 下面两个宏必须保留: 它们是本组件的**唯一**跨文件契约
//   `EVENT_ID_SA`          旧 `SA.h:1` —— 游戏事件 id, 决定"是否处于僵尸围城活动期"
//   `CorpseCreature_ENTRY` 旧 `SA.h:3` —— 僵尸生物 entry, 既是 `SummonCreature` 的参数,
//                                          也是 `FindNearestCreature` 的**去重判据**
//                                          (见 SACityHooks.cpp 的 `EVENT_SUMMON` 分支)
// ==================================================================================================

#ifndef MODZH_INSTANCE_SACITY_H__
#define MODZH_INSTANCE_SACITY_H__

// 旧 `SA.h:1-3`(逐字保留宏名与数值)
#define EVENT_ID_SA 80

#define CorpseCreature_ENTRY 50008

#endif // MODZH_INSTANCE_SACITY_H__
