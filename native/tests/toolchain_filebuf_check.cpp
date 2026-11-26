// tests/toolchain_filebuf_check.cpp -- one-time SDK libstdc++ smoke check
// (porting manual §C++, fix #4: the SDK's bits/gthr-default.h declares a
// 64-byte __gthread_mutex_t but libstdc++.a was built with 60; the mismatch
// shows at run time as a locale crash, so check sizeof once, at build time).
//
// Compare the printed number with the library side (nm/objdump on libstdc++'s
// filebuf ctor, which clears the mutex). DOSBox's SDK: 176 from the headers,
// 172 in the library. Record the numbers in PORTING-WARPOS.md §9 once the
// MOS2WOS overlay exists.
#include <fstream>
#include <cstdio>

int main()
{
    printf("sizeof(std::filebuf) = %zu\n", sizeof(std::filebuf));
    return 0;
}
