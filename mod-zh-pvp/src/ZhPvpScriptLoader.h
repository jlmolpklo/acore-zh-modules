#ifndef MODZH_PVP_SCRIPTLOADER_H__
#define MODZH_PVP_SCRIPTLOADER_H__

// modules/CMakeLists.txt 的 ConfigureScriptLoader 会按目录名生成 `Addmod_zh_pvpScripts()`
// 的调用(目录名 `mod-zh-pvp` 的 `-` 换成 `_`), 定义在 src/ScriptLoader.cpp。
void Addmod_zh_pvpScripts();

#endif // MODZH_PVP_SCRIPTLOADER_H__
