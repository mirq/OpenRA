// platform/files_wos.cpp -- platform/files.h for WarpOS: dos.library from the PPC program (the same
// proto stubs platform_wos.cpp and wos_clock.c use). Used on save / load / menu opening only.
#include "files.h"

#include <string.h>

#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/datetime.h>
#include <proto/dos.h>

namespace openra_port {

bool FsMakeDir(const char* path)
{
    if (BPTR lock = Lock((STRPTR)path, SHARED_LOCK)) // already there
    {
        UnLock(lock);
        return true;
    }
    if (BPTR lock = CreateDir((STRPTR)path))
    {
        UnLock(lock);
        return true;
    }
    return false;
}

bool FsDelete(const char* path)
{
    return DeleteFile((STRPTR)path) != 0;
}

bool FsReplace(const char* from, const char* to)
{
    DeleteFile((STRPTR)to); // Rename fails when the target exists; a missing one is fine
    return Rename((STRPTR)from, (STRPTR)to) != 0;
}

bool FsList(const char* dir, FsListCallback cb, void* user)
{
    BPTR lock = Lock((STRPTR)dir, SHARED_LOCK);
    if (!lock)
        return false;
    // The FileInfoBlock must be longword aligned: AllocDosObject does that.
    struct FileInfoBlock* fib = (struct FileInfoBlock*)AllocDosObject(DOS_FIB, NULL);
    bool ok = false;
    if (fib)
    {
        if (Examine(lock, fib) && fib->fib_DirEntryType > 0)
        {
            ok = true;
            while (ExNext(lock, fib))
                if (fib->fib_DirEntryType < 0) // a plain file
                    cb((const char*)fib->fib_FileName, user);
        }
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(lock);
    return ok;
}

uint32_t FsNowSeconds()
{
    struct DateStamp stamp;
    DateStamp(&stamp);
    return uint32_t(stamp.ds_Days) * 86400u + uint32_t(stamp.ds_Minute) * 60u + uint32_t(stamp.ds_Tick / 50);
}

} // namespace openra_port
