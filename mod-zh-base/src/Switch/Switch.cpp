#include "Switch.h"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <mutex>

#include "Common.h"
#include "DatabaseEnv.h"
#include "QueryResult.h"

// ★ 热重载: 三个派生值改原子 —— 见 Switch.h 的说明(地图线程直读)。
std::atomic<uint32> PlayerTimeRewType{ 0 };
std::atomic<uint32> PlayerTimeRewIntervals{ 0 };
std::atomic<uint32> AntiCheatType{ 0 };

namespace
{
    using SwitchTable = std::vector<SwitchTemplate>;

    // ★ 热重载: 与 base 的 `CoreString` 同款 —— "原子换指针 + 旧表永不释放"。
    //   为什么不用互斥量: `__通用配置` 被多个模块在**地图线程**读(AntiFarm / AntiCheat / VIP /
    //   LoginAnnounce …), 持锁会把 9 个地图线程串到同一条缓存行上; 而 `GetParam` 是全部调用
    //   (项目内 89 处 `sSwitch->Get*`)的**唯一漏斗** ⇒ 只需在这一处做一次 acquire load。
    std::atomic<SwitchTable*> g_switchTable{ nullptr };

    // 历史版本, 永不释放(reload 是低频手工操作)。理由同 CoreString: 读者可能在"换表之后"
    // 仍持有旧表内的 `std::string` 引用(如 `GetParam` 返回的拷贝已脱离, 但 `GetFlag` 等
    // 中间层仍以引用遍历), 释放旧表会让这些指针悬垂。
    std::vector<std::unique_ptr<SwitchTable>> g_switchGraveyard;

    // 仅串行化 `Load()` 自身(防"手工 .reload config"与开服装载路径并发进入)。
    // ⚠️ 读者路径**完全不碰**这把锁 ⇒ 地图线程零阻塞。
    std::mutex g_switchLoadMutex;

    // 通用字符串分割工具（原 CommonFunc::SplitStr，CommonFunc 迁移前本地内置）
    std::vector<std::string> SplitStr(std::string str, std::string pattern)
    {
        std::string::size_type pos;
        std::vector<std::string> result;
        str += pattern;
        int size = int(str.size());
        for (int i = 0; i < size; i++)
        {
            pos = str.find(pattern, i);
            if (pos < size)
            {
                std::string s = str.substr(i, pos - i);
                result.push_back(s);
                i = int(pos + pattern.size() - 1);
            }
        }
        return result;
    }

} // namespace

void Switch::Load()
{
    std::lock_guard<std::mutex> guard(g_switchLoadMutex);

    // 新表一创建就交给墓地持有 —— `g_switchTable` 只是"当前是哪一份"的标记。
    g_switchGraveyard.emplace_back(std::make_unique<SwitchTable>());
    SwitchTable* table = g_switchGraveyard.back().get();

    QueryResult result = WorldDatabase.Query("SELECT ID, 参数 FROM `__通用配置`");
    if (result)
    {
        do
        {
            Field* fields = result->Fetch();
            SwitchTemplate temp;
            temp.Type = SwithTypes(fields[0].Get<uint32>());
            temp.param = fields[1].Get<std::string>();
            table->push_back(std::move(temp));
        } while (result->NextRow());
    }

    // 先发布新表, 再算派生值 —— `GetValue` / `GetFlagByIndex` 经 `GetParam`(不加锁, 读原子指针),
    // 此处调用**不会**递归持锁, 且读到的一定是刚发布的新表。
    g_switchTable.store(table, std::memory_order_release);

    // ⚠️ 行为等价性: 旧实现在 `!result` 时**直接 return** ⇒ 派生值保持上一次的值不变。
    //    这里用同样的守卫复刻该语义(表为空时不动派生值), 不引入差异。
    if (result)
    {
        PlayerTimeRewType.store(GetValue(ST_TIME_REW), std::memory_order_relaxed);
        PlayerTimeRewIntervals.store(
            static_cast<uint32>(int32(atoi(GetFlagByIndex(ST_TIME_REW, 2).c_str())) * MINUTE * IN_MILLISECONDS),
            std::memory_order_relaxed);
        AntiCheatType.store(GetValue(ST_ANTICHEAT), std::memory_order_relaxed);
    }

    // 战场队列提示间隔：旧核心的 sBattlegroundMgr->SetAnnounceData 是自定义核心改动，
    // 新核心已内置 BattlegroundQueueAnnouncerUpdate（官方队列公告），此处不再调用。
}

std::string Switch::GetParam(SwithTypes type)
{
    // ★ 一次 acquire load 取当前表。该表在本进程内**永不被释放**(见上"墓地"),
    //   且本函数返回 `std::string` **拷贝** ⇒ 锁外随便用, 全程无需持锁, 地图线程零阻塞。
    SwitchTable const* table = g_switchTable.load(std::memory_order_acquire);
    if (!table)
        return "";

    for (SwitchTemplate const& itr : *table)
    {
        if (itr.Type == type)
        {
            return itr.param;
        }
    }

    return "";
}

std::string Switch::GetFlag(SwithTypes type)
{
    std::string param = GetParam(type);
    if (param.empty())
    {
        return "";
    }

    std::string::size_type idx = param.find("#");
    if (idx != std::string::npos)
    {
        return SplitStr(param, "#")[0];
    }

    return param;
}

std::string Switch::GetFlagByIndex(SwithTypes type, uint32 index)
{
    std::string flag = GetFlag(type);
    if (flag.empty())
    {
        return "";
    }

    std::string::size_type idx = flag.find("|");
    if (idx != std::string::npos)
    {
        std::vector<std::string> vec = SplitStr(flag, "|");
        if (index > vec.size())
        {
            return vec[0];
        }

        return vec[index - 1];
    }

    return flag;
}

int32 Switch::GetValueByIndex(SwithTypes type, uint32 index)
{
    return atoi(GetFlagByIndex(type, index).c_str());
}

bool Switch::GetOnOff(SwithTypes type)
{
    std::string param = GetParam(type);
    if (param.empty())
    {
        return false;
    }

    std::string::size_type idx = param.find("#");
    if (idx != std::string::npos)
    {
        return atoi(SplitStr(param, "#")[1].c_str()) > 0;
    }

    return atoi(param.c_str()) > 0;
}

int32 Switch::GetValue(SwithTypes type)
{
    std::string param = GetParam(type);
    if (param.empty())
    {
        return 0;
    }

    std::string::size_type idx = param.find("#");
    if (idx != std::string::npos)
    {
        return atoi(SplitStr(param, "#")[1].c_str());
    }

    return atoi(param.c_str());
}

void Switch::GetVec(SwithTypes type, std::vector<int32>& vec)
{
    std::string args = GetParam(type);
    if (args.empty())
    {
        return;
    }

    // 原实现按 # 分段后按 | 拆分（原使用 strtok + Tokenizer，新核心无 Tokenizer）
    std::vector<std::string> flagParts = SplitStr(args, "#");
    if (flagParts.empty())
    {
        return;
    }

    std::vector<std::string> tokens = SplitStr(flagParts[0], "|");
    for (std::vector<std::string>::const_iterator itr = tokens.begin(); itr != tokens.end(); ++itr)
    {
        vec.push_back(atoi(itr->c_str()));
    }
}