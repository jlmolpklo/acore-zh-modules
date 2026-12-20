#ifndef MODZH_ECONOMY_SCRIPTLOADER_H__
#define MODZH_ECONOMY_SCRIPTLOADER_H__

// modules/CMakeLists.txt 的 ConfigureScriptLoader 会按目录名生成 `Addmod_zh_economyScripts()`
// 的调用(目录名 `mod-zh-economy` 的 `-` 换成 `_`), 定义在 src/ScriptLoader.cpp。
void Addmod_zh_economyScripts();

#endif // MODZH_ECONOMY_SCRIPTLOADER_H__
