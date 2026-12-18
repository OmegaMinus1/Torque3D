//-----------------------------------------------------------------------------
// Copyright (c) Torque3D contributors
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

// Light scattered by a hair fibre, after Chiang, Bitterli, Tappan and Burley,
// "A Practical and Controllable Hair and Fur Model for Production Path
// Tracing" (EGSR 2016), which builds on Marschner et al. 2003 and d'Eon et
// al. 2011. A fibre is a rough dielectric cylinder (index 1.55) whose inside
// absorbs: light leaves it reflected off the surface (R), through it (TT),
// after one inner reflection (TRT), and by longer paths (the residual).
// Each lobe is a longitudinal part (around the fibre's axis, by angle from
// its normal plane) times an azimuthal part (around it), times how much of
// the light takes that path.
//
// The fibre's frame: x along it, y toward the viewer square to x, z = x * y.
// The hit's offset across the fibre, h in -1..1, is the sine of the angle
// between the surface normal and y, signed so the R lobe leaves at -2 asin h.
//
// rtHairEval gives the scattering times the cosine (what multiplies the
// incoming light); rtHairSample picks a direction by it.

#ifndef RT_HAIR_HLSL
#define RT_HAIR_HLSL

#define RT_HAIR_ETA 1.55
// Absorption beyond Chiang et al.'s fit for a colour (see rtHairParams).
#define RT_HAIR_ABSORB 1.4
// The cuticle's scales tilt the lobes by about this (2 degrees, radians).
#define RT_HAIR_TILT 0.0349066

static const float RT_HAIR_PI = 3.14159265;

/// A fibre's optics, from its material.
struct RTHair
{
   float3 sigmaA;     // absorption across the fibre's diameter
   float4 v;          // the longitudinal variances of R, TT, TRT and the residual
   float s;           // the azimuthal logistic's scale
   float3 sin2k;      // sin and cos of the tilt, twice it and four times it
   float3 cos2k;
};

/// @a color: the hair's colour (linear, what it looks like in diffuse
/// light); @a betaM, @a betaN: its longitudinal and azimuthal roughness,
/// 0-1. The colour sets the absorption by Chiang et al.'s fit.
RTHair rtHairParams(float3 color, float betaM, float betaN)
{
   RTHair H;
   betaM = clamp(betaM, 0.05, 1.0);
   betaN = clamp(betaN, 0.05, 1.0);
   const float bn2 = betaN * betaN, bn3 = bn2 * betaN;
   const float d = 5.969 - 0.215 * betaN + 2.532 * bn2 - 10.73 * bn3 + 5.574 * bn2 * bn2 + 0.245 * bn3 * bn2;
   const float3 l = log(clamp(color, 1e-3, 0.999)) / d;
   // The fit is for a deep volume of fibres; strands as drawn lie a few deep
   // over the scalp, scatter less among themselves and read lighter and
   // pinker than the colour (than cards painted with it): absorb more.
   H.sigmaA = l * l * RT_HAIR_ABSORB;
   const float v0 = 0.726 * betaM + 0.812 * betaM * betaM + 3.7 * pow(betaM, 20.0);
   H.v.x = v0 * v0;
   H.v.y = 0.25 * H.v.x;
   H.v.z = 4.0 * H.v.x;
   H.v.w = H.v.z;
   H.s = 0.626657069 * (0.265 * betaN + 1.194 * bn2 + 5.372 * pow(betaN, 22.0));   // sqrt(pi / 8)
   H.sin2k.x = sin(RT_HAIR_TILT);
   H.cos2k.x = sqrt(max(1.0 - H.sin2k.x * H.sin2k.x, 0.0));
   H.sin2k.y = 2.0 * H.cos2k.x * H.sin2k.x;
   H.cos2k.y = H.cos2k.x * H.cos2k.x - H.sin2k.x * H.sin2k.x;
   H.sin2k.z = 2.0 * H.cos2k.y * H.sin2k.y;
   H.cos2k.z = H.cos2k.y * H.cos2k.y - H.sin2k.y * H.sin2k.y;
   return H;
}

float rtHairI0(float x)
{
   float val = 0.0, x2i = 1.0, ifact = 1.0, i4 = 1.0;
   [unroll]
   for (int i = 0; i < 10; i++)
   {
      if (i > 1)
         ifact *= i;
      val += x2i / (i4 * ifact * ifact);
      x2i *= x * x;
      i4 *= 4.0;
   }
   return val;
}

float rtHairLogI0(float x)
{
   if (x > 12.0)
      return x + 0.5 * (-log(2.0 * RT_HAIR_PI) + log(1.0 / x) + 1.0 / (8.0 * x));
   return log(rtHairI0(x));
}

/// The longitudinal lobe of variance v.
float rtHairMp(float cosI, float cosO, float sinI, float sinO, float v)
{
   const float a = cosI * cosO / v;
   const float b = sinI * sinO / v;
   if (v <= 0.1)
      return exp(rtHairLogI0(a) - b - 1.0 / v + 0.6931 + log(1.0 / (2.0 * v)));
   return exp(-b) * rtHairI0(a) / (sinh(1.0 / v) * 2.0 * v);
}

/// Fresnel reflectance from outside into a dielectric of index eta.
float rtHairFresnel(float cosI, float eta)
{
   cosI = saturate(cosI);
   const float sinT = sqrt(max(1.0 - cosI * cosI, 0.0)) / eta;
   if (sinT >= 1.0)
      return 1.0;
   const float cosT = sqrt(max(1.0 - sinT * sinT, 0.0));
   const float par = (eta * cosI - cosT) / (eta * cosI + cosT);
   const float perp = (cosI - eta * cosT) / (cosI + eta * cosT);
   return 0.5 * (par * par + perp * perp);
}

float rtHairLogistic(float x, float s)
{
   x = abs(x);
   const float e = exp(-x / s);
   return e / (s * (1.0 + e) * (1.0 + e));
}

float rtHairLogisticCdf(float x, float s)
{
   return 1.0 / (1.0 + exp(-x / s));
}

/// The azimuthal lobe: a logistic trimmed to -pi..pi around where path p leaves.
float rtHairNp(float phi, int p, float s, float gammaO, float gammaT)
{
   float dphi = phi - (2.0 * p * gammaT - 2.0 * gammaO + p * RT_HAIR_PI);
   dphi -= 2.0 * RT_HAIR_PI * round(dphi / (2.0 * RT_HAIR_PI));
   return rtHairLogistic(dphi, s) / (rtHairLogisticCdf(RT_HAIR_PI, s) - rtHairLogisticCdf(-RT_HAIR_PI, s));
}

/// How much light takes each path (R, TT, TRT, the rest), for a ray at
/// offset h whose angle from the fibre's normal plane has cosine cosO;
/// T is what one crossing of the fibre lets through.
void rtHairAp(float cosO, float h, float3 T, out float3 ap[4])
{
   const float cosGammaO = sqrt(max(1.0 - h * h, 0.0));
   const float f = rtHairFresnel(cosO * cosGammaO, RT_HAIR_ETA);
   ap[0] = f;
   ap[1] = (1.0 - f) * (1.0 - f) * T;
   ap[2] = ap[1] * T * f;
   ap[3] = ap[2] * f * T / max(1.0 - T * f, 1e-4);
}

/// The fibre's frame at a hit seen from wo: x along it (T), y, z (see top).
/// False where it can't be made (wo along the fibre).
bool rtHairFrame(float3 N, float3 T, float3 wo, out float3 x, out float3 y, out float3 z, out float h)
{
   x = 0;
   y = 0;
   z = 0;
   h = 0;
   if (dot(T, T) < 1e-12)
      return false;
   x = normalize(T);
   const float3 perp = wo - x * dot(wo, x);
   if (dot(perp, perp) < 1e-10)
      return false;
   y = normalize(perp);
   z = cross(x, y);
   const float3 n = N - x * dot(N, x);
   h = dot(n, n) > 1e-10 ? clamp(-dot(normalize(n), z), -0.999, 0.999) : 0.0;
   return true;
}

/// A strand hit's normal as the round strand has it where the ray crossed:
/// facing the viewer (toward V), its offset across the strand (Chiang's h)
/// the hit's. N points out of the axis toward the hit; offset is the hit's
/// distance from the axis over the radius there (rtGetSurface's
/// fibreOffset): 1 on a curve's round surface, less inside the strand,
/// where triangle ribbons are hit. Seen across the strand, every point of
/// the ray inside it lies the same way off the axis, so a ribbon's hit
/// gives h exactly.
float3 rtHairViewNormal(float3 N, float3 T, float3 V, float offset)
{
   float3 x, y, z;
   float h;
   if (!rtHairFrame(N, T, V, x, y, z, h))
      return N;
   const float3 n = N - x * dot(N, x);
   h = dot(n, n) > 1e-10 ? clamp(-dot(normalize(n), z) * offset, -0.999, 0.999) : 0.0;
   return normalize(y * sqrt(1.0 - h * h) - z * h);
}

/// What the cuticle's tilt does to the view's angle for path p.
void rtHairTilt(RTHair H, int p, float sinO, float cosO, out float sinOp, out float cosOp)
{
   if (p == 0)
   {
      sinOp = sinO * H.cos2k.y - cosO * H.sin2k.y;
      cosOp = cosO * H.cos2k.y + sinO * H.sin2k.y;
   }
   else if (p == 1)
   {
      sinOp = sinO * H.cos2k.x + cosO * H.sin2k.x;
      cosOp = cosO * H.cos2k.x - sinO * H.sin2k.x;
   }
   else
   {
      sinOp = sinO * H.cos2k.z + cosO * H.sin2k.z;
      cosOp = cosO * H.cos2k.z - sinO * H.sin2k.z;
   }
   cosOp = abs(cosOp);
}

/// The angles the paths through the fibre take: the refracted ray's
/// azimuth (gammaT) and what one crossing lets through.
void rtHairInside(RTHair H, float sinO, float cosO, float h, out float gammaT, out float3 T)
{
   const float sinT = sinO / RT_HAIR_ETA;
   const float cosT = sqrt(max(1.0 - sinT * sinT, 0.0));
   const float etap = sqrt(max(RT_HAIR_ETA * RT_HAIR_ETA - sinO * sinO, 0.0)) / max(cosO, 1e-4);
   const float sinGammaT = clamp(h / etap, -1.0, 1.0);
   const float cosGammaT = sqrt(max(1.0 - sinGammaT * sinGammaT, 0.0));
   gammaT = asin(sinGammaT);
   T = exp(-H.sigmaA * (2.0 * cosGammaT / max(cosT, 1e-4)));
}

/// Scattering from wi toward wo, times the cosine: light from wi of
/// radiance Li leaves toward wo as Li times this.
float3 rtHairEval(RTHair H, float3 N, float3 T, float3 wo, float3 wi)
{
   float3 x, y, z;
   float h;
   if (!rtHairFrame(N, T, wo, x, y, z, h))
      return 0;
   const float sinO = clamp(dot(wo, x), -1.0, 1.0);
   const float cosO = sqrt(max(1.0 - sinO * sinO, 0.0));
   const float sinI = clamp(dot(wi, x), -1.0, 1.0);
   const float cosI = sqrt(max(1.0 - sinI * sinI, 0.0));
   const float phi = atan2(dot(wi, z), dot(wi, y));
   const float gammaO = asin(h);
   float gammaT;
   float3 Tr;
   rtHairInside(H, sinO, cosO, h, gammaT, Tr);
   float3 ap[4];
   rtHairAp(cosO, h, Tr, ap);
   float3 sum = 0;
   [unroll]
   for (int p = 0; p < 3; p++)
   {
      float sinOp, cosOp;
      rtHairTilt(H, p, sinO, cosO, sinOp, cosOp);
      sum += rtHairMp(cosI, cosOp, sinI, sinOp, H.v[p]) * ap[p] * rtHairNp(phi, p, H.s, gammaO, gammaT);
   }
   sum += rtHairMp(cosI, cosO, sinI, sinO, H.v.w) * ap[3] / (2.0 * RT_HAIR_PI);
   return max(sum, 0.0);
}

/// Picks a direction wi to continue a path that met the fibre from wo,
/// with four uniform randoms. Returns rtHairEval for it (0 if none), and
/// its density over solid angle in pdf.
float3 rtHairSample(RTHair H, float3 N, float3 T, float3 wo, float4 u, out float3 wi, out float pdf)
{
   wi = wo;
   pdf = 0.0;
   float3 x, y, z;
   float h;
   if (!rtHairFrame(N, T, wo, x, y, z, h))
      return 0;
   const float sinO = clamp(dot(wo, x), -1.0, 1.0);
   const float cosO = sqrt(max(1.0 - sinO * sinO, 0.0));
   const float gammaO = asin(h);
   float gammaT;
   float3 Tr;
   rtHairInside(H, sinO, cosO, h, gammaT, Tr);
   // Each path by its share of the light (in grey).
   float3 ap[4];
   rtHairAp(cosO, h, Tr, ap);
   float w[4];
   float total = 0.0;
   [unroll]
   for (int k = 0; k < 4; k++)
   {
      w[k] = dot(ap[k], 1.0 / 3.0);
      total += w[k];
   }
   if (total <= 0.0)
      return 0;
   int p = 3;
   float c = u.x * total;
   [unroll]
   for (int j = 0; j < 3; j++)
   {
      if (p == 3 && c < w[j])
         p = j;
      else if (p == 3)
         c -= w[j];
   }

   // Its longitudinal lobe, then its azimuth.
   float sinOp = sinO, cosOp = cosO;
   if (p < 3)
      rtHairTilt(H, p, sinO, cosO, sinOp, cosOp);
   const float v = H.v[p];
   const float u1 = max(u.y, 1e-5);
   const float cosTheta = 1.0 + v * log(u1 + (1.0 - u1) * exp(-2.0 / v));
   const float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
   const float cosPhi = cos(2.0 * RT_HAIR_PI * u.z);
   const float sinI = clamp(-cosTheta * sinOp + sinTheta * cosPhi * cosOp, -1.0, 1.0);
   const float cosI = sqrt(max(1.0 - sinI * sinI, 0.0));
   float dphi;
   if (p < 3)
   {
      const float lo = rtHairLogisticCdf(-RT_HAIR_PI, H.s);
      const float k = rtHairLogisticCdf(RT_HAIR_PI, H.s) - lo;
      const float t = clamp(-H.s * log(1.0 / (u.w * k + lo) - 1.0), -RT_HAIR_PI, RT_HAIR_PI);
      dphi = 2.0 * p * gammaT - 2.0 * gammaO + p * RT_HAIR_PI + t;
   }
   else
      dphi = 2.0 * RT_HAIR_PI * u.w;
   wi = x * sinI + y * (cosI * cos(dphi)) + z * (cosI * sin(dphi));

   // The density: every path's lobes at wi, by their shares.
   [unroll]
   for (int q = 0; q < 3; q++)
   {
      float sq, cq;
      rtHairTilt(H, q, sinO, cosO, sq, cq);
      pdf += rtHairMp(cosI, cq, sinI, sq, H.v[q]) * (w[q] / total) * rtHairNp(dphi, q, H.s, gammaO, gammaT);
   }
   pdf += rtHairMp(cosI, cosO, sinI, sinO, H.v.w) * (w[3] / total) / (2.0 * RT_HAIR_PI);
   return rtHairEval(H, N, T, wo, wi);
}

#endif // RT_HAIR_HLSL
