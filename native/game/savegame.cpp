// game/savegame.cpp -- replay-based save games (see the "save/load" block in game.h).
//
// The simulation is deterministic and replays order files bit-exactly (the C# parity gates), so a save
// is not a snapshot of the world but its history: the orders of the player (recorded as they are
// applied) up to the saved tick. Loading starts the mission, replays those orders through OrderFile
// and runs the sim uncapped (silent, with a progress bar) to the tick, then checks a state hash.
//
// File (text, PROGDIR:saves/<name>.orsave). Every header line starts with "#!", which OrderFile::Load
// skips, and "lobby <id> <value>" lines are the ones OrderFile::ReadLobbyOptions reads -- so a save
// file is also a valid `--replay` file:
//   #! openra-save 1            format version (a reader refuses any other number)
//   #! mission <map dir>        e.g. harkonnen-02b (the pack <map dir>.pack must be present)
//   #! skirmish 1               a skirmish game: the "skirmish map|slot|option|seed ..." lines (engine/skirmish.h) follow the header;
//                               loading = Game::StartSkirmish(that setup) + the orders, like a mission
//   #! title <text>             mission title (browser only)
//   #! tick <n>                 sim ticks run (Game::simTick_) when saved
//   #! hash <hi> <lo>           state hash at that tick, two hex words (SaveHash below)
//   #! player <name>            local player (browser / sanity check)
//   #! camera <x> <y>           camera position, pixels
//   #! date <secs>             FsNowSeconds (AmigaDOS epoch, local time)
//   #! difficulty <id>          browser only; the effective value is the lobby line
//   lobby <id> <value>          lobby options, in the order they were set
//   <issue tick> <actor|@player> <Verb> <args>   orders, OrderFile format (engine/orderfile.h)
//   #! orders <n>               number of order lines above
//   #! end                      complete-file marker (a half-written file has none)
// An order the UI applies at sim tick T is written with issue tick T-3: OrderFile applies it at
// OrderTick(T-3) == T, and (T-3 being the latest issue tick of its net frame) after the bot's orders of
// that frame, which is where the live SimTick applies the player's orders.
//
// Everything here is portable; files go through platform/files.h; big-endian: the file is text.
#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../audio/mixer.h"
#include "../engine/log.h"
#include "../platform/files.h"

namespace openra_port {

namespace {

const int kW = LiveScene::kViewW;
const int kH = LiveScene::kViewH;
const int kSaveVersion = 1;
const long kLoadBatch = 100;            // sim ticks per drawn frame while loading
const char* const kExt = ".orsave";

struct Header
{
    int version;
    char mission[40];
    char title[64];
    long tick;
    uint32_t hashHi, hashLo;
    bool hasHash;
    char player[32];
    int camX, camY;
    bool hasCamera;
    uint32_t date;
    char difficulty[16];
    long ordersDeclared;
    bool endSeen;
    bool skirmish;
    Header()
        : version(0), tick(0), hashHi(0), hashLo(0), hasHash(false), camX(0), camY(0), hasCamera(false), date(0),
          ordersDeclared(-1), endSeen(false), skirmish(false)
    {
        mission[0] = title[0] = player[0] = difficulty[0] = 0;
    }
};

bool ReadWholeFile(const char* path, std::string* out)
{
    FILE* f = fopen(path, "rb");
    if (!f)
        return false;
    char buf[2048];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        out->append(buf, n);
    fclose(f);
    return true;
}

void Copy(char* dst, size_t cap, const char* src)
{
    snprintf(dst, cap, "%s", src);
}

// "yyyy-mm-dd hh:mm" from seconds since 1978-01-01 (days-from-civil, Howard Hinnant's algorithm).
void FormatDate(uint32_t secs, char* out, size_t n)
{
    if (secs == 0)
    {
        Copy(out, n, "-");
        return;
    }
    const long days = long(secs / 86400u) + 2922 + 719468; // since 1970-01-01, shifted to 0000-03-01
    const long rem = long(secs % 86400u);
    const long era = days / 146097;
    const long doe = days - era * 146097;
    const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long mp = (5 * doy + 2) / 153;
    const long d = doy - (153 * mp + 2) / 5 + 1;
    const long m = mp < 10 ? mp + 3 : mp - 9;
    const long y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    snprintf(out, n, "%04ld-%02ld-%02ld %02ld:%02ld", y % 10000, m % 100, d % 100, rem / 3600 % 100, rem / 60 % 60);
}

void FormatGameTime(long tick, char* out, size_t n) // 25 ticks per second
{
    const long s = (tick < 0 ? 0 : tick > 99999999 ? 99999999 : tick) / 25;
    snprintf(out, n, "%ld:%02ld", s / 60, s % 60);
}

bool HexWord(const char* s, uint32_t* v)
{
    char* end = NULL;
    const unsigned long r = strtoul(s, &end, 16);
    if (end == s)
        return false;
    *v = uint32_t(r);
    return true;
}

// Parses a save file's text. orders (optional) receives the order lines (OrderFile lines, "\n" ended).
// False: not a save file at all (no "#! openra-save"); the version and completeness are the caller's checks.
bool ParseSave(const std::string& text, Header* h, std::string* orders, long* orderLines)
{
    bool first = true;
    long count = 0;
    if (orders)
        orders->clear();
    for (size_t pos = 0; pos < text.size();)
    {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos)
            eol = text.size();
        const std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (first)
        {
            first = false;
            int v = 0;
            if (sscanf(line.c_str(), "#! openra-save %d", &v) != 1)
                return false;
            h->version = v;
            continue;
        }
        if (line.compare(0, 3, "#! ") == 0)
        {
            const char* a = line.c_str() + 3;
            if (strncmp(a, "mission ", 8) == 0)
                Copy(h->mission, sizeof(h->mission), a + 8);
            else if (strncmp(a, "title ", 6) == 0)
                Copy(h->title, sizeof(h->title), a + 6);
            else if (strncmp(a, "tick ", 5) == 0)
                h->tick = atol(a + 5);
            else if (strncmp(a, "hash ", 5) == 0)
            {
                char w1[24] = "", w2[24] = "";
                h->hasHash = sscanf(a + 5, "%23s %23s", w1, w2) == 2 && HexWord(w1, &h->hashHi) && HexWord(w2, &h->hashLo);
            }
            else if (strncmp(a, "player ", 7) == 0)
                Copy(h->player, sizeof(h->player), a + 7);
            else if (strncmp(a, "camera ", 7) == 0)
                h->hasCamera = sscanf(a + 7, "%d %d", &h->camX, &h->camY) == 2;
            else if (strncmp(a, "date ", 5) == 0)
                h->date = uint32_t(strtoul(a + 5, NULL, 10));
            else if (strncmp(a, "difficulty ", 11) == 0)
                Copy(h->difficulty, sizeof(h->difficulty), a + 11);
            else if (strncmp(a, "skirmish ", 9) == 0)
                h->skirmish = atoi(a + 9) == 1;
            else if (strncmp(a, "orders ", 7) == 0)
                h->ordersDeclared = atol(a + 7);
            else if (strcmp(a, "end") == 0)
                h->endSeen = true;
            continue;
        }
        if (line.empty() || line[0] == '#' || line.compare(0, 6, "lobby ") == 0 || line.compare(0, 9, "skirmish ") == 0)
            continue;
        ++count;
        if (orders)
        {
            orders->append(line);
            orders->push_back('\n');
        }
    }
    if (orderLines)
        *orderLines = count;
    return !first;
}

// The file's check list for a "can this be loaded" answer; msg gets the reason.
bool Validate(const Header& h, long orderLines, char* msg, size_t n)
{
    if (h.version != kSaveVersion)
    {
        snprintf(msg, n, "Unsupported save format (version %d, this game reads %d)", h.version, kSaveVersion);
        return false;
    }
    if (!h.endSeen || h.ordersDeclared != orderLines || h.mission[0] == 0 || h.tick < 0)
    {
        Copy(msg, n, "The save file is damaged (incomplete)");
        return false;
    }
    return true;
}

// The actor as OrderFile names it: its map actor name, else "#<ActorID>" (created during the run).
std::string ActorToken(const SimWorld& w, int index)
{
    const SimWorld::Actor& a = w.Actors()[size_t(index)];
    bool safe = !a.name.empty() && a.name.size() < 40 && a.name[0] != '#' && a.name[0] != '@';
    for (size_t i = 0; safe && i < a.name.size(); ++i)
        safe = a.name[i] > ' ';
    if (safe && w.FindMapActor(a.name.c_str()) == index)
        return a.name;
    char buf[24];
    snprintf(buf, sizeof(buf), "#%lu", (unsigned long)a.id);
    return buf;
}

// FNV-1a over 32-bit words, 64 bit state kept as two words (no 64-bit printf on WarpOS).
struct Fnv
{
    uint64_t h;
    Fnv() : h(14695981039346656037ull) {}
    void Add(uint32_t v)
    {
        for (int i = 0; i < 4; ++i)
        {
            h ^= (v >> (8 * i)) & 0xff;
            h *= 1099511628211ull;
        }
    }
};

bool SafeStem(const char* name)
{
    if (!name[0] || strlen(name) > 40)
        return false;
    for (const char* p = name; *p; ++p)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == ' '))
            return false;
    return true;
}

// The characters a save name may contain (SafeStem's set): the text field refuses the others.
bool SaveNameChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ' ';
}

// The first 1.5 KB (the header) and the last 96 bytes (the "#! orders" / "#! end" lines) of a save,
// joined as one text for ParseSave. The order count cannot be checked from this: the caller passes
// the declared count as the count of lines (Header::ordersDeclared is set from the tail).
bool ReadHeadAndTail(const char* path, std::string* out, Header* h)
{
    FILE* f = fopen(path, "rb");
    if (!f)
        return false;
    char head[1536], tail[97];
    const size_t nh = fread(head, 1, sizeof(head), f);
    size_t nt = 0;
    if (nh == sizeof(head) && fseek(f, -96, SEEK_END) == 0)
        nt = fread(tail, 1, 96, f);
    fclose(f);
    out->assign(head, nh);
    if (nt)
    {
        // cut the head back to a whole line, then append the tail from its first whole line
        const size_t cut = out->rfind('\n');
        out->erase(cut == std::string::npos ? 0 : cut + 1);
        const char* t = (const char*)memchr(tail, '\n', nt);
        out->append(t ? t + 1 : tail + nt, t ? size_t(tail + nt - (t + 1)) : 0);
    }
    (void)h;
    return true;
}

struct ListCtx
{
    std::vector<std::string>* names;
};

void ListCb(const char* name, void* user)
{
    const size_t n = strlen(name), e = strlen(kExt);
    if (n > e && strcmp(name + n - e, kExt) == 0)
        static_cast<ListCtx*>(user)->names->push_back(std::string(name, n - e));
}

} // namespace

// ---------------------------------------------------------------- hash and paths

// The state a replay must reproduce: tick, the shared random generator (its draw count and last value),
// every actor's id / position / facing / hp / in-world flag and the players' cash and resources.
void Game::SaveHash(uint32_t* hi, uint32_t* lo) const
{
    Fnv f;
    f.Add(uint32_t(simTick_));
    if (world_)
    {
        f.Add(world_->SharedRandom().TotalCount);
        f.Add(uint32_t(world_->SharedRandom().Last));
        const std::vector<SimWorld::Actor>& actors = world_->Actors();
        f.Add(uint32_t(actors.size()));
        for (size_t i = 0; i < actors.size(); ++i)
        {
            const SimWorld::Actor& a = actors[i];
            f.Add(a.id);
            f.Add(a.inWorld ? 1u : 0u);
            f.Add(uint32_t(a.pos.x));
            f.Add(uint32_t(a.pos.y));
            f.Add(uint32_t(a.pos.z));
            f.Add(uint32_t(a.facing));
            f.Add(uint32_t(a.hp));
        }
        for (int p = 0; p < world_->PlayerCount(); ++p)
        {
            f.Add(uint32_t(world_->PlayerCash(p)));
            f.Add(uint32_t(world_->PlayerResources(p)));
        }
    }
    *hi = uint32_t(f.h >> 32);
    *lo = uint32_t(f.h);
}

std::string Game::SaveDir() const
{
    // beside the settings file (PROGDIR: on the Amiga, the working directory on the host)
    std::string dir(settingsPath_);
    const size_t cut = dir.find_last_of("/:");
    dir.erase(cut == std::string::npos ? 0 : cut + 1);
    return dir + "saves";
}

std::string Game::SavePath(const char* name) const
{
    std::string p = SaveDir() + "/" + name + kExt;
    return p;
}

void Game::SaveStartMission(int index)
{
    saveLog_.clear();
    saveMission_ = index;
    saveReplay_ = replayPath_; // a --replay run: its orders are part of the history (WriteSave)
}

void Game::SaveStartSkirmish()
{
    saveLog_.clear();
    saveMission_ = -1; // a skirmish: skSetup_ describes the game
    saveReplay_ = replayPath_;
}

// ---------------------------------------------------------------- recording

void Game::SaveRecordOrder(const PendingOrder& o)
{
    if (!world_)
        return;
    const std::vector<SimWorld::Actor>& actors = world_->Actors();
    const long k = o.tick >= 3 ? o.tick - 3 : 0;
    const int n = int(actors.size());
    char line[224];
    std::string subject, target;
    if (o.kind != ORDER_PRODUCE && o.kind != ORDER_PLACE && o.kind != ORDER_PURCHASE && o.kind != ORDER_POWER &&
        o.kind != ORDER_PAUSEPROD && o.kind != ORDER_CANCELPROD)
    {
        if (o.actor < 0 || o.actor >= n)
            return; // not applied either
        subject = ActorToken(*world_, o.actor);
    }
    const char* player = localPlayer_.c_str();
    switch (o.kind)
    {
        case ORDER_UNIT:
            if (o.target >= 0 && o.target < n)
                snprintf(line, sizeof(line), "%ld %s Attack %s\n", k, subject.c_str(), ActorToken(*world_, o.target).c_str());
            else if (o.target < 0)
                snprintf(line, sizeof(line), "%ld %s Move %d %d\n", k, subject.c_str(), int(o.cell.X()), int(o.cell.Y()));
            else
                return;
            break;
        case ORDER_RALLY:
            snprintf(line, sizeof(line), "%ld %s SetRallyPoint %d %d\n", k, subject.c_str(), int(o.cell.X()), int(o.cell.Y()));
            break;
        case ORDER_REPAIR:
            if (o.target < 0 || o.target >= n)
                return;
            snprintf(line, sizeof(line), "%ld %s Repair %s\n", k, subject.c_str(), ActorToken(*world_, o.target).c_str());
            break;
        case ORDER_DEPLOY:
            if (!world_->CanDeployTransform(o.actor))
                return; // SimTick does not send it either
            snprintf(line, sizeof(line), "%ld %s DeployTransform\n", k, subject.c_str());
            break;
        case ORDER_PRODUCE:
            snprintf(line, sizeof(line), "%ld @%s StartProduction %s %d\n", k, player, o.type.c_str(), o.target > 0 ? o.target : 1); // Shift: 5
            break;
        case ORDER_PURCHASE:
            snprintf(line, sizeof(line), "%ld @%s PurchaseOrder %s\n", k, player, o.type.c_str());
            break;
        case ORDER_PLACE:
            snprintf(line, sizeof(line), "%ld @%s PlaceBuilding %s %d %d\n", k, player, o.type.c_str(), int(o.cell.X()), int(o.cell.Y()));
            break;
        case ORDER_POWER:
            if (o.target == 1)
                snprintf(line, sizeof(line), "%ld @%s SupportPower %s %d %d\n", k, player, o.type.c_str(), int(o.cell.X()), int(o.cell.Y()));
            else
                snprintf(line, sizeof(line), "%ld @%s SupportPower %s\n", k, player, o.type.c_str());
            break;
        // package D (recorded by ExecuteChromeOrder when they apply; the OrderFile verbs make the same SimWorld calls)
        case ORDER_STOP:
            snprintf(line, sizeof(line), "%ld %s Stop\n", k, subject.c_str());
            break;
        case ORDER_ATTACKFROZEN:
        case ORDER_CAPTUREFROZEN:
            if (o.target < 0 || o.target >= n)
                return;
            snprintf(line, sizeof(line), "%ld %s %s %s\n", k, subject.c_str(),
                     o.kind == ORDER_CAPTUREFROZEN ? "CaptureFrozen" : o.type == "force" ? "ForceAttackFrozen" : "AttackFrozen",
                     ActorToken(*world_, o.target).c_str());
            break;
        case ORDER_SCATTER:
            snprintf(line, sizeof(line), "%ld %s Scatter\n", k, subject.c_str());
            break;
        case ORDER_GUARD:
        case ORDER_FORCEFIRE:
        case ORDER_CAPTURE:
            if (o.target < 0 || o.target >= n)
                return;
            snprintf(line, sizeof(line), "%ld %s %s %s\n", k, subject.c_str(),
                     o.kind == ORDER_GUARD ? "Guard" : o.kind == ORDER_FORCEFIRE ? "ForceAttack" : "CaptureActor",
                     ActorToken(*world_, o.target).c_str());
            break;
        case ORDER_ATTACKMOVE:
            snprintf(line, sizeof(line), "%ld %s AttackMove %d %d\n", k, subject.c_str(), int(o.cell.X()), int(o.cell.Y()));
            break;
        case ORDER_FORCEMOVE:
            snprintf(line, sizeof(line), "%ld %s Move %d %d\n", k, subject.c_str(), int(o.cell.X()), int(o.cell.Y()));
            break;
        case ORDER_SELL:
            snprintf(line, sizeof(line), "%ld %s Sell\n", k, subject.c_str());
            break;
        case ORDER_REPAIRBUILDING:
            snprintf(line, sizeof(line), "%ld %s RepairBuilding\n", k, subject.c_str());
            break;
        case ORDER_PRIMARY:
            snprintf(line, sizeof(line), "%ld %s PrimaryProducer\n", k, subject.c_str());
            break;
        // simgaps (engine/orderfile.cpp verbs; recorded by ExecuteChromeOrder when they apply)
        case ORDER_POWERDOWN:
            snprintf(line, sizeof(line), "%ld %s PowerDown\n", k, subject.c_str());
            break;
        case ORDER_STANCE:
        {
            static const char* const kStances[4] = { "HoldFire", "ReturnFire", "Defend", "AttackAnything" };
            if (o.target < 0 || o.target > 3)
                return;
            snprintf(line, sizeof(line), "%ld %s SetUnitStance %s\n", k, subject.c_str(), kStances[o.target]);
            break;
        }
        case ORDER_FORCEFIREGROUND:
            snprintf(line, sizeof(line), "%ld %s ForceAttackCell %d %d\n", k, subject.c_str(), int(o.cell.X()), int(o.cell.Y()));
            break;
        case ORDER_PAUSEPROD:
            snprintf(line, sizeof(line), "%ld @%s PauseProduction %s %d\n", k, player, o.type.c_str(), o.target != 0 ? 1 : 0);
            break;
        case ORDER_CANCELPROD:
            snprintf(line, sizeof(line), "%ld @%s CancelProduction %s %d\n", k, player, o.type.c_str(), o.target);
            break;
        default:
            LogLine("save: order kind %d is not recorded: a save made now will not reproduce it", o.kind);
            return;
    }
    saveLog_ += line;
}

// ---------------------------------------------------------------- writing

bool Game::WriteSave(const char* name, char* err, size_t errLen)
{
    if (!world_ || !mission_ || (saveMission_ < 0 && !skirmishGame_) || saveMission_ >= missionCount_)
    {
        Copy(err, errLen, "No mission is being played");
        return false;
    }
    if (!SafeStem(name))
    {
        Copy(err, errLen, "Invalid save name");
        return false;
    }
    // A skirmish save names the map as its "mission" and carries the setup's lines (FormatSkirmish) after the header.
    const bool sk = skirmishGame_ && saveMission_ < 0;
    char skTitle[64];
    snprintf(skTitle, sizeof(skTitle), "Skirmish: %.40s", skSetup_.map.c_str());
    static const Mission skMission = { NULL, 0, NULL, 0, NULL, 0, true };
    Mission m = sk ? skMission : missions_[saveMission_];
    if (sk)
    {
        m.dir = skSetup_.map.c_str();
        m.dirLen = int(skSetup_.map.size());
        m.title = skTitle;
        m.titleLen = int(strlen(skTitle));
    }
    uint32_t hi, lo;
    SaveHash(&hi, &lo);
    std::string out;
    char buf[256];
    out.reserve(4096 + saveLog_.size());
    snprintf(buf, sizeof(buf), "#! openra-save %d\n#! mission %.*s\n#! title %.*s\n#! tick %ld\n#! hash %08lx %08lx\n",
             kSaveVersion, m.dirLen, m.dir, m.titleLen, m.title, simTick_, (unsigned long)hi, (unsigned long)lo);
    out += buf;
    snprintf(buf, sizeof(buf), "#! player %s\n#! camera %d %d\n#! date %lu\n", localPlayer_.c_str(), camera_.x, camera_.y,
             (unsigned long)FsNowSeconds());
    out += buf;
    if (sk)
    {
        out += "#! skirmish 1\n";
        out += FormatSkirmish(skSetup_); // "skirmish ..." lines, ended by newlines
    }

    // lobby options: the last value of each id, in first-set order
    std::vector<std::pair<std::string, std::string> > lobby;
    for (size_t i = 0; i < world_->lobbyOverrides_.size(); ++i)
    {
        const std::pair<std::string, std::string>& kv = world_->lobbyOverrides_[i];
        size_t j = 0;
        while (j < lobby.size() && lobby[j].first != kv.first)
            ++j;
        if (j == lobby.size())
            lobby.push_back(kv);
        else
            lobby[j].second = kv.second;
    }
    for (size_t i = 0; i < lobby.size(); ++i)
        if (lobby[i].first == "difficulty")
        {
            snprintf(buf, sizeof(buf), "#! difficulty %.15s\n", lobby[i].second.c_str());
            out += buf;
        }
    for (size_t i = 0; i < lobby.size(); ++i)
        out += "lobby " + lobby[i].first + " " + lobby[i].second + "\n";

    long orders = 0;
    // 1. a --replay run's order file (issue ticks up to now); 2. the log (applied by the UI / the loaded save);
    // 3. the player's orders issued but not applied yet.
    if (!saveReplay_.empty())
    {
        std::string text;
        if (ReadWholeFile(saveReplay_.c_str(), &text))
            for (size_t pos = 0; pos < text.size();)
            {
                size_t eol = text.find('\n', pos);
                if (eol == std::string::npos)
                    eol = text.size();
                const std::string line = text.substr(pos, eol - pos);
                pos = eol + 1;
                long k;
                if (line.empty() || line[0] == '#' || line.compare(0, 6, "lobby ") == 0 || line.compare(0, 9, "skirmish ") == 0 ||
                    sscanf(line.c_str(), "%ld", &k) != 1)
                    continue;
                if (k <= simTick_)
                {
                    out += line;
                    out.push_back('\n');
                    ++orders;
                }
            }
    }
    out += saveLog_;
    for (size_t i = 0; i < saveLog_.size(); ++i)
        orders += saveLog_[i] == '\n';
    {
        const std::string before = saveLog_;
        std::string pending;
        saveLog_.clear();
        for (size_t i = 0; i < orders_.size(); ++i)
        {
            SaveRecordOrder(orders_[i]);
        }
        pending = saveLog_;
        saveLog_ = before;
        out += pending;
        for (size_t i = 0; i < pending.size(); ++i)
            orders += pending[i] == '\n';
    }
    snprintf(buf, sizeof(buf), "#! orders %ld\n#! end\n", orders);
    out += buf;

    // saves/ must exist; write a temporary file, then move it over the target (a failed write keeps the old save)
    const std::string dir = SaveDir();
    if (!FsMakeDir(dir.c_str()))
    {
        snprintf(err, errLen, "Cannot create the saves directory %.60s", dir.c_str());
        LogLine("save: %s", err);
        return false;
    }
    const std::string path = SavePath(name), tmp = SaveDir() + "/save.tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f)
    {
        Copy(err, errLen, "Cannot write the save file");
        LogLine("save: cannot open %s for writing", tmp.c_str());
        return false;
    }
    const bool wrote = fwrite(out.data(), 1, out.size(), f) == out.size();
    const bool closed = fclose(f) == 0;
    if (!wrote || !closed || !FsReplace(tmp.c_str(), path.c_str()))
    {
        FsDelete(tmp.c_str());
        Copy(err, errLen, "Writing the save file failed (disk full?)");
        LogLine("save: writing %s failed (wrote %d, closed %d)", path.c_str(), int(wrote), int(closed));
        return false;
    }
    LogLine("save: wrote %s: mission %.*s tick %ld, %ld orders, %u bytes, hash %08lx%08lx", path.c_str(), m.dirLen, m.dir,
            simTick_, orders, (unsigned)out.size(), (unsigned long)hi, (unsigned long)lo);
    return true;
}

// ---------------------------------------------------------------- listing

void Game::ScanSaves()
{
    saves_.clear();
    std::vector<std::string> names;
    ListCtx ctx = { &names };
    FsList(SaveDir().c_str(), ListCb, &ctx); // no directory yet = no saves
    for (size_t i = 0; i < names.size() && saves_.size() < 200; ++i)
    {
        SaveEntry e;
        memset(&e, 0, sizeof(e));
        Copy(e.name, sizeof(e.name), names[i].c_str());
        // The browser reads the header and the last bytes only (a long game's file holds thousands of
        // order lines; BeginLoad validates the whole file).
        std::string text;
        Header h;
        long lines = 0;
        if (!ReadHeadAndTail(SavePath(e.name).c_str(), &text, &h) || !ParseSave(text, &h, NULL, &lines))
            Copy(e.problem, sizeof(e.problem), "Not a save file");
        else if (Validate(h, h.ordersDeclared, e.problem, sizeof(e.problem)))
        {
            Copy(e.mission, sizeof(e.mission), h.mission);
            Copy(e.title, sizeof(e.title), h.title[0] ? h.title : h.mission);
            Copy(e.difficulty, sizeof(e.difficulty), h.difficulty);
            e.tick = h.tick;
            e.date = h.date;
            e.ok = false;
            for (int k = 0; k < missionCount_ && !h.skirmish; ++k)
                if (int(strlen(h.mission)) == missions_[k].dirLen && strncmp(h.mission, missions_[k].dir, size_t(missions_[k].dirLen)) == 0)
                    e.ok = missions_[k].available;
            if (h.skirmish) // the map's pack beside ui.pack
            {
                char pp[200];
                snprintf(pp, sizeof(pp), "%s%.40s.pack", dataDir_, h.mission);
                FILE* pf = fopen(pp, "rb");
                e.ok = pf != NULL;
                if (pf)
                    fclose(pf);
            }
            if (!e.ok)
                snprintf(e.problem, sizeof(e.problem), "Mission pack %.40s.pack not found", h.mission);
        }
        else
        {
            Copy(e.mission, sizeof(e.mission), h.mission);
            Copy(e.title, sizeof(e.title), h.title[0] ? h.title : "?");
            e.tick = h.tick;
            e.date = h.date;
        }
        saves_.push_back(e);
    }
    // newest first (insertion sort; the list is short)
    for (size_t i = 1; i < saves_.size(); ++i)
        for (size_t j = i; j > 0 && saves_[j].date > saves_[j - 1].date; --j)
        {
            const SaveEntry t = saves_[j];
            saves_[j] = saves_[j - 1];
            saves_[j - 1] = t;
        }
}

void Game::OpenSaveBrowser(bool saving)
{
    sbKind_ = saving ? 1 : 2;
    LogLine("save: %s dialog opened (%s)", saving ? "save" : "load", SaveDir().c_str());
    sbMode_ = 0;
    sbSel_ = 0;
    sbScroll_ = 0;
    sbMsg_[0] = 0;
    ScanSaves();
}

// ---------------------------------------------------------------- dialog

void Game::SaveBrowser(InputState& in, FrameBuffer& fb, bool saving)
{
    // While a question is open, the dialog under it sees no clicks.
    InputState idle = in;
    if (sbMode_ != 0)
    {
        for (int i = 0; i < MOUSE_COUNT; ++i)
            idle.mousePressed[i] = idle.mouseReleased[i] = idle.mouseDown[i] = false;
        for (int i = 0; i < KEY_COUNT; ++i)
            idle.keyPressed[i] = false;
    }
    InputState& u = sbMode_ != 0 ? idle : in;
    const int x = 70, y = 30, w = 500, h = 420;
    ui_.Panel(fb, "dialog", x, y, w, h);
    ui_.Text(fb, FONT_BOLD, saving ? ui_.Str("label-save-game-title", "Save Game") : ui_.Str("label-load-game-title", "Load Game"),
             x, y + 15, COLOUR_WHITE, ALIGN_CENTER, w);

    const int rowH = 24, visible = 8, lx = x + 15, ly = y + 45, lw = w - 30, lh = visible * rowH + 8;
    ui_.Panel(fb, "button-pressed", lx, ly, lw, lh);
    const int count = int(saves_.size());
    if (u.keyPressed[KEY_DOWN] && sbSel_ + 1 < count)
        ++sbSel_;
    if (u.keyPressed[KEY_UP] && sbSel_ > 0)
        --sbSel_;
    if (sbSel_ < sbScroll_)
        sbScroll_ = sbSel_;
    if (sbSel_ >= sbScroll_ + visible)
        sbScroll_ = sbSel_ - visible + 1;
    if (count == 0)
        ui_.Text(fb, FONT_REGULAR, "No saved games", lx, ly + lh / 2 - 8, COLOUR_GREY, ALIGN_CENTER, lw);
    for (int i = sbScroll_; i < count && i < sbScroll_ + visible; ++i)
    {
        const SaveEntry& e = saves_[size_t(i)];
        const int ry = ly + 4 + (i - sbScroll_) * rowH;
        char tm[24], dt[32];
        FormatGameTime(e.tick, tm, sizeof(tm));
        FormatDate(e.date, dt, sizeof(dt));
        if (ui_.Row(fb, u, e.name, lx + 4, ry, lw - 8, rowH, i == sbSel_, true))
        {
            sbSel_ = i;
            sbMsg_[0] = 0;
        }
        const UiColour c = e.ok ? COLOUR_WHITE : COLOUR_GREY;
        ui_.Text(fb, FONT_SMALL, e.title, lx + 150, ry + 5, c);
        ui_.Text(fb, FONT_SMALL, tm, lx + lw - 175, ry + 5, c, ALIGN_RIGHT, 40);
        ui_.Text(fb, FONT_SMALL, dt, lx + lw - 16 - 120, ry + 5, c, ALIGN_RIGHT, 120);
    }
    if (count > visible)
        ui_.Text(fb, FONT_TINY, "Up/Down: scroll", lx, ly + lh + 3, COLOUR_GREY);

    // The selection's details, then the message.
    const int dy = ly + lh + 22;
    if (sbSel_ < count)
    {
        const SaveEntry& e = saves_[size_t(sbSel_)];
        char line[200], tm[24];
        FormatGameTime(e.tick, tm, sizeof(tm));
        if (e.ok)
            snprintf(line, sizeof(line), "%s   Game time %s   Difficulty %s", e.title, tm, e.difficulty[0] ? e.difficulty : "?");
        else
            snprintf(line, sizeof(line), "%s", e.problem);
        ui_.Text(fb, FONT_SMALL, line, lx, dy, e.ok ? COLOUR_WHITE : COLOUR_RED);
    }
    if (sbMsg_[0])
        ui_.Text(fb, FONT_SMALL, sbMsg_, lx, dy + 20, COLOUR_YELLOW);

    // Buttons.
    const int by = y + h - 50, bw = 105, gap = 10;
    const bool have = sbSel_ < count;
    int bx = x + 15;
    bool doNew = false, doOverwrite = false, doLoad = false, doDelete = false, doCancel = false;
    if (saving)
    {
        doNew = ui_.Button(fb, u, ui_.Str("button-save-game-new", "New Save"), bx, by, bw, 30, true, true);
        bx += bw + gap;
        doOverwrite = ui_.Button(fb, u, ui_.Str("button-save-game-overwrite", "Overwrite"), bx, by, bw, 30, have && saves_[size_t(sbSel_)].ok);
        bx += bw + gap;
    }
    else
    {
        doLoad = ui_.Button(fb, u, ui_.Str("button-load-game-load", "Load"), bx, by, bw, 30, have && saves_[size_t(sbSel_)].ok, true);
        bx += bw + gap;
    }
    doDelete = ui_.Button(fb, u, ui_.Str("button-save-game-delete", "Delete"), bx, by, bw, 30, have);
    doCancel = ui_.Button(fb, u, ui_.Str("button-back", "Back"), x + w - 15 - bw, by, bw, 30);
    if (sbMode_ == 0 && in.keyPressed[KEY_ESCAPE])
        doCancel = true;

    if (sbMode_ == 0)
    {
        if (doCancel)
            sbKind_ = 0;
        if (doNew)
        {
            // gaps-ui: "New Save" asks for the name (a text field), prefilled with the first free "<mission>-NN"
            int n = 1;
            for (;; ++n)
            {
                if (saveMission_ < 0)
                    snprintf(sbName_, sizeof(sbName_), "%.30s-%02d", skSetup_.map.c_str(), n);
                else
                    snprintf(sbName_, sizeof(sbName_), "%.*s-%02d", missions_[saveMission_].dirLen, missions_[saveMission_].dir, n);
                bool used = false;
                for (size_t i = 0; i < saves_.size(); ++i)
                    used = used || strcmp(saves_[i].name, sbName_) == 0;
                if (!used || n > 99)
                    break;
            }
            sbMsg_[0] = 0;
            sbMode_ = 3;
        }
        if (doOverwrite)
            sbMode_ = 1;
        if (doDelete)
            sbMode_ = 2;
        if (doLoad && have)
        {
            const std::string name = saves_[size_t(sbSel_)].name;
            sbKind_ = 0;
            if (!BeginLoad(name.c_str(), fb))
            {
                sbKind_ = 2;
                ScanSaves();
            }
        }
        return;
    }

    if (sbMode_ == 3)
    {
        // The name of a new save: TextField (typed characters, Backspace), Return / Save writes it, Esc / Cancel goes back.
        const int qw = 380, qh = 170, qx = (kW - qw) / 2, qy = (kH - qh) / 2;
        ui_.Panel(fb, "dialog", qx, qy, qw, qh);
        ui_.Text(fb, FONT_REGULAR, "Name of the save", qx, qy + 20, COLOUR_WHITE, ALIGN_CENTER, qw);
        const bool ret = ui_.TextField(fb, in, sbName_, 41, qx + 20, qy + 50, qw - 40, 28, SaveNameChar, ((sbCaret_++ / 25) & 1) == 0,
                                       sbName_[0] && !SafeStem(sbName_));
        const bool valid = SafeStem(sbName_);
        bool exists = false;
        for (size_t i = 0; i < saves_.size(); ++i)
            exists = exists || strcmp(saves_[i].name, sbName_) == 0;
        ui_.Text(fb, FONT_SMALL, exists ? "A save with that name exists (use Overwrite)" : !valid ? "Letters, digits, - _ and spaces" : "",
                 qx, qy + 84, exists || !valid ? COLOUR_YELLOW : COLOUR_GREY, ALIGN_CENTER, qw);
        const bool save = ui_.Button(fb, in, "Save", qx + 30, qy + qh - 50, 110, 30, valid && !exists, true);
        const bool cancel = ui_.Button(fb, in, ui_.Str("button-back", "Back"), qx + qw - 140, qy + qh - 50, 110, 30);
        if (cancel || in.keyPressed[KEY_ESCAPE])
            sbMode_ = 0;
        else if (save || (ret && valid && !exists))
        {
            char err[100];
            if (WriteSave(sbName_, err, sizeof(err)))
            {
                ScanSaves();
                snprintf(sbMsg_, sizeof(sbMsg_), "Saved as %s", sbName_);
                for (size_t i = 0; i < saves_.size(); ++i)
                    if (strcmp(saves_[i].name, sbName_) == 0)
                        sbSel_ = int(i);
            }
            else
                Copy(sbMsg_, sizeof(sbMsg_), err);
            sbMode_ = 0;
        }
        return;
    }

    // A question: overwrite (save dialog) or delete.
    const int qw = 320, qh = 130, qx = (kW - qw) / 2, qy = (kH - qh) / 2;
    ui_.Panel(fb, "dialog", qx, qy, qw, qh);
    char q[120];
    const char* nm = have ? saves_[size_t(sbSel_)].name : "";
    snprintf(q, sizeof(q), sbMode_ == 1 ? "Overwrite the save '%s'?" : "Delete the save '%s'?", nm);
    ui_.Text(fb, FONT_REGULAR, q, qx, qy + 25, COLOUR_WHITE, ALIGN_CENTER, qw);
    const bool yes = ui_.Button(fb, in, ui_.Str("button-confirm-yes", "Yes"), qx + 40, qy + qh - 50, 100, 30, true, true);
    const bool no = ui_.Button(fb, in, ui_.Str("button-confirm-no", "No"), qx + qw - 140, qy + qh - 50, 100, 30) ||
                    in.keyPressed[KEY_ESCAPE];
    if (no)
        sbMode_ = 0;
    else if (yes && have)
    {
        const std::string name = nm;
        if (sbMode_ == 1)
        {
            char err[100];
            if (WriteSave(name.c_str(), err, sizeof(err)))
                snprintf(sbMsg_, sizeof(sbMsg_), "Saved as %s", name.c_str());
            else
                Copy(sbMsg_, sizeof(sbMsg_), err);
        }
        else
        {
            snprintf(sbMsg_, sizeof(sbMsg_), FsDelete(SavePath(name.c_str()).c_str()) ? "Deleted %s" : "Could not delete %s", name.c_str());
            LogLine("save: delete %s", name.c_str());
        }
        sbMode_ = 0;
        ScanSaves();
        for (size_t i = 0; i < saves_.size(); ++i)
            if (sbMode_ == 0 && name == saves_[i].name)
                sbSel_ = int(i);
        if (sbSel_ >= int(saves_.size()))
            sbSel_ = saves_.empty() ? 0 : int(saves_.size()) - 1;
    }
}

// ---------------------------------------------------------------- loading

bool Game::LoadSaveByName(const char* name, FrameBuffer& fb)
{
    return BeginLoad(name, fb);
}

bool Game::BeginLoad(const char* fileName, FrameBuffer& fb)
{
    const bool isPath = strchr(fileName, '/') != NULL || strchr(fileName, ':') != NULL;
    const std::string path = isPath ? std::string(fileName) : SavePath(fileName);
    std::string text, orders;
    Header h;
    long lines = 0;
    char msg[120];
    if (!ReadWholeFile(path.c_str(), &text) || !ParseSave(text, &h, &orders, &lines))
        Copy(msg, sizeof(msg), "Cannot read the save file");
    else if (Validate(h, lines, msg, sizeof(msg)))
    {
        int idx = -1;
        for (int k = 0; k < missionCount_ && !h.skirmish; ++k)
            if (int(strlen(h.mission)) == missions_[k].dirLen && strncmp(h.mission, missions_[k].dir, size_t(missions_[k].dirLen)) == 0)
                idx = k;
        SkirmishSetup skSetup;
        if (h.skirmish && !OrderFile::ReadSkirmish(path.c_str(), &skSetup))
            Copy(msg, sizeof(msg), "The save has no skirmish setup");
        else if (!h.skirmish && (idx < 0 || !missions_[idx].available))
            snprintf(msg, sizeof(msg), "Mission pack %.40s.pack not found", h.mission);
        else if (path.size() >= sizeof(replayPath_))
            Copy(msg, sizeof(msg), "Save path too long");
        else
        {
            // Start the mission as a replay of the save file: its lobby lines and its orders.
            char keep[sizeof(replayPath_)];
            memcpy(keep, replayPath_, sizeof(keep));
            snprintf(replayPath_, sizeof(replayPath_), "%s", path.c_str());
            if (!h.skirmish)
                selected_ = idx;
            const bool started = h.skirmish ? StartSkirmish(skSetup, fb) : StartMission(idx, fb);
            skirmishGame_ = started && h.skirmish; // StartMission clears it; the lobby's SkStart sets it for new games
            skOverHidden_ = false;
            memcpy(replayPath_, keep, sizeof(replayPath_));
            if (!started)
            {
                snprintf(msg, sizeof(msg), "%.100s", status_[0] ? status_ : "The mission could not be started");
            }
            else
            {
                if (h.player[0] && localPlayer_ != h.player)
                    LogLine("save: warning: local player is %s, the save says %s", localPlayer_.c_str(), h.player);
                loadTarget_ = h.tick;
                loadHasHash_ = h.hasHash;
                loadHashHi_ = h.hashHi;
                loadHashLo_ = h.hashLo;
                loadHasCamera_ = h.hasCamera;
                loadCamX_ = h.camX;
                loadCamY_ = h.camY;
                loadOrders_ = orders;
                loadWarn_[0] = 0;
                loadStartSecs_ = FsNowSeconds();
                Copy(loadName_, sizeof(loadName_), strrchr(fileName, '/') ? strrchr(fileName, '/') + 1 : fileName);
                loadVolume_ = sounds_.Volume();
                sounds_.SetVolume(AUDIO_VOLUME_MIN); // the fast-forward is silent
                screen_ = PAUSE;                      // SimTick stands still until LoadFrame steps it
                sbKind_ = 0;
                LogLine("save: loading %s: mission %s to tick %ld (%ld orders)", path.c_str(), h.mission, h.tick, lines);
                if (loadTarget_ == 0)
                    FinishLoad();
                return true;
            }
        }
    }
    LogLine("save: cannot load %s: %s", path.c_str(), msg);
    Copy(sbMsg_, sizeof(sbMsg_), msg);
    return false;
}

void Game::FinishLoad()
{
    uint32_t hi, lo;
    SaveHash(&hi, &lo);
    const uint32_t secs = FsNowSeconds() - loadStartSecs_;
    sounds_.SetVolume(loadVolume_);
    if (loadHasHash_ && (hi != loadHashHi_ || lo != loadHashLo_))
    {
        snprintf(loadWarn_, sizeof(loadWarn_), "The game does not match the save (state check failed).");
        LogLine("save: WARNING: %s tick %ld hash %08lx%08lx, saved %08lx%08lx: continuing", loadName_, simTick_, (unsigned long)hi,
                (unsigned long)lo, (unsigned long)loadHashHi_, (unsigned long)loadHashLo_);
    }
    else
        LogLine("save: loaded %s: tick %ld in %lu s, hash %s (%08lx%08lx)", loadName_, simTick_, (unsigned long)secs,
                loadHasHash_ ? "ok" : "not saved", (unsigned long)hi, (unsigned long)lo);
    saveLog_ = loadOrders_; // the next save starts from this history
    saveReplay_.clear();
    orders_.clear();
    if (loadHasCamera_ && mission_)
    {
        const int maxX = mission_->WorldW() - kMapViewW, maxY = mission_->WorldH() - kH;
        camera_.x = loadCamX_ < 0 ? 0 : loadCamX_ > maxX ? maxX : loadCamX_;
        camera_.y = loadCamY_ < 0 ? 0 : loadCamY_ > maxY ? maxY : loadCamY_;
    }
    if (localIndex_ >= 0 && world_)
        displayCash_ = world_->PlayerCash(localIndex_) + world_->PlayerResources(localIndex_);
    if (!loadWarn_[0])
    {
        loadTarget_ = -1;
        screen_ = PLAYING;
    }
    // else: LoadFrame shows the warning and hands over on Continue
}

void Game::LoadFrame(InputState& in, FrameBuffer& fb, uint32_t frame)
{
    background_.DrawFrame(fb, frame);
    const bool done = simTick_ >= loadTarget_;
    if (!done)
    {
        if (in.keyPressed[KEY_ESCAPE])
        {
            sounds_.SetVolume(loadVolume_);
            LogLine("save: load cancelled at tick %ld of %ld", simTick_, loadTarget_);
            loadTarget_ = -1;
            screen_ = SINGLEPLAYER;
            return;
        }
        for (long i = 0; i < kLoadBatch && simTick_ < loadTarget_; ++i)
        {
            const long before = simTick_;
            screen_ = PLAYING;
            SimTick();
            screen_ = PAUSE;
            if (simTick_ == before) // the sim does not advance (a fatal script error): give up
            {
                sounds_.SetVolume(loadVolume_);
                snprintf(sbMsg_, sizeof(sbMsg_), "The save could not be replayed (mission script stopped at tick %ld)", before);
                LogLine("save: %s", sbMsg_);
                loadTarget_ = -1;
                screen_ = SINGLEPLAYER;
                sbKind_ = 2;
                ScanSaves();
                return;
            }
        }
        if (simTick_ >= loadTarget_)
            FinishLoad();
        if (loadTarget_ < 0)
            return; // handed over to the game
    }
    // The dialog: progress while replaying, the warning afterwards.
    const int w = 340, h = loadTarget_ >= 0 && simTick_ >= loadTarget_ ? 150 : 110, x = (kW - w) / 2, y = (kH - h) / 2;
    ui_.Panel(fb, "dialog", x, y, w, h);
    if (loadTarget_ >= 0 && simTick_ >= loadTarget_ && loadWarn_[0])
    {
        ui_.Text(fb, FONT_BOLD, "Game loaded", x, y + 14, COLOUR_YELLOW, ALIGN_CENTER, w);
        ui_.WrappedText(fb, FONT_SMALL, loadWarn_, x + 16, y + 44, w - 32, COLOUR_WHITE, 0, kH);
        if (ui_.Button(fb, in, "Continue", x + (w - 140) / 2, y + h - 45, 140, 30, true, true) || in.keyPressed[KEY_RETURN])
        {
            loadWarn_[0] = 0;
            loadTarget_ = -1;
            screen_ = PLAYING;
        }
    }
    else if (loadTarget_ >= 0)
    {
        ui_.Text(fb, FONT_BOLD, "Loading game...", x, y + 14, COLOUR_WHITE, ALIGN_CENTER, w);
        const int bx = x + 20, bw = w - 40, by = y + 52, bh = 14;
        const long pct = loadTarget_ > 0 ? simTick_ * 100 / loadTarget_ : 100;
        const uint8_t white = ui_.Colour(COLOUR_WHITE), grey = ui_.Colour(COLOUR_GREY), black = ui_.Colour(COLOUR_BLACK);
        const int fill = int(bw * (loadTarget_ > 0 ? simTick_ : 0) / (loadTarget_ > 0 ? loadTarget_ : 1));
        for (int yy = by; yy < by + bh; ++yy)
            for (int xx = bx; xx < bx + bw; ++xx)
            {
                const bool edge = yy == by || yy == by + bh - 1 || xx == bx || xx == bx + bw - 1;
                fb.pixels[size_t(yy) * size_t(fb.width) + size_t(xx)] = edge ? grey : xx - bx < fill ? white : black;
            }
        char line[64];
        snprintf(line, sizeof(line), "%ld%%  (tick %ld of %ld)", pct, simTick_, loadTarget_);
        ui_.Text(fb, FONT_SMALL, line, x, by + bh + 8, COLOUR_GREY, ALIGN_CENTER, w);
    }
    if (in.mouseSeen)
        background_.Cursors().Draw(fb, int(CURSOR_DEFAULT), frame / 2, in.mouseX, in.mouseY);
}

} // namespace openra_port
