#include "SqlBootstrap.h"

#include "DatabaseEnv.h"
#include "Log.h"
#include "Switch.h"

void SqlBootstrap::Bootstrap()
{
    // ---- 0. 前置: `__通用配置` 属于 mod-zh-base, 缺它说明 base 未导入, 开关行无从补起 ----
    if (!TableExists("__通用配置"))
    {
        LOG_ERROR("modules.mod-zh-custom",
            "SqlBootstrap: `__通用配置` 表不存在(mod-zh-base 未导入) —— 400~404 号开关无法自检补行, "
            "请确认 mod-zh-base 的 SQL 位于 data/sql/db-world/（worldserver 启动自动应用），或手动导入 mod_zh_base_world_switch.sql");
        return;
    }

    // ---- 1. 自管表: 缺表才建 (权威 DDL 见 data/sql/db-world/mod_zh_custom_world.sql, 两处必须同步) ----
    if (!TableExists("_平衡_急速技能名单"))
    {
        WorldDatabase.DirectExecute(
            "CREATE TABLE IF NOT EXISTS `_平衡_急速技能名单` ("
            "`技能ID` INT UNSIGNED NOT NULL COMMENT '技能 ID',"
            "`名单类型` TINYINT UNSIGNED NOT NULL DEFAULT 1 COMMENT '1=白名单(强制物理补偿) 2=黑名单(排除)',"
            "`备注` VARCHAR(100) NOT NULL DEFAULT '' COMMENT '运营备注',"
            "PRIMARY KEY (`技能ID`)"
            ") ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = '急速平衡-技能名单(CombatBalance)'");

        if (TableExists("_平衡_急速技能名单"))
            LOG_INFO("modules.mod-zh-custom", "SqlBootstrap: 已自动建表 `_平衡_急速技能名单`.");
        else
            LOG_ERROR("modules.mod-zh-custom",
                "SqlBootstrap: 建表 `_平衡_急速技能名单` 失败 —— 检查数据库账号是否有 CREATE/ALTER 权限");
    }

    // ---- 2. 开关行: 缺哪行补哪行, 绝不覆盖运营已调值 (默认值与 .sql 文件保持一致) ----
    uint32 ensured = 0;
    EnsureSwitchRow(400, "0", ensured);             // 急速平衡总开关
    EnsureSwitchRow(401, "30|500|20", ensured);     // 物理技能补偿: 阈值%|千分比|上限%
    EnsureSwitchRow(402, "30|50", ensured);         // 法系软上限: 上限%|保留%
    EnsureSwitchRow(403, "0", ensured);             // DK符文急速总开关
    EnsureSwitchRow(404, "0|100|1000", ensured);    // DK符文急速: 阈值%|上限百分点|转化率千分比

    if (ensured)
        LOG_INFO("modules.mod-zh-custom", "SqlBootstrap: 已补插 {} 条缺失的 `__通用配置` 开关行(400~404).", ensured);

    // ---- 3. 刷新 sSwitch 缓存 (时序红线见 SqlBootstrap.h) ----
    sSwitch->Load();
}

bool SqlBootstrap::TableExists(char const* tableName) const
{
    QueryResult result = WorldDatabase.Query(Acore::StringFormat(
        "SELECT 1 FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = '{}'",
        tableName));
    return result != nullptr;
}

bool SqlBootstrap::SwitchRowExists(uint32 id) const
{
    QueryResult result = WorldDatabase.Query(Acore::StringFormat(
        "SELECT 1 FROM `__通用配置` WHERE `ID` = {}",
        id));
    return result != nullptr;
}

void SqlBootstrap::EnsureSwitchRow(uint32 id, char const* defaultValue, uint32& ensured)
{
    if (SwitchRowExists(id))
        return;

    WorldDatabase.DirectExecute(Acore::StringFormat(
        "INSERT INTO `__通用配置` (`ID`, `参数`) VALUES ({}, '{}')",
        id, defaultValue));
    ++ensured;
}
