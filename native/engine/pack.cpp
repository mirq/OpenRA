// engine/pack.cpp -- "OPAK" reader; see pack.h for the format contract.
#include "pack.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

namespace openra_port {

namespace {

void SetErr(char* err, size_t errLen, const char* msg)
{
    if (err && errLen)
        snprintf(err, errLen, "%s", msg);
}

} // namespace

PackFile::~PackFile()
{
    CloseFile();
}

bool PackFile::Load(const char* path, char* err, size_t errLen, uint32_t maxEntries)
{
    CloseFile();
    FILE* f = fopen(path, "rb");
    if (!f)
    {
        if (err && errLen)
            snprintf(err, errLen, "cannot open pack file '%s' (errno %d)", path, errno);
        return false;
    }

    // Large stdio buffer: fewer 68k trips per read on WarpOS (manual §Files).
    if (setvbuf(f, NULL, _IOFBF, 64 * 1024) != 0)
    {
        SetErr(err, errLen, "setvbuf failed");
        fclose(f);
        return false;
    }

    uint8_t header[12];
    if (fread(header, 1, sizeof(header), f) != sizeof(header) ||
        header[0] != 'O' || header[1] != 'P' || header[2] != 'A' || header[3] != 'K')
    {
        SetErr(err, errLen, "bad magic (not an OPAK pack)");
        fclose(f);
        return false;
    }

    const uint32_t version = ReadU32(header + 4);
    if (version != 1)
    {
        SetErr(err, errLen, "unknown pack version");
        fclose(f);
        return false;
    }

    count = ReadU32(header + 8);
    if (count == 0 || count > maxEntries)
    {
        SetErr(err, errLen, "implausible entry count");
        fclose(f);
        return false;
    }

    entries = new Entry[count];
    memset(entries, 0, sizeof(Entry) * count);

    for (uint32_t i = 0; i < count; ++i)
    {
        uint8_t lenBuf[4];
        if (fread(lenBuf, 1, 4, f) != 4)
        {
            SetErr(err, errLen, "truncated directory (name length)");
            CloseFile();
            return false;
        }
        const uint32_t nameLen = ReadU32(lenBuf);
        if (nameLen == 0 || nameLen >= sizeof(entries[i].name))
        {
            SetErr(err, errLen, "bad entry name length");
            CloseFile();
            return false;
        }

        uint8_t typeBuf[4];
        uint8_t offBuf[8];
        uint8_t lenBuf2[8];
        if (fread(entries[i].name, 1, nameLen, f) != nameLen ||
            fread(typeBuf, 1, 4, f) != 4 ||
            fread(offBuf, 1, 8, f) != 8 ||
            fread(lenBuf2, 1, 8, f) != 8)
        {
            SetErr(err, errLen, "truncated directory");
            CloseFile();
            return false;
        }
        entries[i].name[nameLen] = '\0';
        entries[i].type = ReadU32(typeBuf);
        entries[i].offset = 0;
        entries[i].length = 0;
        for (int b = 0; b < 8; ++b)
        {
            entries[i].offset = (entries[i].offset << 8) | offBuf[b];
            entries[i].length = (entries[i].length << 8) | lenBuf2[b];
        }
    }

    // Every payload must lie wholly inside the file: a truncated pack is a hard
    // error at open time, not a short read later.
    if (fseek(f, 0, SEEK_END) != 0)
    {
        SetErr(err, errLen, "cannot size pack file");
        CloseFile();
        fclose(f);
        return false;
    }
    const long fileSize = ftell(f);
    for (uint32_t i = 0; i < count; ++i)
    {
        if (fileSize < 0 || entries[i].offset > uint64_t(fileSize) ||
            entries[i].length > uint64_t(fileSize) - entries[i].offset)
        {
            SetErr(err, errLen, "truncated pack (entry extends past end of file)");
            CloseFile();
            fclose(f);
            return false;
        }
    }

    file = f;
    return true;
}

void PackFile::CloseFile()
{
    if (file != NULL)
    {
        fclose(static_cast<FILE*>(file));
        file = NULL;
    }
    delete[] entries;
    entries = NULL;
    count = 0;
}

void PackFile::SetEntrySuffix(const char* s)
{
    strncpy(suffix, s ? s : "", sizeof(suffix) - 1);
    suffix[sizeof(suffix) - 1] = 0;
}

int PackFile::FindEntry(const char* name) const
{
    if (suffix[0] && strlen(name) + strlen(suffix) < sizeof(entries[0].name))
    {
        char full[64];
        strcpy(full, name);
        strcat(full, suffix);
        for (uint32_t i = 0; i < count; ++i)
            if (strcmp(entries[i].name, full) == 0)
                return int(i);
    }
    for (uint32_t i = 0; i < count; ++i)
        if (strcmp(entries[i].name, name) == 0)
            return int(i);
    return -1;
}

uint32_t PackFile::EntryType(int index) const
{
    return entries[index].type;
}

uint32_t PackFile::EntrySize(int index) const
{
    return uint32_t(entries[index].length);
}

// A const read temporarily re-opens the pack: FILE* state (position) is not
// thread-safe anyway, and the loader is single-threaded, but keeping the
// public const surface honest is cheaper than reasoning about it.
bool PackFile::ReadEntryConst(int index, void* out, size_t buflen) const
{
    PackFile& self = *const_cast<PackFile*>(this);
    return self.ReadEntry(index, out, buflen);
}

bool PackFile::ReadEntry(int index, void* out, size_t buflen)
{
    if (file == NULL || buflen != size_t(entries[index].length))
    {
        // %lu with 32-bit casts: WarpOS newlib mishandles %llu/%zu.
        fprintf(stderr, "pack: read %d failed (buflen %lu != entry len %lu)\n",
                index, (unsigned long)buflen, (unsigned long)entries[index].length);
        return false;
    }
    if (fseek(static_cast<FILE*>(file), long(entries[index].offset), SEEK_SET) != 0 ||
        fread(out, 1, buflen, static_cast<FILE*>(file)) != buflen)
    {
        fprintf(stderr, "pack: read %d at %lu failed (%s)\n",
                index, (unsigned long)entries[index].offset,
                ferror(static_cast<FILE*>(file)) ? "I/O error" : "short read");
        clearerr(static_cast<FILE*>(file));
        return false;
    }
    return true;
}

} // namespace openra_port
