// script/luahost.h -- the embedded Lua 5.1.5 (third_party/lua51, the version OpenRA's Eluant runs).
// Mission scripts and OpenRA's script API arrive in plan P7; for now: one state with the libraries
// OpenRA's sandbox keeps (base, string, table, math).
#ifndef OPENRA_NATIVE_SCRIPT_LUAHOST_H
#define OPENRA_NATIVE_SCRIPT_LUAHOST_H

#include <stddef.h>

namespace openra_port {

// Runs `chunk` in a fresh state and writes the string value of its first result (or the error) to
// out. Returns false on a Lua error.
bool RunLuaChunk(const char* chunk, char* out, size_t outLen);

} // namespace openra_port

#endif
