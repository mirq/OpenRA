// engine/blockfixture.cpp -- native side of the blocking parity fixture; must match
// native/tests/block/csharp/Program.cs (loop order and line format).
#include "blockfixture.h"
#include "blocking.h"

#include <stdio.h>

namespace openra_port {

bool WriteBlockFixture(FILE* f)
{
    fprintf(f, "enum None=%d Immovable=%d Stationary=%d All=%d\n", BLOCK_NONE, BLOCK_IMMOVABLE, BLOCK_STATIONARY, BLOCK_ALL);
    const uint64_t mask = 1; // owner "P0"
    for (int hasActor = 0; hasActor < 2; ++hasActor)
        for (int check = 0; check < 4; ++check)
            for (int immMine = 0; immMine < 2; ++immMine)
                for (int crushMine = 0; crushMine < 2; ++crushMine)
                    for (int flag = 0; flag < 64; ++flag)
                    {
                        CellCache cc = { immMine ? mask : 0u, uint8_t(flag), crushMine ? mask : 0u };
                        const BlockResult r = CanMoveFreelyInto(hasActor != 0, mask, cc, BlockedByActor(check));
                        fprintf(f, "block actor=%d check=%d immMine=%d crushMine=%d flag=%d = %s\n", hasActor, check, immMine,
                                crushMine, flag, r == BLOCK_FREE ? "free" : (r == BLOCK_BLOCKED ? "blocked" : "slow"));
                    }

    fprintf(f, "terrain-unreachable = blocked\n"); // MovementCostForCell short-circuit (cost array)
    return true;
}

} // namespace openra_port
