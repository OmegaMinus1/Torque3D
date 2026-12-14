//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D fork
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
// IN THE SOFTWARE.
//-----------------------------------------------------------------------------

#ifndef _MSIMDLANES_H_
#define _MSIMDLANES_H_

/// @file
/// Lane types for hand-written SIMD loops over many items (vertices, particles, pixels): a loop body written once
/// with these types works on SimdLanes::N items at a time.
///
///   SimdLanes::F  N floats        SimdLanes::I  N S32s        SimdLanes::U  N U32s
///   SimdLanes::M  a lane mask: every lane all ones (true) or 0
///
/// Arithmetic and comparisons work lane by lane, and a scalar mixes in as that value on every lane. Branches become
/// masks: compute both sides and pick with blend(m, a, b); any(m) / all(m) test a mask with one horizontal
/// instruction. Loads and stores: load / store (N consecutive elements), gather (N indexed elements); the items left
/// over after the last whole group go through the scalar code.
///
/// The width (TORQUE_SIMD_LANES):
///   4                       one 128-bit vector: SSE2 on x86 (the engine's baseline), NEON
///   8, built with AVX2      one 256-bit vector
///   8, ARM64                two 128-bit vectors side by side (a Pair): every operation does both halves, so two
///                           independent chains keep both NEON pipes busy. On a Cortex-A76 this was 25% faster on one
///                           core than 4 lanes; GCC's own 8-wide vector type on NEON was 2.5x slower. A Pi 5
///                           (GCC 14, -O2) running a vertex-style kernel (sin, cos, a normalise) over 64K items:
///                           scalar 1.42 ms, 4 lanes 0.63 ms, 4 + 4 lanes 0.50 ms. An engine loop is not yet
///                           measured: profile an ARM64 build of the engine before relying on it.
///
/// The raw vectors are GCC / Clang vector extensions, so this header is for GCC and Clang only:
/// TORQUE_HAVE_SIMD_LANES is 1 there and 0 elsewhere (MSVC), where callers keep their scalar loop.
///
/// Every helper here is a few instructions and is always inlined, also into large loop bodies: GCC's own inlining
/// stops there, and an out-of-line call stores and reloads its lanes.

#if defined(__GNUC__) || defined(__clang__)
#define TORQUE_HAVE_SIMD_LANES 1
#else
#define TORQUE_HAVE_SIMD_LANES 0
#endif

#if TORQUE_HAVE_SIMD_LANES

#include <cmath>
#include <cstdint>
#include <type_traits>
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__AVX2__)
#include <immintrin.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

#define TORQUE_LANE inline __attribute__((always_inline))

#ifndef TORQUE_SIMD_LANES
#if defined(__aarch64__) || defined(__AVX2__)
#define TORQUE_SIMD_LANES 8
#else
#define TORQUE_SIMD_LANES 4
#endif
#endif

namespace SimdLanes
{
template <class T> using arith_t = std::enable_if_t<std::is_arithmetic_v<T>, int>;

// ---- the raw vectors: 4 lanes in 128 bits (a whole vector, or half of a Pair)
typedef float hf __attribute__((vector_size(16)));
typedef int32_t hi __attribute__((vector_size(16)));
typedef uint32_t hu __attribute__((vector_size(16)));

/// Two 128-bit vectors as one of 8 lanes: every operator on both halves, the low half lanes 0..3.
template <class H> struct Pair
{
   H lo, hi;
   using E = std::decay_t<decltype(H{}[0])>;
   E operator[](int i) const { return i < 4 ? lo[i] : hi[i - 4]; }
   E& operator[](int i) { return reinterpret_cast<E*>(this)[i]; }
};
template <class T> struct isPair : std::false_type {};
template <class H> struct isPair<Pair<H>> : std::true_type {};
template <class X> TORQUE_LANE auto lo_(const X& x) { if constexpr (isPair<X>::value) return x.lo; else return x; }
template <class X> TORQUE_LANE auto hi_(const X& x) { if constexpr (isPair<X>::value) return x.hi; else return x; }
template <class A, class B> constexpr bool pairOp_ = isPair<A>::value || isPair<B>::value;
template <class H> using pairOf_ = Pair<std::decay_t<H>>;
// a scalar beside a Pair: as the vector's own element type (GCC refuses an int variable beside a float vector)
template <class P, class S> TORQUE_LANE auto el_(const S& s)
{
   if constexpr (std::is_arithmetic_v<S>) return typename P::E(s); else return s;
}
template <class A, class B> using pairT_ = std::conditional_t<isPair<A>::value, A, B>;
#define TORQUE_PAIR_BIN(op) \
   template <class A, class B, std::enable_if_t<pairOp_<A, B>, int> = 0> TORQUE_LANE auto operator op(const A& a, const B& b) { \
      using P = pairT_<A, B>; \
      auto l = lo_(el_<P>(a)) op lo_(el_<P>(b)); return pairOf_<decltype(l)>{l, hi_(el_<P>(a)) op hi_(el_<P>(b))}; }
TORQUE_PAIR_BIN(+) TORQUE_PAIR_BIN(-) TORQUE_PAIR_BIN(*) TORQUE_PAIR_BIN(/) TORQUE_PAIR_BIN(&) TORQUE_PAIR_BIN(|)
TORQUE_PAIR_BIN(^) TORQUE_PAIR_BIN(<<) TORQUE_PAIR_BIN(>>) TORQUE_PAIR_BIN(<) TORQUE_PAIR_BIN(<=) TORQUE_PAIR_BIN(>)
TORQUE_PAIR_BIN(>=) TORQUE_PAIR_BIN(==) TORQUE_PAIR_BIN(!=)
#undef TORQUE_PAIR_BIN
template <class H> TORQUE_LANE Pair<H> operator-(const Pair<H>& a) { return {-a.lo, -a.hi}; }
template <class H> TORQUE_LANE Pair<H> operator~(const Pair<H>& a) { return {~a.lo, ~a.hi}; }

#if TORQUE_SIMD_LANES == 8 && (defined(__AVX2__) || defined(TORQUE_SIMD_NATIVE8))
typedef float vf __attribute__((vector_size(32)));
typedef int32_t vi __attribute__((vector_size(32)));
typedef uint32_t vu __attribute__((vector_size(32)));
#elif TORQUE_SIMD_LANES == 8
typedef Pair<hf> vf;
typedef Pair<hi> vi;
typedef Pair<hu> vu;
#elif TORQUE_SIMD_LANES == 4
typedef hf vf;
typedef hi vi;
typedef hu vu;
#else
#error "TORQUE_SIMD_LANES is 4 or 8"
#endif
/// The number of lanes.
constexpr int N = TORQUE_SIMD_LANES;

/// A scalar on every lane.
template <class V, class S> TORQUE_LANE V splat(S s)
{
   if constexpr (isPair<V>::value) return V{splat<decltype(V{}.lo)>(s), splat<decltype(V{}.lo)>(s)};
   else { using E = std::decay_t<decltype(V{}[0])>; return V{} + E(s); }
}
/// A conversion lane by lane (float <-> int ...).
template <class To, class X> TORQUE_LANE To cvt(const X& x)
{
   if constexpr (isPair<To>::value) return To{cvt<decltype(To{}.lo)>(lo_(x)), cvt<decltype(To{}.lo)>(hi_(x))};
   else return __builtin_convertvector(x, To);
}
/// The same bits as another type.
template <class To, class X> TORQUE_LANE To cast(const X& x)
{
   if constexpr (isPair<To>::value) return To{cast<decltype(To{}.lo)>(lo_(x)), cast<decltype(To{}.lo)>(hi_(x))};
   else return (To)x;
}
/// c ? a : b lane by lane, c a lane mask (all ones or 0), a and b vectors of one type: with bit operations, which
/// GCC and Clang both turn into a blend (or NEON's bsl).
template <class C, class V> TORQUE_LANE V sel(const C& c, const V& a, const V& b)
{
   if constexpr (isPair<C>::value) return V{sel(c.lo, a.lo, b.lo), sel(c.hi, a.hi, b.hi)};
   else
   {
      using IV = decltype(c);
      using CI = std::decay_t<IV>;
      const CI m = cast<CI>(c);
      return cast<V>((cast<CI>(a) & m) | (cast<CI>(b) & ~m));
   }
}
/// 0, 1, 2 ... N - 1.
template <class V> TORQUE_LANE V iotaV()
{
   if constexpr (isPair<V>::value) { using H = decltype(V{}.lo); return V{iotaV<H>(), iotaV<H>() + 4}; }
   else { V v{}; for (int i = 0; i < int(sizeof(V) / 4); ++i) v[i] = i; return v; }
}

// any lane set / every lane set: one horizontal instruction (NEON's umaxv / uminv, SSE's or AVX2's movemask)
TORQUE_LANE bool anyH_(hi v)
{
#if defined(__aarch64__)
   return vmaxvq_u32(vreinterpretq_u32_s32(int32x4_t(v))) != 0;
#elif defined(__SSE2__)
   return _mm_movemask_epi8(__m128i(v)) != 0;
#else
   return (v[0] | v[1] | v[2] | v[3]) != 0;
#endif
}
TORQUE_LANE bool allH_(hi v)
{
#if defined(__aarch64__)
   return vminvq_u32(vreinterpretq_u32_s32(int32x4_t(v))) != 0;
#elif defined(__SSE2__)
   return _mm_movemask_epi8(__m128i(v)) == 0xFFFF;
#else
   return v[0] && v[1] && v[2] && v[3];
#endif
}
template <class V> TORQUE_LANE bool any_(const V& v)
{
   if constexpr (isPair<V>::value) return anyH_(v.lo | v.hi);
   else if constexpr (sizeof(V) == 16) return anyH_(v);
#if defined(__AVX2__)
   else return _mm256_movemask_epi8(__m256i(v)) != 0;
#else
   else { for (int i = 0; i < int(sizeof(V) / 4); ++i) if (v[i]) return true; return false; }
#endif
}
template <class V> TORQUE_LANE bool all_(const V& v)
{
   if constexpr (isPair<V>::value) return allH_(v.lo & v.hi);
   else if constexpr (sizeof(V) == 16) return allH_(v);
#if defined(__AVX2__)
   else return uint32_t(_mm256_movemask_epi8(__m256i(v))) == 0xFFFFFFFFu;
#else
   else { for (int i = 0; i < int(sizeof(V) / 4); ++i) if (!v[i]) return false; return true; }
#endif
}
// floor and square root: one instruction a vector where there is one
TORQUE_LANE hf floorH_(hf x)
{
#if defined(__aarch64__)
   return hf(vrndmq_f32(float32x4_t(x)));
#else
   for (int i = 0; i < 4; ++i) x[i] = __builtin_floorf(x[i]);
   return x;
#endif
}
TORQUE_LANE hf sqrtH_(hf x)
{
#if defined(__aarch64__)
   return hf(vsqrtq_f32(float32x4_t(x)));
#elif defined(__SSE2__)
   return hf(_mm_sqrt_ps(__m128(x)));
#else
   for (int i = 0; i < 4; ++i) x[i] = __builtin_sqrtf(x[i]);
   return x;
#endif
}
template <class V> TORQUE_LANE V vfloor_(const V& x)
{
   if constexpr (isPair<V>::value) return V{floorH_(x.lo), floorH_(x.hi)};
   else if constexpr (sizeof(V) == 16) return floorH_(x);
#if defined(__AVX2__)
   else return V(_mm256_floor_ps(__m256(x)));
#else
   else { V r = x; for (int i = 0; i < int(sizeof(V) / 4); ++i) r[i] = __builtin_floorf(x[i]); return r; }
#endif
}
template <class V> TORQUE_LANE V vsqrt_(const V& x)
{
   if constexpr (isPair<V>::value) return V{sqrtH_(x.lo), sqrtH_(x.hi)};
   else if constexpr (sizeof(V) == 16) return sqrtH_(x);
#if defined(__AVX2__)
   else return V(_mm256_sqrt_ps(__m256(x)));
#else
   else { V r = x; for (int i = 0; i < int(sizeof(V) / 4); ++i) r[i] = __builtin_sqrtf(x[i]); return r; }
#endif
}

/// p[at[0]], p[at[1]] ... as a vector of V: built in registers (lane inserts), never through memory. N small stores
/// and one wide reload defeats store-to-load forwarding.
template <class V, class T, class A> TORQUE_LANE V gatherV(const T* p, const A& at)
{
   if constexpr (isPair<V>::value) { using H = decltype(V{}.lo); return V{gatherV<H>(p, lo_(at)), gatherV<H>(p, hi_(at))}; }
   else
   {
      using E = std::decay_t<decltype(V{}[0])>;
      if constexpr (sizeof(V) == 16) return V{E(p[at[0]]), E(p[at[1]]), E(p[at[2]]), E(p[at[3]])};
      else return V{E(p[at[0]]), E(p[at[1]]), E(p[at[2]]), E(p[at[3]]), E(p[at[4]]), E(p[at[5]]), E(p[at[6]]), E(p[at[7]])};
   }
}
/// N consecutive elements, unaligned.
template <class V, class T> TORQUE_LANE V loadV(const T* p)
{
   if constexpr (isPair<V>::value) { using H = decltype(V{}.lo); return V{loadV<H>(p), loadV<H>(p + 4)}; }
   else { V v; __builtin_memcpy(&v, p, sizeof(V)); return v; }
}
template <class V, class T> TORQUE_LANE void storeV(T* p, const V& v)
{
   if constexpr (isPair<V>::value) { storeV(p, v.lo); storeV(p + 4, v.hi); }
   else __builtin_memcpy(p, &v, sizeof(V));
}

// ---- the lane types
struct F; struct I; struct U; struct M;

/// A bool per lane: all ones (true) or 0.
struct M
{
   vi v;
   M() : v{} {}
   M(vi x) : v(x) {}
   M(bool b) : v(splat<vi>(b ? -1 : 0)) {}
   bool operator[](int i) const { return v[i] != 0; }
};
/// An S32 per lane.
struct I
{
   vi v;
   I() : v{} {}
   I(vi x) : v(x) {}
   template <class T, arith_t<T> = 0> I(T x) : v(splat<vi>(int32_t(x))) {}
   explicit I(const F& x);                               ///< truncates, as a C cast does
   explicit I(const U& x);
   int32_t operator[](int i) const { return v[i]; }
};
/// A U32 per lane.
struct U
{
   vu v;
   U() : v{} {}
   U(vu x) : v(x) {}
   template <class T, arith_t<T> = 0> U(T x) : v(splat<vu>(uint32_t(x))) {}
   explicit U(const I& x) : v(cast<vu>(x.v)) {}
   uint32_t operator[](int i) const { return v[i]; }
};
/// A float per lane.
struct F
{
   vf v;
   F() : v{} {}
   F(vf x) : v(x) {}
   template <class T, arith_t<T> = 0> F(T x) : v(splat<vf>(float(x))) {}
   explicit F(const I& x) : v(cvt<vf>(x.v)) {}
   explicit F(const U& x) : v(cvt<vf>(x.v)) {}
   float operator[](int i) const { return v[i]; }
};
TORQUE_LANE I::I(const F& x) : v(cvt<vi>(x.v)) {}
TORQUE_LANE I::I(const U& x) : v(cast<vi>(x.v)) {}

/// first, first + 1 ... first + N - 1
TORQUE_LANE I iota(int32_t first) { return I(iotaV<vi>() + first); }
TORQUE_LANE bool any(const M& m) { return any_(m.v); }
TORQUE_LANE bool all(const M& m) { return all_(m.v); }

TORQUE_LANE F load(const float* p) { return F(loadV<vf>(p)); }
TORQUE_LANE I load(const int32_t* p) { return I(loadV<vi>(p)); }
TORQUE_LANE U load(const uint32_t* p) { return U(loadV<vu>(p)); }
TORQUE_LANE void store(float* p, const F& x) { storeV(p, x.v); }
TORQUE_LANE void store(int32_t* p, const I& x) { storeV(p, x.v); }
TORQUE_LANE void store(uint32_t* p, const U& x) { storeV(p, x.v); }
/// p[at[0]], p[at[1]] ...
TORQUE_LANE F gather(const float* p, const I& at) { return F(gatherV<vf>(p, at.v)); }
TORQUE_LANE I gather(const int32_t* p, const I& at) { return I(gatherV<vi>(p, at.v)); }
TORQUE_LANE U gather(const uint32_t* p, const I& at) { return U(gatherV<vu>(p, at.v)); }

// ---- operators
#define TORQUE_LANE_BIN(T, op) TORQUE_LANE T operator op(const T& a, const T& b) { return T(a.v op b.v); }
#define TORQUE_LANE_CMP(T, op) TORQUE_LANE M operator op(const T& a, const T& b) { return M(cast<vi>(a.v op b.v)); }
TORQUE_LANE_BIN(F, +) TORQUE_LANE_BIN(F, -) TORQUE_LANE_BIN(F, *) TORQUE_LANE_BIN(F, /)
TORQUE_LANE_CMP(F, <) TORQUE_LANE_CMP(F, <=) TORQUE_LANE_CMP(F, >) TORQUE_LANE_CMP(F, >=) TORQUE_LANE_CMP(F, ==) TORQUE_LANE_CMP(F, !=)
TORQUE_LANE_BIN(I, +) TORQUE_LANE_BIN(I, -) TORQUE_LANE_BIN(I, *) TORQUE_LANE_BIN(I, &) TORQUE_LANE_BIN(I, |) TORQUE_LANE_BIN(I, ^)
TORQUE_LANE_BIN(I, <<) TORQUE_LANE_BIN(I, >>)
TORQUE_LANE_CMP(I, <) TORQUE_LANE_CMP(I, <=) TORQUE_LANE_CMP(I, >) TORQUE_LANE_CMP(I, >=) TORQUE_LANE_CMP(I, ==) TORQUE_LANE_CMP(I, !=)
TORQUE_LANE_BIN(U, +) TORQUE_LANE_BIN(U, -) TORQUE_LANE_BIN(U, *) TORQUE_LANE_BIN(U, &) TORQUE_LANE_BIN(U, |) TORQUE_LANE_BIN(U, ^)
TORQUE_LANE_BIN(U, <<) TORQUE_LANE_BIN(U, >>)
TORQUE_LANE_CMP(U, <) TORQUE_LANE_CMP(U, <=) TORQUE_LANE_CMP(U, >) TORQUE_LANE_CMP(U, >=) TORQUE_LANE_CMP(U, ==) TORQUE_LANE_CMP(U, !=)
#undef TORQUE_LANE_BIN
#undef TORQUE_LANE_CMP
TORQUE_LANE F operator-(const F& a) { return F(-a.v); }
TORQUE_LANE I operator-(const I& a) { return I(-a.v); }
TORQUE_LANE I operator~(const I& a) { return I(~a.v); }
TORQUE_LANE U operator~(const U& a) { return U(~a.v); }
TORQUE_LANE M operator&&(const M& a, const M& b) { return M(a.v & b.v); }
TORQUE_LANE M operator||(const M& a, const M& b) { return M(a.v | b.v); }
TORQUE_LANE M operator&(const M& a, const M& b) { return M(a.v & b.v); }
TORQUE_LANE M operator|(const M& a, const M& b) { return M(a.v | b.v); }
TORQUE_LANE M operator^(const M& a, const M& b) { return M(a.v ^ b.v); }
TORQUE_LANE M operator!(const M& a) { return M(~a.v); }
TORQUE_LANE M operator~(const M& a) { return M(~a.v); }
// with a scalar: the scalar on every lane
#define TORQUE_LANE_MIX(T, op) \
   template <class S, arith_t<S> = 0> TORQUE_LANE auto operator op(const T& a, S b) -> decltype(a op T(b)) { return a op T(b); } \
   template <class S, arith_t<S> = 0> TORQUE_LANE auto operator op(S a, const T& b) -> decltype(T(a) op b) { return T(a) op b; }
#define TORQUE_LANE_MIXALL(op) TORQUE_LANE_MIX(F, op) TORQUE_LANE_MIX(I, op) TORQUE_LANE_MIX(U, op)
TORQUE_LANE_MIXALL(+) TORQUE_LANE_MIXALL(-) TORQUE_LANE_MIXALL(*) TORQUE_LANE_MIXALL(<) TORQUE_LANE_MIXALL(<=)
TORQUE_LANE_MIXALL(>) TORQUE_LANE_MIXALL(>=) TORQUE_LANE_MIXALL(==) TORQUE_LANE_MIXALL(!=)
TORQUE_LANE_MIX(F, /)
TORQUE_LANE_MIX(I, &) TORQUE_LANE_MIX(I, |) TORQUE_LANE_MIX(I, ^) TORQUE_LANE_MIX(I, <<) TORQUE_LANE_MIX(I, >>)
TORQUE_LANE_MIX(U, &) TORQUE_LANE_MIX(U, |) TORQUE_LANE_MIX(U, ^) TORQUE_LANE_MIX(U, <<) TORQUE_LANE_MIX(U, >>)
#undef TORQUE_LANE_MIX
#undef TORQUE_LANE_MIXALL
template <class T, arith_t<T> = 0> TORQUE_LANE F& operator+=(F& a, T b) { return a = a + b; }
TORQUE_LANE F& operator+=(F& a, const F& b) { return a = a + b; }
TORQUE_LANE F& operator-=(F& a, const F& b) { return a = a - b; }
TORQUE_LANE F& operator*=(F& a, const F& b) { return a = a * b; }
TORQUE_LANE I& operator+=(I& a, const I& b) { return a = a + b; }

/// m ? a : b lane by lane.
TORQUE_LANE F blend(const M& m, const F& a, const F& b) { return F(sel(m.v, a.v, b.v)); }
TORQUE_LANE I blend(const M& m, const I& a, const I& b) { return I(sel(m.v, a.v, b.v)); }
TORQUE_LANE U blend(const M& m, const U& a, const U& b) { return U(sel(m.v, a.v, b.v)); }
TORQUE_LANE M blend(const M& m, const M& a, const M& b) { return M(sel(m.v, a.v, b.v)); }

// ---- functions
TORQUE_LANE F min(const F& a, const F& b) { return blend(a < b, a, b); }
TORQUE_LANE F max(const F& a, const F& b) { return blend(a > b, a, b); }
TORQUE_LANE I min(const I& a, const I& b) { return blend(a < b, a, b); }
TORQUE_LANE I max(const I& a, const I& b) { return blend(a > b, a, b); }
TORQUE_LANE F clamp(const F& x, const F& lo, const F& hi) { return min(max(x, lo), hi); }
TORQUE_LANE F abs(const F& x) { return F(cast<vf>(cast<vi>(x.v) & 0x7FFFFFFF)); }
TORQUE_LANE I abs(const I& x) { return blend(x < 0, -x, x); }
TORQUE_LANE F floor(const F& x) { return F(vfloor_(x.v)); }
TORQUE_LANE F sqrt(const F& x) { return F(vsqrt_(x.v)); }
/// a + (b - a) * t
TORQUE_LANE F lerp(const F& a, const F& b, const F& t) { return a + (b - a) * t; }
/// To the nearest whole number, halves to even, for |x| < 2^22 (past that the lane's value is undefined).
TORQUE_LANE I roundToInt(const F& x)
{
   const vf m = splat<vf>(12582912.0f);                  // 1.5 * 2^23: adding it rounds to even
   return I(cvt<vi>((x.v + m) - m));
}

/// sin or cos: Cody-Waite range reduction by pi/2 and minimax polynomials (as Cephes' sinf / cosf); lanes past
/// |x| > 8192 or NaN go through the C library. The range reduction needs exact float rounding: build without -ffast-math
/// (it reassociates the reduction and loses accuracy).
TORQUE_LANE F sinCos_(const F& xx, int cosine)
{
   const vf x = xx.v;
   const vf a = cast<vf>(cast<vi>(x) & 0x7FFFFFFF);
   if (__builtin_expect(any_(cast<vi>((a > 8192.0f) | (x != x))), 0))
   {
      F r;
      for (int i = 0; i < N; ++i) r.v[i] = float(cosine ? std::cos(double(x[i])) : std::sin(double(x[i])));
      return r;
   }
   vf qf = x * 0.636619772f;
   qf = qf + sel(qf < 0, splat<vf>(-0.5f), splat<vf>(0.5f));
   const vi q = cvt<vi>(qf);
   const vf qq = cvt<vf>(q);
   vf y = x - qq * 1.5703125f;
   y = y - qq * 4.837512969970703125e-4f;
   y = y - qq * 7.54978995489188216e-8f;
   const vf z = y * y;
   const vf s = ((-1.9515295891e-4f * z + 8.3321608736e-3f) * z - 1.6666654611e-1f) * z * y + y;
   const vf c = ((2.443315711809948e-5f * z - 1.388731625493765e-3f) * z + 4.166664568298827e-2f) * z * z - 0.5f * z + 1.0f;
   const vi k = q + cosine;
   const vf r = sel((k & 1) != 0, c, s);
   return F(sel((k & 2) != 0, -r, r));
}
TORQUE_LANE F sin(const F& x) { return sinCos_(x, 0); }
TORQUE_LANE F cos(const F& x) { return sinCos_(x, 1); }

} // namespace SimdLanes

#endif // TORQUE_HAVE_SIMD_LANES
#endif // _MSIMDLANES_H_
