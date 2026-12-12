// engine/skirmish.cpp -- the text form of a SkirmishSetup (engine/skirmish.h), used by order files, save games and replays.
//   skirmish map <map dir>
//   skirmish seed <n>
//   skirmish option <id> <value>
//   skirmish slot <index> <spawn> human|<bot type> <faction> <colour RRGGBB> <team>
// <index> is the slot's position in SkirmishSetup::slots (the setup holds the open slots only, in order; slot i plays as the
// map's i-th playable player). Parsing is bounded: tokens longer than a field are rejected, no allocation per token.
#include "skirmish.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace openra_port {

namespace {

// Splits `line` into at most `max` whitespace-separated tokens (copied, NUL-terminated, each < 64 chars).
int Split(const char* line, char tok[][64], int max)
{
    int n = 0;
    const char* p = line;
    while (*p && n < max)
    {
        while (*p == ' ' || *p == '\t')
            ++p;
        if (*p == 0 || *p == '\r' || *p == '\n')
            break;
        int len = 0;
        while (p[len] && p[len] != ' ' && p[len] != '\t' && p[len] != '\r' && p[len] != '\n')
            ++len;
        if (len >= 64)
            return -1;
        memcpy(tok[n], p, size_t(len));
        tok[n][len] = 0;
        ++n;
        p += len;
    }
    return n;
}

bool ParseInt(const char* s, int* out)
{
    char* end = NULL;
    const long v = strtol(s, &end, 10);
    if (end == s || *end != 0)
        return false;
    *out = int(v);
    return true;
}

} // namespace

bool ParseSkirmishLine(const char* line, SkirmishSetup* setup)
{
    char tok[8][64];
    const int n = Split(line, tok, 8);
    if (n < 3 || strcmp(tok[0], "skirmish") != 0)
        return false;
    if (strcmp(tok[1], "map") == 0 && n == 3)
    {
        setup->map = tok[2];
        return true;
    }
    if (strcmp(tok[1], "seed") == 0 && n == 3)
        return ParseInt(tok[2], &setup->seed);
    if (strcmp(tok[1], "option") == 0 && n == 4)
    {
        for (size_t i = 0; i < setup->options.size(); ++i) // a later line overrides
            if (setup->options[i].first == tok[2])
            {
                setup->options[i].second = tok[3];
                return true;
            }
        setup->options.push_back(std::make_pair(std::string(tok[2]), std::string(tok[3])));
        return true;
    }
    if (strcmp(tok[1], "slot") == 0 && n == 8)
    {
        int index = 0, spawn = 0, team = 0;
        if (!ParseInt(tok[2], &index) || index < 0 || index > 31 || !ParseInt(tok[3], &spawn) || spawn < 0 || !ParseInt(tok[7], &team) ||
            team < 0)
            return false;
        char* end = NULL;
        const unsigned long colour = strtoul(tok[6], &end, 16);
        if (end == tok[6] || *end != 0 || colour > 0xFFFFFFul)
            return false;
        SkirmishSlot s;
        s.spawn = spawn;
        s.bot = strcmp(tok[4], "human") == 0 ? "" : tok[4];
        s.faction = tok[5];
        s.colour = unsigned(colour);
        s.team = team;
        if (size_t(index) >= setup->slots.size())
            setup->slots.resize(size_t(index) + 1, s); // lines come in index order; a gap repeats the slot (rejected later)
        setup->slots[size_t(index)] = s;
        return true;
    }
    return false;
}

std::string FormatSkirmish(const SkirmishSetup& setup)
{
    std::string out;
    char buf[160];
    out += "skirmish map " + setup.map + "\n";
    snprintf(buf, sizeof(buf), "skirmish seed %d\n", setup.seed);
    out += buf;
    for (size_t i = 0; i < setup.options.size(); ++i)
        out += "skirmish option " + setup.options[i].first + " " + setup.options[i].second + "\n";
    for (size_t i = 0; i < setup.slots.size(); ++i)
    {
        const SkirmishSlot& s = setup.slots[i];
        snprintf(buf, sizeof(buf), "skirmish slot %d %d %s %s %06X %d\n", int(i), s.spawn, s.bot.empty() ? "human" : s.bot.c_str(),
                 s.faction.c_str(), s.colour & 0xFFFFFFu, s.team);
        out += buf;
    }
    return out;
}

} // namespace openra_port
