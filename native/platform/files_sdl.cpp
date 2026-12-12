// platform/files_sdl.cpp -- platform/files.h for the Linux development build (POSIX).
#include "files.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace openra_port {

bool FsMakeDir(const char* path)
{
    struct stat st;
    if (stat(path, &st) == 0)
        return S_ISDIR(st.st_mode);
    return mkdir(path, 0755) == 0;
}

bool FsDelete(const char* path)
{
    return unlink(path) == 0 || access(path, F_OK) != 0;
}

bool FsReplace(const char* from, const char* to)
{
    return rename(from, to) == 0; // POSIX rename replaces atomically
}

bool FsList(const char* dir, FsListCallback cb, void* user)
{
    DIR* d = opendir(dir);
    if (!d)
        return false;
    while (const struct dirent* e = readdir(d))
        if (e->d_name[0] != '.')
            cb(e->d_name, user);
    closedir(d);
    return true;
}

uint32_t FsNowSeconds()
{
    const time_t now = time(NULL);
    struct tm lt;
    if (now == (time_t)-1 || !localtime_r(&now, &lt))
        return 0;
    // local wall-clock seconds since 1978-01-01 (days from civil: 1970-01-01 -> 1978-01-01 = 2922 days)
    const long y = lt.tm_year + 1900, m = lt.tm_mon + 1, d = lt.tm_mday;
    const long yy = m <= 2 ? y - 1 : y;
    const long era = (yy >= 0 ? yy : yy - 399) / 400;
    const long yoe = yy - era * 400;
    const long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const long days = era * 146097 + doe - 719468; // since 1970-01-01
    const long secs = days * 86400 + lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec - 2922L * 86400;
    return secs > 0 ? uint32_t(secs) : 0;
}

} // namespace openra_port
