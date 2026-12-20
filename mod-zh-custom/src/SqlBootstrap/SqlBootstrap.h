#ifndef MODZH_CUSTOM_SQLBOOTSTRAP_H__
#define MODZH_CUSTOM_SQLBOOTSTRAP_H__

#include "Define.h"

// ==================================================================================================
// SQL 自检自建 (SqlBootstrap) —— mod-zh-custom 基础设施 (非玩法功能, 部署零人工步骤)
//
// 目的: 编译完成后直接起 worldserver, 不跑任何导入脚本, 世界库缺什么本功能就补什么:
//     1) 自管表 `_平衡_急速技能名单` 缺失 -> 按权威 DDL 建表;
//     2) `__通用配置` 中 400~404 号开关行缺失 -> 按默认值补行。
//
// **缺了才补, 绝不覆盖** —— 运营在库里调过的参数(如 401/402/404)重启后原样保留。
//   这与 .sql 文件的 DELETE+INSERT(重跑即重置)语义**刻意不同**; .sql 文件仍是权威结构备份
//   (手工全量重置用 apps/import_module_sql.sh), 两处 DDL 修改时必须同步。
//
// 时序红线(为什么最后要再调一次 sSwitch->Load()):
//   模块脚本按字母序注册(base < custom) ⇒ mod-zh-base 的 Switch 装载先于本 Bootstrap,
//   其全表缓存里还没有刚补插的 400~404 行 ⇒ Bootstrap 结束时刷新一次 sSwitch 缓存,
//   保证紧随其后的 CombatBalance::Load / RuneHaste::Load 能读到新行。
// ==================================================================================================
class SqlBootstrap
{
public:
    static SqlBootstrap* instance()
    {
        static SqlBootstrap instance;
        return &instance;
    }

    void Bootstrap();

private:
    SqlBootstrap() = default;

    [[nodiscard]] bool TableExists(char const* tableName) const;
    [[nodiscard]] bool SwitchRowExists(uint32 id) const;
    void EnsureSwitchRow(uint32 id, char const* defaultValue, uint32& ensured);
};

#define sSqlBootstrap SqlBootstrap::instance()

#endif // MODZH_CUSTOM_SQLBOOTSTRAP_H__
