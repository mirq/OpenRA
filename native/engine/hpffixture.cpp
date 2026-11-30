// engine/hpffixture.cpp -- see hpffixture.h; reference: native/tests/hpf/csharp (the real
// PathFinder.FindPathToTargetCell on atreides-01a at tick 0).
#include "hpffixture.h"

#include "simworld.h"

namespace openra_port {

bool WriteHpfFixture(SimWorld& world, FILE* queries, FILE* out)
{
    char line[4096];
    bool ok = true;
    while (fgets(line, sizeof(line), queries))
    {
        unsigned id;
        int tx, ty;
        char check;
        if (sscanf(line, "%u %*d,%*d %d,%d %c", &id, &tx, &ty, &check) != 4 || (check != 'I' && check != 'A'))
        {
            ok = false;
            continue;
        }
        CPos source;
        std::vector<CPos> path;
        if (!world.FindPath(id, CPos::Make(tx, ty, 0), check == 'I' ? BLOCK_IMMOVABLE : BLOCK_ALL, &source, &path))
        {
            ok = false;
            continue;
        }
        fprintf(out, "%u %d,%d %d,%d %c %u:", id, source.X(), source.Y(), tx, ty, check, (unsigned)path.size());
        for (size_t i = 0; i < path.size(); ++i)
            fprintf(out, " %d,%d", path[i].X(), path[i].Y());
        fputc('\n', out);
    }
    return ok;
}

} // namespace openra_port
