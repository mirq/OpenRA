// engine/wmath.cpp -- see wmath.h. Each function cites its C# source.
#include "wmath.h"

namespace openra_port {

#include "wangle_tables.inc"

namespace {

// C# unchecked int arithmetic: wrap at 32 bits without signed-overflow UB.
inline int32_t WrapMul(int32_t a, int32_t b) { return int32_t(uint32_t(a) * uint32_t(b)); }
inline int32_t WrapAdd(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }
inline int32_t WrapSub(int32_t a, int32_t b) { return int32_t(uint32_t(a) - uint32_t(b)); }

inline int32_t Abs32(int32_t v) { return v < 0 ? int32_t(0u - uint32_t(v)) : v; }
inline int64_t Abs64(int64_t v) { return v < 0 ? -v : v; }

// WAngle.GetClosestCosineIndex
int32_t ClosestCosineIndex(int32_t value)
{
    int32_t index = 0;
    index |= (kCosineTable[index | 128] > value) ? 128 : 0;
    index |= (kCosineTable[index | 64] > value) ? 64 : 0;
    index |= (kCosineTable[index | 32] > value) ? 32 : 0;
    index |= (kCosineTable[index | 16] > value) ? 16 : 0;
    index |= (kCosineTable[index | 8] > value) ? 8 : 0;
    index |= (kCosineTable[index | 4] > value) ? 4 : 0;
    index |= (kCosineTable[index | 2] > value) ? 2 : 0;
    index |= (kCosineTable[index | 1] > value) ? 1 : 0;

    const int32_t val0 = kCosineTable[index];
    const int32_t val1 = kCosineTable[index + 1 < 256 ? index + 1 : 256];
    return (val0 - value > value - val1) ? index + 1 : index;
}

} // namespace

// Exts.ISqrt(ulong, Floor)
uint64_t ISqrt64(uint64_t number)
{
    uint64_t divisor = uint64_t(1) << 62;
    uint64_t root = 0;
    uint64_t remainder = number;

    while (divisor > number)
        divisor >>= 2;

    while (divisor != 0)
    {
        if (root + divisor <= remainder)
        {
            remainder -= root + divisor;
            root += 2 * divisor;
        }

        root >>= 1;
        divisor >>= 2;
    }

    return root;
}

// WAngle.Cos
int32_t WAngle::Cos() const
{
    const int32_t a = angle;
    const int32_t qIndex = a & 511;
    const int32_t mirrored = 256 - qIndex;
    const int32_t mask = mirrored >> 31;
    const int32_t finalIndex = 256 - ((mirrored ^ mask) - mask);
    const int32_t signBit = int32_t(uint32_t(a + 256) >> 9) & 1;
    const int32_t sign = 1 - (signBit << 1);
    return sign * kCosineTable[finalIndex];
}

// WAngle.Sin
int32_t WAngle::Sin() const
{
    return Make(angle - 256).Cos();
}

// WAngle.Tan
int32_t WAngle::Tan() const
{
    const int32_t a = angle & 511;
    const int32_t shifted = a - 257;
    const int32_t mask = shifted >> 31;
    const int32_t t = a - 256;
    const int32_t triangle = (t ^ (t >> 31)) - (t >> 31);
    const int32_t finalIndex = 256 - triangle;
    const int32_t sign = -1 - (mask * 2); // mask << 1 on a negative: same bits
    return sign * kTanTable[finalIndex];
}

// WAngle.Lerp
WAngle WAngle::Lerp(WAngle a, WAngle b, int32_t mul, int32_t div)
{
    const int32_t start = a.angle;
    int32_t diff = b.angle - start;

    const int32_t mask1 = (511 - diff) >> 31;
    const int32_t mask2 = (diff + 512) >> 31;
    diff = WrapAdd(diff, (mask1 & -1024) | (mask2 & 1024));

    return Make(WrapAdd(start, WrapMul(diff, mul) / div));
}

// WAngle.ArcSin
WAngle WAngle::ArcSin(int32_t d, bool* ok)
{
    if (uint32_t(d + 1024) > 2048u)
    {
        if (ok) *ok = false;
        return Make(0);
    }
    if (ok) *ok = true;

    const int32_t index = ClosestCosineIndex(Abs32(d));
    const int32_t sign = d >> 31;
    return Make((sign & (768 + index)) | (~sign & (256 - index)));
}

// WAngle.ArcCos
WAngle WAngle::ArcCos(int32_t d, bool* ok)
{
    if (uint32_t(d + 1024) > 2048u)
    {
        if (ok) *ok = false;
        return Make(0);
    }
    if (ok) *ok = true;

    const int32_t index = ClosestCosineIndex(Abs32(d));
    const int32_t sign = d >> 31;
    return Make((sign & (512 - index)) | (~sign & index));
}

// WAngle.ArcTan
WAngle WAngle::ArcTan(int32_t y, int32_t x)
{
    if (y == 0)
        return Make(x >= 0 ? 0 : 512);
    if (x == 0)
        return Make(y > 0 ? 256 : 768);

    const int64_t ay = Abs64(y);
    const int64_t ax = Abs64(x);

    if (ay >= ax * 167)
        return Make(y > 0 ? 256 : 768);

    const int32_t target = int32_t((ay << 10) / ax);

    int32_t index = 0;
    index |= (kTanTable[index | 128] <= target) ? 128 : 0;
    index |= (kTanTable[index | 64] <= target) ? 64 : 0;
    index |= (kTanTable[index | 32] <= target) ? 32 : 0;
    index |= (kTanTable[index | 16] <= target) ? 16 : 0;
    index |= (kTanTable[index | 8] <= target) ? 8 : 0;
    index |= (kTanTable[index | 4] <= target) ? 4 : 0;
    index |= (kTanTable[index | 2] <= target) ? 2 : 0;
    index |= (kTanTable[index | 1] <= target) ? 1 : 0;

    const int32_t val = kTanTable[index];
    const int32_t nextVal = kTanTable[index + 1];
    index += (target - val > nextVal - target) ? 1 : 0;

    const int32_t xNegResult = 512 + (y < 0 ? index : -index);
    const int32_t xPosResult = y < 0 ? 1024 - index : index;
    return Make(x < 0 ? xNegResult : xPosResult);
}

// WVec.Yaw
WAngle WVec::Yaw() const
{
    if (LengthSquared() == 0)
        return WAngle::Make(0);
    return WAngle::ArcTan(int32_t(0u - uint32_t(y)), x) - WAngle::Make(256);
}

// WVec.Lerp: a + (b - a) * mul / div, component-wise.
WVec WVec::Lerp(const WVec& a, const WVec& b, int32_t mul, int32_t div)
{
    WVec d = Make(WrapSub(b.x, a.x), WrapSub(b.y, a.y), WrapSub(b.z, a.z));
    d.x = WrapMul(d.x, mul) / div;
    d.y = WrapMul(d.y, mul) / div;
    d.z = WrapMul(d.z, mul) / div;
    return Make(WrapAdd(a.x, d.x), WrapAdd(a.y, d.y), WrapAdd(a.z, d.z));
}

// ---- WPos ------------------------------------------------------------------

WPos WPos::Add(const WPos& a, const WVec& b)
{
    return Make(WrapAdd(a.x, b.x), WrapAdd(a.y, b.y), WrapAdd(a.z, b.z));
}

WPos WPos::Sub(const WPos& a, const WVec& b)
{
    return Make(WrapSub(a.x, b.x), WrapSub(a.y, b.y), WrapSub(a.z, b.z));
}

WVec WPos::Diff(const WPos& a, const WPos& b)
{
    return WVec::Make(WrapSub(a.x, b.x), WrapSub(a.y, b.y), WrapSub(a.z, b.z));
}

// WPos.Lerp(long mul, long div): (int)(a + (b - a) * mul / div). The C# int
// subtraction (b - a) wraps at 32 bits, then promotes to long for the multiply.
WPos WPos::Lerp(const WPos& a, const WPos& b, int64_t mul, int64_t div)
{
    const int64_t dx = int64_t(WrapSub(b.x, a.x)) * mul / div;
    const int64_t dy = int64_t(WrapSub(b.y, a.y)) * mul / div;
    const int64_t dz = int64_t(WrapSub(b.z, a.z)) * mul / div;
    return Make(int32_t(int64_t(a.x) + dx), int32_t(int64_t(a.y) + dy), int32_t(int64_t(a.z) + dz));
}

// ---- CVec ------------------------------------------------------------------

int32_t CVec::LengthSquared() const { return WrapAdd(WrapMul(x, x), WrapMul(y, y)); }

int32_t CVec::Length() const { return int32_t(ISqrt64(uint64_t(uint32_t(LengthSquared())))); }

int32_t CVec::Dot(const CVec& a, const CVec& b)
{
    return WrapAdd(WrapMul(a.x, b.x), WrapMul(a.y, b.y));
}

CVec CVec::Sign() const { return Make(x > 0 ? 1 : (x < 0 ? -1 : 0), y > 0 ? 1 : (y < 0 ? -1 : 0)); }

CVec CVec::Abs() const { return Make(Abs32(x), Abs32(y)); }

const CVec kCVecDirections[8] = {
    { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, -1 }, { 0, 1 }, { 1, -1 }, { 1, 0 }, { 1, 1 },
};

// ---- CPos ------------------------------------------------------------------

CPos CPos::Make(int32_t x, int32_t y, uint8_t layer)
{
    CPos p;
    p.bits = int32_t(((uint32_t(x) & 0xFFFu) << 20) | ((uint32_t(y) & 0xFFFu) << 8) | layer);
    return p;
}

CPos CPos::operator+(const CVec& v) const { return Make(WrapAdd(X(), v.x), WrapAdd(Y(), v.y), Layer()); }
CPos CPos::operator-(const CVec& v) const { return Make(WrapSub(X(), v.x), WrapSub(Y(), v.y), Layer()); }
CVec CPosDiff(const CPos& a, const CPos& b) { return CVec::Make(WrapSub(a.X(), b.X()), WrapSub(a.Y(), b.Y())); }

// Map.CenterOfCell (Rectangular): (1024 * x + 512, 1024 * y + 512, 0)
WPos CenterOfCell(const CPos& cell)
{
    return WPos::Make(WrapAdd(WrapMul(1024, cell.X()), 512), WrapAdd(WrapMul(1024, cell.Y()), 512), 0);
}

// Map.CellContaining (Rectangular): new CPos(pos.X / 1024, pos.Y / 1024)
CPos CellContaining(const WPos& pos)
{
    return CPos::Make(pos.x / 1024, pos.y / 1024, 0);
}

} // namespace openra_port
