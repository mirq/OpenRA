// engine/wmath.h -- integer world math, ported from the pinned C# reference:
//   OpenRA.Game/WAngle.cs, WVec.cs, Exts.cs (ISqrt).
//
// Determinism contract (plan §3): integer-only, bit-exact with C#, including
// 32-bit wraparound where C# int arithmetic is unchecked. No floats here.
// Not yet ported: WVec.LerpQuadratic (C# decimal), Rotate (Int32Matrix4x4),
// WPos/CPos/WDist/CVec (next slice).

#ifndef OPENRA_NATIVE_ENGINE_WMATH_H
#define OPENRA_NATIVE_ENGINE_WMATH_H

#include <stdint.h>

namespace openra_port {

// Exts.ISqrt(ulong), round mode Floor.
uint64_t ISqrt64(uint64_t number);

// WAngle: 1024 units per turn, stored masked to 0..1023.
struct WAngle
{
    int32_t angle;

    static WAngle Make(int32_t a) { WAngle w; w.angle = a & 1023; return w; }
    static WAngle FromFacing(int32_t facing) { return Make(facing * 4); }
    int32_t Facing() const { return angle / 4; }

    int32_t Sin() const;
    int32_t Cos() const;
    int32_t Tan() const;

    static WAngle Lerp(WAngle a, WAngle b, int32_t mul, int32_t div);
    // C# throws ArgumentOutOfRange outside [-1024,1024]; no exceptions here:
    // *ok is set false and Zero returned (fixtures never rely on that path).
    static WAngle ArcSin(int32_t d, bool* ok);
    static WAngle ArcCos(int32_t d, bool* ok);
    static WAngle ArcTan(int32_t y, int32_t x);
};

inline WAngle operator+(WAngle a, WAngle b) { return WAngle::Make(a.angle + b.angle); }
inline WAngle operator-(WAngle a, WAngle b) { return WAngle::Make(a.angle - b.angle); }

struct WVec
{
    int32_t x, y, z;

    static WVec Make(int32_t x, int32_t y, int32_t z) { WVec v = { x, y, z }; return v; }

    int64_t LengthSquared() const { return int64_t(x) * x + int64_t(y) * y + int64_t(z) * z; }
    int32_t Length() const { return int32_t(ISqrt64(uint64_t(LengthSquared()))); }
    int64_t HorizontalLengthSquared() const { return int64_t(x) * x + int64_t(y) * y; }
    int32_t HorizontalLength() const { return int32_t(ISqrt64(uint64_t(HorizontalLengthSquared()))); }
    int32_t VerticalLength() const { return int32_t(ISqrt64(uint64_t(int64_t(z) * z))); }

    // OpenRA defines north as -y.
    WAngle Yaw() const;

    // a + (b - a) * mul / div, 32-bit wrapping like C# unchecked int.
    static WVec Lerp(const WVec& a, const WVec& b, int32_t mul, int32_t div);
};

// WDist: world distance (1024 per cell).
struct WDist
{
    int32_t length;
    static WDist Make(int32_t l) { WDist d = { l }; return d; }
    static WDist FromCells(int32_t cells) { return Make(int32_t(uint32_t(1024) * uint32_t(cells))); }
    int64_t LengthSquared() const { return int64_t(length) * length; }
};

// WPos: world position.
struct WPos
{
    int32_t x, y, z;
    static WPos Make(int32_t x, int32_t y, int32_t z) { WPos p = { x, y, z }; return p; }
    // WPos + WVec, WPos - WVec, WPos - WPos (32-bit wrapping like C# unchecked).
    static WPos Add(const WPos& a, const WVec& b);
    static WPos Sub(const WPos& a, const WVec& b);
    static WVec Diff(const WPos& a, const WPos& b);
    // The long/long overload of WPos.Lerp (the one the sim uses for movement).
    static WPos Lerp(const WPos& a, const WPos& b, int64_t mul, int64_t div);
};

// CVec: cell vector.
struct CVec
{
    int32_t x, y;
    static CVec Make(int32_t x, int32_t y) { CVec v = { x, y }; return v; }
    int32_t LengthSquared() const;
    int32_t Length() const;
    static int32_t Dot(const CVec& a, const CVec& b);
    CVec Sign() const;
    CVec Abs() const;
};

// The eight neighbour offsets, in CVec.Directions order.
extern const CVec kCVecDirections[8];

// CPos: cell position packed as in CPos.cs: x:12 bits @20, y:12 bits @8, layer:8 bits @0.
struct CPos
{
    int32_t bits;
    static CPos Make(int32_t x, int32_t y, uint8_t layer);
    int32_t X() const { return bits >> 20; }
    int32_t Y() const { return int32_t(int16_t(bits >> 4)) >> 4; }
    uint8_t Layer() const { return uint8_t(bits); }
    CPos operator+(const CVec& v) const;
    CPos operator-(const CVec& v) const;
};
CVec CPosDiff(const CPos& a, const CPos& b);

// Rectangular grid conversions (the D2k tileset): Map.CenterOfCell / CellContaining.
WPos CenterOfCell(const CPos& cell);
CPos CellContaining(const WPos& pos);

} // namespace openra_port

#endif // OPENRA_NATIVE_ENGINE_WMATH_H
