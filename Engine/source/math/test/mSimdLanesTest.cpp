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

#ifdef TORQUE_TESTS_ENABLED
#include "testing/unitTesting.h"
#include "math/mSimdLanes.h"
#include <cmath>

#if TORQUE_HAVE_SIMD_LANES
using namespace SimdLanes;

TEST(SimdLanes, ArithmeticAndScalars)
{
   float a[N], b[N], out[N];
   for (int i = 0; i < N; ++i) { a[i] = float(i) - 2.5f; b[i] = float(i * i) + 1.0f; }
   const F x = load(a), y = load(b);
   store(out, (x + y) * 2.0f - x / y + 1);
   for (int i = 0; i < N; ++i)
      EXPECT_FLOAT_EQ(out[i], (a[i] + b[i]) * 2.0f - a[i] / b[i] + 1.0f);

   const I k = iota(3) * 2 - 1;
   for (int i = 0; i < N; ++i)
      EXPECT_EQ(k[i], (3 + i) * 2 - 1);
}

TEST(SimdLanes, MasksAndBlend)
{
   float a[N];
   for (int i = 0; i < N; ++i) a[i] = (i & 1) ? float(i) : -float(i) - 1.0f;
   const F x = load(a);
   const M neg = x < 0.0f;
   EXPECT_TRUE(any(neg));
   EXPECT_FALSE(all(neg));
   EXPECT_TRUE(all(neg || !neg));
   EXPECT_FALSE(any(neg && !neg));

   const F r = blend(neg, -x, x);
   const F s = abs(x);
   for (int i = 0; i < N; ++i)
   {
      EXPECT_EQ(neg[i], a[i] < 0.0f);
      EXPECT_FLOAT_EQ(r[i], std::fabs(a[i]));
      EXPECT_FLOAT_EQ(s[i], std::fabs(a[i]));
   }
}

TEST(SimdLanes, ConversionsAndGather)
{
   float a[N];
   for (int i = 0; i < N; ++i) a[i] = float(i) + 0.5f - float(N / 2);
   const F x = load(a);
   const I t = I(x), r = roundToInt(x);
   const F f = floor(x);
   for (int i = 0; i < N; ++i)
   {
      EXPECT_EQ(t[i], int32_t(a[i]));
      EXPECT_EQ(r[i], int32_t(std::nearbyint(a[i])));   // halves to even
      EXPECT_FLOAT_EQ(f[i], std::floor(a[i]));
   }

   float table[64];
   for (int i = 0; i < 64; ++i) table[i] = float(i * 3);
   const F g = gather(table, (iota(0) * 7) & 63);
   for (int i = 0; i < N; ++i)
      EXPECT_FLOAT_EQ(g[i], table[(i * 7) & 63]);
}

TEST(SimdLanes, Functions)
{
   for (float base = -50.0f; base < 50.0f; base += 0.37f * N)
   {
      const F x = F(iota(0)) * 0.37f + base;
      const F s = sin(x), c = cos(x), q = sqrt(abs(x));
      for (int i = 0; i < N; ++i)
      {
         EXPECT_NEAR(s[i], std::sin(x[i]), 2e-6f);
         EXPECT_NEAR(c[i], std::cos(x[i]), 2e-6f);
         EXPECT_FLOAT_EQ(q[i], std::sqrt(std::fabs(x[i])));
      }
   }
   // far lanes take the C library's path
   const F far = F(iota(0)) + 1.0e5f;
   const F s = sin(far);
   for (int i = 0; i < N; ++i)
      EXPECT_NEAR(s[i], std::sin(double(far[i])), 1e-6);

   const F lo = F(iota(0)) - 2.0f;
   const F cl = clamp(lo, F(-1.0f), F(1.0f));
   for (int i = 0; i < N; ++i)
      EXPECT_FLOAT_EQ(cl[i], std::fmin(std::fmax(lo[i], -1.0f), 1.0f));
}
#endif // TORQUE_HAVE_SIMD_LANES
#endif // TORQUE_TESTS_ENABLED
