// platform/files.h -- the few file-system calls the game needs beyond fopen: save games (listing,
// directory creation, delete, replace) and the date. Two backends: files_sdl.cpp (POSIX, the Linux
// development build) and files_wos.cpp (dos.library on WarpOS). Called on save / load / menu opening
// only, never per frame (manual §Performance).
//
// Paths: "PROGDIR:saves/x.orsave" style on the Amiga (the manual: no "./" or "../", no chdir),
// "saves/x.orsave" on the host. A directory path may end in "/" or ":"; the helpers add nothing.
#ifndef OPENRA_NATIVE_PLATFORM_FILES_H
#define OPENRA_NATIVE_PLATFORM_FILES_H

#include <stdint.h>

namespace openra_port {

// Creates the directory `path` (no trailing slash) if it does not exist. True when it exists afterwards.
bool FsMakeDir(const char* path);
// Deletes a file. True when it is gone afterwards.
bool FsDelete(const char* path);
// Moves `from` over `to` (an existing `to` is deleted first: AmigaDOS Rename fails on an existing target).
bool FsReplace(const char* from, const char* to);
// Calls cb(name, user) for every plain file in `dir` (the name only, no path), in no particular order.
// False if the directory cannot be read (it does not exist yet).
typedef void (*FsListCallback)(const char* name, void* user);
bool FsList(const char* dir, FsListCallback cb, void* user);
// Local date and time as seconds since 1978-01-01 00:00 (AmigaDOS's epoch); 0 if unknown.
uint32_t FsNowSeconds();

} // namespace openra_port

#endif
