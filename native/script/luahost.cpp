// script/luahost.cpp -- see luahost.h.
#include "luahost.h"

#include <stdio.h>

extern "C" {
#include "../third_party/lua51/lua.h"
#include "../third_party/lua51/lauxlib.h"
#include "../third_party/lua51/lualib.h"
}

namespace openra_port {

bool RunLuaChunk(const char* chunk, char* out, size_t outLen)
{
    lua_State* L = luaL_newstate();
    if (!L)
    {
        snprintf(out, outLen, "out of memory");
        return false;
    }
    static const luaL_Reg kLibs[] = {
        { "", luaopen_base }, { LUA_TABLIBNAME, luaopen_table }, { LUA_STRLIBNAME, luaopen_string },
        { LUA_MATHLIBNAME, luaopen_math }, { NULL, NULL }
    };
    for (const luaL_Reg* lib = kLibs; lib->func; ++lib)
    {
        lua_pushcfunction(L, lib->func);
        lua_pushstring(L, lib->name);
        lua_call(L, 1, 0);
    }
    const bool ok = luaL_loadstring(L, chunk) == 0 && lua_pcall(L, 0, 1, 0) == 0;
    const char* s = lua_tostring(L, -1);
    snprintf(out, outLen, "%s", s ? s : "(nil)");
    lua_close(L);
    return ok;
}

} // namespace openra_port
