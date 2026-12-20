#include "Rank.h"

#include "Player.h"
#include "ScriptMgr.h"

// ==================================================================================================
// 序位 40 Rank —— 核心钩子接入
//
// 旧调用点 -> 新钩子 对照表
// --------------------------------------------------------------------------------------------------
//   旧核心位置                                        | 新核心落点                        | 级别
//   --------------------------------------------------|-----------------------------------|------
//   DataLoader.cpp:249  sRank->Load()                 | WorldScript::                     | (A)
//                                                     |  OnLoadCustomDatabaseTable        |
//   Rank.cpp:219-243    RankScript::OnLogin           | PlayerScript::OnPlayerLogin       | (A)
//                       (装载 + UpdatePrefix +        |  (装载; 前缀/地图/GC_S_CHAR       |
//                        SendCharData + OnEnterMap)   |   三项为跨批次待办, 见 Rank.h)    |
//   Rank.cpp:245-248    RankScript::OnLogout          | PlayerScript::OnPlayerLogout      | (A)
//   Player.h:1415-1417  rankValue/rankLevel/          | 类内 _states(按 ObjectGuid,       | (A)
//                       maxRankValue 三字段           |  登出丢弃)                        |
//   MainFunc.cpp:535    case MF_RANK                  | sRank->RegisterToMainFunc()       | (A)
//   MainFunc.cpp:348    case SENDER_RANK              | sRank->RegisterToMainFunc()       | (A)
//   GCAddon.cpp:694     SendAllData -> SendPacket     | sRank->RegisterToGCAddon()        | (A)
//   GCAddon.cpp:1071    GC_S_CHAR 的 rankLevel 字段    | ✅ 序位 41 已统一注册; 本序位  | —
//                                                     | 提供 GetRankLevel()              |
//   Requirement.cpp:514/523/253/811 rankLevel 校验+文案 | sRank->RegisterToRequirement()   | (A)
//   CreatureMod.cpp:166-177 击杀发放 Rank 值           | sRank->RegisterToReward()         | (A)
//   CustomCommand.cpp:1220 `._add rankvalue`          | (随 GM 命令批次欠账, 见 Rank.h)    | —
//   Rank.cpp:163/:172   account_rank / character_rank | 沿用英文原名、零迁移(DDL 见        | (A)
//                       两张存量表                     |  mod_zh_chars_characters/auth.sql) |
//
//   (A) = 语义等价, 仅落点从"核心字段 / 核心硬编码"改为"模块自管状态 / 钩子 / 注册表"。
//
// --------------------------------------------------------------------------------------------------
// ★ Load() 的钩子选型: OnLoadCustomDatabaseTable(与序位 38/39 同)
// --------------------------------------------------------------------------------------------------
//   旧核心把 `sRank->Load()` 放在 DataLoader(DataLoader.cpp:249)里, 只查世界库 ⇒ 不需要
//   序位 36 Talisman 那个 `OnBeforeWorldInitialized` 的偏离。
//
// --------------------------------------------------------------------------------------------------
// ★ PlayerScript 的 enabledHooks
// --------------------------------------------------------------------------------------------------
//   只挂 PLAYERHOOK_ON_LOGIN | PLAYERHOOK_ON_LOGOUT 两个枚举 —— 钩子红线: override 了钩子
//   却不列进构造函数第二参数会**静默失效**(无编译错误、无运行时报错)。
//
// --------------------------------------------------------------------------------------------------
// ★ 线程安全备注
// --------------------------------------------------------------------------------------------------
//   Update() 从地图更新线程(mod-zh-combat 的 CreatureMod::OnCreatureKill)与世界线程
//   (登录/登出/gossip)同时进入 Rank 的状态区, 两把锁与取锁顺序见 Rank.h "★ 线程安全"。
// ==================================================================================================

class ZhCharsRank_WorldScript : public WorldScript
{
public:
    ZhCharsRank_WorldScript() : WorldScript("ZhCharsRank_WorldScript", {
        WORLDHOOK_ON_LOAD_CUSTOM_DATABASE_TABLE,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    }) { }

    void OnLoadCustomDatabaseTable() override
    {
        sRank->Load();
    }

    // 旧 `DataLoader.cpp:281 DataLoaderWorldScript::OnAfterConfigLoad(bool)` —— 手工 `.reload config`。
    // ⚠️ `if (reload)` 守卫**必需**: 启动时本钩子(`World.cpp:297`, 实参 `false`)**早于**
    //    `OnLoadCustomDatabaseTable`(`:376`), 不加守卫会在启动时把表白读一遍。
    void OnAfterConfigLoad(bool reload) override
    {
        if (reload)
            sRank->Load();
    }
};

class ZhCharsRank_PlayerScript : public PlayerScript
{
public:
    ZhCharsRank_PlayerScript() : PlayerScript("ZhCharsRank_PlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT
    }) { }

    // 旧 RankScript::OnLogin: 装载 rankLevel/rankValue/maxRankValue(满级显示 100/100)。
    // (旧核心这里还调了 UpdatePrefix / SendCharData / OnEnterMap —— 三项均为跨批次待办,
    //  逐条标注在 Rank::OnLogin 的函数体里。)
    void OnPlayerLogin(Player* player) override
    {
        sRank->OnLogin(player);
    }

    // 旧 RankScript::OnLogout: 落库(REPLACE account_rank 或 character_rank)。
    void OnPlayerLogout(Player* player) override
    {
        sRank->OnLogout(player);
    }
};

void AddSC_zh_chars_rank()
{
    new ZhCharsRank_WorldScript();
    new ZhCharsRank_PlayerScript();

    // 旧 MainFunc.cpp 里硬编码的 MF_RANK / SENDER_RANK 两个 case。
    sRank->RegisterToMainFunc();

    // 旧 GCAddon::SendAllData 里硬编码的 sRank->SendPacket(player)。
    sRank->RegisterToGCAddon();

    // 旧 Requirement.cpp 里对 player->rankLevel / sRank->GetName 的四处直调。
    sRank->RegisterToRequirement();

    // 旧 CreatureMod.cpp 的击杀发放(mod-zh-combat 侧已在调 sRew->AddKillRankValue)。
    sRank->RegisterToReward();
}
