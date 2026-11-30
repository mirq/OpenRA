#!/usr/bin/env python3
"""The native Lua (openra_native --luatest) gives the same result as the Lua OpenRA runs
(bin/lua51.so, Lua 5.1.5 via Eluant) for the same chunk.

  check_lua.py OPENRA_NATIVE LUA51_SO
"""
import ctypes
import subprocess
import sys

CHUNK = (b"local t = {} for i = 1, 10 do t[#t + 1] = i * 0.1 end "
         b"return string.format('%.17g %d %s', t[3] * 3 + 1 / 3, #t, tostring(math.floor(2^31 + 0.5)))")

L = ctypes.CDLL(sys.argv[2])
L.luaL_newstate.restype = ctypes.c_void_p
L.luaL_openlibs.argtypes = [ctypes.c_void_p]
L.luaL_loadstring.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
L.lua_pcall.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int]
L.lua_tolstring.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p]
L.lua_tolstring.restype = ctypes.c_char_p
st = L.luaL_newstate()
L.luaL_openlibs(st)
if L.luaL_loadstring(st, CHUNK) != 0 or L.lua_pcall(st, 0, 1, 0) != 0:
    sys.exit('OpenRA Lua failed')
expected = L.lua_tolstring(st, -1, None).decode()
actual = subprocess.run([sys.argv[1], '--luatest'], capture_output=True, text=True).stdout.strip()
actual = actual.removeprefix('luatest: ')
print(f'native "{actual}", OpenRA "{expected}"')
sys.exit(0 if actual == expected else 1)
