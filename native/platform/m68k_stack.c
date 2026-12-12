/* The stack of the 68k build. libnix reads `__stack` (with -u ___stkswap) and runs main() on a
 * stack of that size; the Shell's default (4 KB) is far too small for the sim and Lua. */
unsigned long __stack = 1048576UL;
