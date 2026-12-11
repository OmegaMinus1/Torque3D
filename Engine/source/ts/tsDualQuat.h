//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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

#ifndef _TSDUALQUAT_H_
#define _TSDUALQUAT_H_

#ifndef _MMATRIX_H_
#include "math/mMatrix.h"
#endif

/// Dual quaternion skinning (Kavan, Collins, Zara, O'Sullivan 2008).
///
/// A bone's transform is a unit rotation quaternion (real), a dual part
/// (0.5 x translation x real) and a uniform scale applied before the rotation.
/// Blending these per vertex, instead of matrices, keeps the volume of a joint
/// that twists or bends a long way (no "candy wrapper" at a wrist or shoulder).
///
/// A non-uniform scale can't be held: its columns' mean length is used. A
/// mirrored bone (negative determinant, as some Collada binds are) is a
/// rotation times a negative scale, so it is held as that.
///
/// Quaternions here are (x, y, z, w) and rotate column vectors, as
/// MatrixF::mulP does: q v q*.
struct TSDualQuat
{
   Point4F real;
   Point4F dual;
   F32 scale;

   TSDualQuat() : real(0, 0, 0, 1), dual(0, 0, 0, 0), scale(1.0f) {}

   static inline Point4F qmul(const Point4F& a, const Point4F& b)
   {
      return Point4F(a.w * b.x + b.w * a.x + (a.y * b.z - a.z * b.y),
                     a.w * b.y + b.w * a.y + (a.z * b.x - a.x * b.z),
                     a.w * b.z + b.w * a.z + (a.x * b.y - a.y * b.x),
                     a.w * b.w - (a.x * b.x + a.y * b.y + a.z * b.z));
   }

   /// v rotated by the unit quaternion q: v + w t + q.xyz x t, t = 2 q.xyz x v.
   static inline Point3F rotate(const Point4F& q, const Point3F& v)
   {
      const Point3F u(q.x, q.y, q.z);
      const Point3F t = mCross(u, v) * 2.0f;
      return v + t * q.w + mCross(u, t);
   }

   void set(const MatrixF& m)
   {
      // the basis vectors are MatrixF's columns
      Point3F c0, c1, c2;
      m.getColumn(0, &c0);
      m.getColumn(1, &c1);
      m.getColumn(2, &c2);
      F32 s = (c0.len() + c1.len() + c2.len()) / 3.0f;
      if (!(s > 0.0f))
      {
         *this = TSDualQuat();
         return;
      }
      if (mDot(mCross(c0, c1), c2) < 0.0f)
         s = -s;
      scale = s;

      // the rotation, scale taken out: r(i, j) is row i, column j
      const F32 inv = 1.0f / s;
      const F32 r00 = c0.x * inv, r10 = c0.y * inv, r20 = c0.z * inv;
      const F32 r01 = c1.x * inv, r11 = c1.y * inv, r21 = c1.z * inv;
      const F32 r02 = c2.x * inv, r12 = c2.y * inv, r22 = c2.z * inv;
      const F32 trace = r00 + r11 + r22;
      Point4F q;
      if (trace > 0.0f)
      {
         const F32 k = mSqrt(trace + 1.0f) * 2.0f;
         q.set((r21 - r12) / k, (r02 - r20) / k, (r10 - r01) / k, 0.25f * k);
      }
      else if (r00 > r11 && r00 > r22)
      {
         const F32 k = mSqrt(1.0f + r00 - r11 - r22) * 2.0f;
         q.set(0.25f * k, (r01 + r10) / k, (r02 + r20) / k, (r21 - r12) / k);
      }
      else if (r11 > r22)
      {
         const F32 k = mSqrt(1.0f + r11 - r00 - r22) * 2.0f;
         q.set((r01 + r10) / k, 0.25f * k, (r12 + r21) / k, (r02 - r20) / k);
      }
      else
      {
         const F32 k = mSqrt(1.0f + r22 - r00 - r11) * 2.0f;
         q.set((r02 + r20) / k, (r12 + r21) / k, 0.25f * k, (r10 - r01) / k);
      }
      const F32 n = mSqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
      real = q * (1.0f / n);

      const Point3F t = m.getPosition();
      const Point4F d = qmul(Point4F(t.x, t.y, t.z, 0.0f), real);
      dual = d * 0.5f;
   }

   /// For the bone array the shaders read (a float4x3 / mat4x3 per bone):
   /// row 0 the real part, row 1 the dual part, row 2 (scale, 0, 0, 0).
   void pack(MatrixF& out) const
   {
      F32* m = (F32*)out;
      m[0] = real.x;  m[1] = real.y;  m[2] = real.z;  m[3] = real.w;
      m[4] = dual.x;  m[5] = dual.y;  m[6] = dual.z;  m[7] = dual.w;
      m[8] = scale;   m[9] = 0.0f;    m[10] = 0.0f;   m[11] = 0.0f;
      m[12] = 0.0f;   m[13] = 0.0f;   m[14] = 0.0f;   m[15] = 1.0f;
   }
};

/// One vertex's bones blended: add() each with its weight, then finish().
/// A bone whose rotation points away from the first one's (q and -q are the
/// same rotation) is added as -q, so the blend never goes the long way round.
struct TSDualQuatBlend
{
   Point4F real;
   Point4F dual;
   F32 scale;
   Point3F trans;
   bool first;

   TSDualQuatBlend() : real(0, 0, 0, 0), dual(0, 0, 0, 0), scale(0.0f), trans(0, 0, 0), first(true) {}

   inline void add(const TSDualQuat& q, F32 weight)
   {
      F32 w = weight;
      if (first)
         first = false;
      else if (q.real.x * real.x + q.real.y * real.y + q.real.z * real.z + q.real.w * real.w < 0.0f)
         w = -w;
      real += q.real * w;
      dual += q.dual * w;
      scale += q.scale * weight;
   }

   /// Normalize, and work out the translation the dual part holds:
   /// t = 2 (w_r d.xyz - w_d r.xyz + r.xyz x d.xyz). False with no bones.
   inline bool finish()
   {
      const F32 n = mSqrt(real.x * real.x + real.y * real.y + real.z * real.z + real.w * real.w);
      if (!(n > 0.0f))
         return false;
      real /= n;
      dual /= n;
      const Point3F r(real.x, real.y, real.z), d(dual.x, dual.y, dual.z);
      trans = (d * real.w - r * dual.w + mCross(r, d)) * 2.0f;
      return true;
   }

   inline Point3F mulP(const Point3F& p) const { return TSDualQuat::rotate(real, p * scale) + trans; }

   /// A direction (a normal or tangent): rotated, and flipped by a mirrored blend as MatrixF::mulV
   /// flips it; normalize afterwards.
   inline Point3F mulV(const Point3F& v) const
   {
      const Point3F r = TSDualQuat::rotate(real, v);
      return scale < 0.0f ? -r : r;
   }
};

#endif // _TSDUALQUAT_H_
