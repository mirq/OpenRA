// engine/mathfixture.cpp -- native side of the M4 integer-math parity fixture.
// Enumeration and line format MUST match native/tests/math/csharp/Program.cs.
#include "mathfixture.h"
#include "wmath.h"
#include "prioqueue.h"

#include <stdio.h>

namespace openra_port {

namespace {

const int32_t kCoords[] = { -3000, -1000, -167, -5, -1, 0, 1, 5, 167, 1000, 3000 };
const int kCoordCount = 11;
const int32_t kBigCoords[] = { 1 << 30, -(1 << 30), 2000000000, -2000000000 };
const int32_t kLerpAngles[] = { 0, 100, 500, 900, 1023 };

void Arctan(FILE* f, int32_t y, int32_t x)
{
    fprintf(f, "arctan %d %d = %d\n", y, x, WAngle::ArcTan(y, x).angle);
}

// WarpOS newlib's printf mis-handles %llu (measured 2026-11-23: it consumes only
// 32 bits, so arguments shift). Format 64-bit values by hand.
void U64ToStr(uint64_t v, char* out)
{
    char tmp[24];
    int n = 0;
    do
    {
        tmp[n++] = char('0' + int(v % 10));
        v /= 10;
    } while (v != 0);
    for (int i = 0; i < n; ++i)
        out[i] = tmp[n - 1 - i];
    out[n] = '\0';
}

void ISqrtLine(FILE* f, uint64_t n)
{
    char a[24], b[24];
    U64ToStr(n, a);
    U64ToStr(ISqrt64(n), b);
    fprintf(f, "isqrt %s = %s\n", a, b);
}

// Same LCG as the C# fixture: 31-bit, glibc constants.
uint32_t g_lcg;

uint32_t NextRand()
{
    g_lcg = (g_lcg * 1103515245u + 12345u) & 0x7FFFFFFFu;
    return g_lcg >> 8;
}

} // namespace

bool WriteMathFixture(FILE* f)
{
    for (int32_t a = -1030; a <= 2100; ++a)
    {
        const WAngle wa = WAngle::Make(a);
        fprintf(f, "sin %d = %d\n", a, wa.Sin());
        fprintf(f, "cos %d = %d\n", a, wa.Cos());
        fprintf(f, "tan %d = %d\n", a, wa.Tan());
    }

    for (int32_t d = -1024; d <= 1024; ++d)
    {
        bool ok = false;
        const int32_t s = WAngle::ArcSin(d, &ok).angle;
        const int32_t c = WAngle::ArcCos(d, &ok).angle;
        if (!ok)
            return false;
        fprintf(f, "arcsin %d = %d\n", d, s);
        fprintf(f, "arccos %d = %d\n", d, c);
    }

    for (int yi = 0; yi < kCoordCount; ++yi)
        for (int xi = 0; xi < kCoordCount; ++xi)
            Arctan(f, kCoords[yi], kCoords[xi]);

    for (int yi = 0; yi < 4; ++yi)
        for (int xi = 0; xi < kCoordCount; ++xi)
        {
            Arctan(f, kBigCoords[yi], kCoords[xi]);
            Arctan(f, kCoords[xi], kBigCoords[yi]);
        }

    for (int32_t a = 0; a < 1024; ++a)
    {
        const WAngle wa = WAngle::Make(a);
        Arctan(f, wa.Sin() * 7, wa.Cos() * 7);
    }

    for (int ai = 0; ai < 5; ++ai)
        for (int bi = 0; bi < 5; ++bi)
        {
            const int32_t a = kLerpAngles[ai], b = kLerpAngles[bi];
            fprintf(f, "lerp %d %d 1 3 = %d\n", a, b, WAngle::Lerp(WAngle::Make(a), WAngle::Make(b), 1, 3).angle);
            fprintf(f, "lerp %d %d 2 3 = %d\n", a, b, WAngle::Lerp(WAngle::Make(a), WAngle::Make(b), 2, 3).angle);
            fprintf(f, "lerp %d %d 7 10 = %d\n", a, b, WAngle::Lerp(WAngle::Make(a), WAngle::Make(b), 7, 10).angle);
        }

    for (uint64_t n = 0; n <= 2000; ++n)
        ISqrtLine(f, n);

    for (int p = 11; p < 63; ++p)
    {
        const uint64_t v = uint64_t(1) << p;
        ISqrtLine(f, v - 1);
        ISqrtLine(f, v);
        ISqrtLine(f, v + 1);
        ISqrtLine(f, v * 3 / 2);
    }
    ISqrtLine(f, ~uint64_t(0));

    const int32_t zs[] = { -300, 0, 77 };
    for (int xi = 0; xi < kCoordCount; ++xi)
        for (int yi = 0; yi < kCoordCount; ++yi)
            for (int zi = 0; zi < 3; ++zi)
            {
                const WVec v = WVec::Make(kCoords[xi], kCoords[yi], zs[zi]);
                fprintf(f, "wvec %d %d %d len=%d hlen=%d vlen=%d yaw=%d\n", v.x, v.y, v.z,
                        v.Length(), v.HorizontalLength(), v.VerticalLength(), v.Yaw().angle);
            }

    const WVec a0 = WVec::Make(0, 0, 0);
    const WVec b0 = WVec::Make(1024, -2048, 512);
    const int32_t lm[][2] = { {0, 4}, {1, 4}, {1, 3}, {2, 3}, {3, 4}, {4, 4}, {7, 10} };
    for (int i = 0; i < 7; ++i)
    {
        const WVec r = WVec::Lerp(a0, b0, lm[i][0], lm[i][1]);
        fprintf(f, "wveclerp %d %d = %d %d %d\n", lm[i][0], lm[i][1], r.x, r.y, r.z);
    }
    // ---- M4 slice 2: WDist, WPos, CVec, CPos, cell<->world ----
    const int32_t dc[] = { -5, 0, 1, 7, 100, 2000000 };
    for (int i = 0; i < 6; ++i)
    {
        const WDist d = WDist::FromCells(dc[i]);
        char sq[24];
        // LengthSquared is 64-bit: no %llu on WarpOS.
        const int64_t s = d.LengthSquared();
        if (s < 0) { sq[0] = '-'; U64ToStr(uint64_t(-s), sq + 1); }
        else U64ToStr(uint64_t(s), sq);
        fprintf(f, "wdist %d len=%d sq=%s\n", dc[i], d.length, sq);
    }

    const int32_t pv[] = { -100000, -1025, -1, 0, 1, 511, 1024, 123456 };
    for (int xi = 0; xi < 8; ++xi)
        for (int yi = 0; yi < 8; ++yi)
        {
            const int32_t x = pv[xi], y = pv[yi];
            const WPos p = WPos::Make(x, y, x - y);
            const WVec v = WVec::Make(y, -x, 300);
            const WPos s = WPos::Add(p, v);
            const WPos t = WPos::Sub(p, v);
            const WVec df = WPos::Diff(p, WPos::Make(y, x, 5));
            fprintf(f, "wpos %d %d add=%d,%d,%d sub=%d,%d,%d diff=%d,%d,%d\n", x, y,
                    s.x, s.y, s.z, t.x, t.y, t.z, df.x, df.y, df.z);
        }

    const WPos pa = WPos::Make(1000, -2000, 3000);
    const WPos pb = WPos::Make(2147483000, 5000, -7);
    const WPos pc = WPos::Make(-5, 6000000, 123);
    const int32_t lmul[] = { 0, 1, 2, 999999, 7, 1000000000 };
    const int32_t ldiv[] = { 5, 3, 3, 1000000, 10, 3 };
    for (int i = 0; i < 6; ++i)
    {
        const char* names[] = { "ab", "ac", "ca" };
        const WPos* from[] = { &pa, &pa, &pc };
        const WPos* to[] = { &pb, &pc, &pa };
        for (int k = 0; k < 3; ++k)
        {
            const WPos r = WPos::Lerp(*from[k], *to[k], lmul[i], ldiv[i]);
            fprintf(f, "wposlerp %s %d %d = %d,%d,%d\n", names[k], lmul[i], ldiv[i], r.x, r.y, r.z);
        }
    }

    const int32_t cv[] = { -2048, -100, -1, 0, 1, 5, 100, 2047, 4101 };
    const int32_t lay[] = { 0, 1, 255 };
    for (int xi = 0; xi < 9; ++xi)
        for (int yi = 0; yi < 9; ++yi)
            for (int li = 0; li < 3; ++li)
            {
                const CPos c = CPos::Make(cv[xi], cv[yi], uint8_t(lay[li]));
                const CPos sh = c + CVec::Make(3, -7);
                const CPos bk = c - CVec::Make(3, -7);
                const CVec dv = CPosDiff(sh, c);
                fprintf(f, "cpos %d %d %d bits=%d x=%d y=%d layer=%d add=%d,%d sub=%d,%d diff=%d,%d\n",
                        cv[xi], cv[yi], lay[li], c.bits, c.X(), c.Y(), c.Layer(),
                        sh.X(), sh.Y(), bk.X(), bk.Y(), dv.x, dv.y);
            }

    for (int i = 0; i < 8; ++i)
        fprintf(f, "cvecdir %d,%d\n", kCVecDirections[i].x, kCVecDirections[i].y);

    const int32_t cvs[] = { -50, -3, -1, 0, 1, 4, 60 };
    for (int xi = 0; xi < 7; ++xi)
        for (int yi = 0; yi < 7; ++yi)
        {
            const int32_t x = cvs[xi], y = cvs[yi];
            const CVec a = CVec::Make(x, y);
            const CVec b = CVec::Make(y, x - 1);
            fprintf(f, "cvec %d %d lensq=%d len=%d dot=%d sign=%d,%d abs=%d,%d\n", x, y,
                    a.LengthSquared(), a.Length(), CVec::Dot(a, b),
                    a.Sign().x, a.Sign().y, a.Abs().x, a.Abs().y);
        }

    const CPos cells[] = { CPos::Make(0, 0, 0), CPos::Make(3, 5, 0), CPos::Make(-1, 4, 0),
                           CPos::Make(100, 100, 0), CPos::Make(2047, -2048, 0) };
    for (int i = 0; i < 5; ++i)
    {
        const WPos wp = CenterOfCell(cells[i]);
        const CPos cc = CellContaining(wp);
        fprintf(f, "cell %d,%d center=%d,%d,%d back=%d,%d\n", cells[i].X(), cells[i].Y(),
                wp.x, wp.y, wp.z, cc.X(), cc.Y());
    }

    const int32_t cx[] = { 0, 1023, 1024, -1, -1025, 123456 };
    const int32_t cy[] = { 0, 1023, 1024, -1, 2047, 654321 };
    for (int i = 0; i < 6; ++i)
    {
        const CPos cc = CellContaining(WPos::Make(cx[i], cy[i], 0));
        fprintf(f, "cellcontaining %d %d = %d,%d\n", cx[i], cy[i], cc.X(), cc.Y());
    }

    // ---- M4 slice 3: PriorityQueue tie ordering ----
    const uint32_t pqSeed[] = { 1u, 7u, 99u, 12345u };
    const uint32_t pqRange[] = { 3u, 50u, 100000u, 1u };
    for (int sc = 0; sc < 4; ++sc)
    {
        g_lcg = pqSeed[sc];
        PriorityQueue q;
        int32_t payload = 0;
        for (int i = 0; i < 4000; ++i)
        {
            if (q.Empty() || NextRand() % 10 < 6)
            {
                const int32_t pri = int32_t(NextRand() % pqRange[sc]);
                PQItem it = { pri, payload };
                q.Add(it);
                fprintf(f, "pq %u add %d %d\n", pqSeed[sc], pri, payload);
                ++payload;
            }
            else
            {
                PQItem peek, top;
                q.Peek(&peek);
                q.Pop(&top);
                fprintf(f, "pq %u pop %d %d peek=%d\n", pqSeed[sc], top.priority, top.payload, peek.payload);
            }
        }

        PQItem top;
        while (q.Pop(&top))
            fprintf(f, "pq %u drain %d %d\n", pqSeed[sc], top.priority, top.payload);
    }

    return true;
}

} // namespace openra_port
