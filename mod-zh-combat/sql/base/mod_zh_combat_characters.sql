-- mod-zh-combat / 序位 24: AntiCheat 反作弊
-- 表位于角色库 (acore_characters)。
-- 列名必须与 src/AntiCheat/AntiCheat.cpp::AntiCheat::SaveAndNotice 中的 INSERT 顺序一致。
--
-- 导入 (必须带库名; 中文内容需 utf8mb4):
--   mysql -u<user> -p --default-character-set=utf8mb4 acore_characters < mod_zh_combat_characters.sql
--
-- 表名说明: **故意沿用旧核心的历史拼写** `chatacters_anticheat`(少一个 r)。
--   这是旧核心线上库里真实存在的表名(CHAR_INS_AC 的 INSERT 目标), 一旦"顺手改正"成
--   characters_anticheat, 线上已有的历史检测记录就全部读不到、新记录也会写进另一张空表。
--   属于存量表 => 只写 CREATE TABLE IF NOT EXISTS, **绝不 DROP**(里面是玩家违规记录)。
--   注: 该表是内部日志表, 按 CONVENTIONS.md §1 的中文表名约定本应改名; 此处以"不丢线上数据"
--   优先, 与约定冲突时以本文件注释为准。

CREATE TABLE IF NOT EXISTS `chatacters_anticheat` (
    `name`    VARCHAR(12) NOT NULL DEFAULT '' COMMENT '角色名',
    `account` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT '账号 ID',
    `type`    VARCHAR(32) NOT NULL DEFAULT '' COMMENT '判定类型: 飞天 / 加速 / 传送 / 其他',
    `time`    VARCHAR(64) NOT NULL DEFAULT '' COMMENT '发生时间(中文串, 由 AntiCheat::GetTimeString 生成)',
    KEY `idx_account` (`account`)
) ENGINE = InnoDB DEFAULT CHARSET = utf8mb4 COMMENT = 'mod-zh-combat AntiCheat: 外挂检测记录(沿用旧核心表名拼写)';
