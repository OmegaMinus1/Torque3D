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

// The path traced view's denoiser and resolve (RTPathTrace), one kernel per
// define:
//
//    PT_DEMOD    divides the average by the base colour, so the filter blurs
//                light and not texture, and pulls each pixel down to twice
//                the brightest of its neighbours (fireflies); alpha is its
//                luminance then, which every step keeps
//    PT_ATROUS   one step of an edge-aware a-trous blur (B3 kernel, 5x5,
//                taps stepSize apart), kept from crossing edges in normal,
//                distance, light and base colour. The light compared is the
//                unblurred one in alpha: compared after earlier steps, a
//                pixel they darkened a little preferred darker neighbours
//                the next, and a small real shadow grew into a blotch
//                gridded by the steps.
//    PT_RESOLVE  multiplies the base colour back in (the average comes
//                premultiplied by coverage, god rays over the sky added);
//                alpha is how much of the pixel's samples met something
//                (the raster's sky shows through the rest)
//    PT_FILL     rotating pixels, before every pixel of a block has had its
//                turn: the ones still waiting take the average, guide and
//                base colour of the traced one in their block nearest them
//                in the raster's depth (coverage as a fraction; their own
//                first turn starts over from it)
//    PT_REPROJECT  the camera moved: each pixel takes the average of where
//                its surface (the raster's depth) was in last frame's view,
//                where the raster saw the same surface there then,
//                its samples capped (historyCap) so new ones count; the rest
//                start over. Reads the last frame's set, writes this one's.
//    PT_UPSCALE  the resolve, from a picture traced at half or quarter
//                resolution up to the view's: each pixel takes the traced
//                ones around it weighted by how well their first hits match
//                the raster's depth and normal there (so light doesn't bleed
//                across edges), and texture detail finer than a traced
//                pixel from the raster's base colour where the two see the
//                same surface
//
// The filter softens as samples gather; the C++ side runs fewer steps, then
// none.

#include "rtCommon.hlsl"

#if defined(PT_FILL)
RWTexture2D<float4> accumTex : register(u0);
RWTexture2D<float4> guideTex : register(u1);
RWTexture2D<float4> albedoTex : register(u2);
Texture2D<float4> deferredTex : register(t4);
#elif defined(PT_REPROJECT)
Texture2D<float4> prevAccumTex : register(t0);
Texture2D<float4> prevGuideTex : register(t1);
Texture2D<float4> prevAlbedoTex : register(t2);
Texture2D<float4> prevCountTex : register(t3);     // samples, the raster's linear depth then (-1 sky)
Texture2D<float4> deferredTex : register(t4);
RWTexture2D<float4> accumOut : register(u0);
RWTexture2D<float4> guideOut : register(u1);
RWTexture2D<float4> albedoOut : register(u2);
RWTexture2D<float4> countOut : register(u3);
Texture2D<float4> velocityTex : register(t5);      // RTMotion: where each view pixel was, moving objects too
uniform int haveVelocity;
uniform float4x4 prevWorldToScreen;
uniform float3 prevEye;
uniform float4 fullViewport;
uniform int upScale;
uniform float historyCap;
uniform float objectCap;       // the cap near what moved (other than the camera), in its sun shadow too
uniform float3 toSun;
uniform uint2 rtMovingBoxes;
uniform int rtMovingCount;     // 0 nothing else moved; -1 too many to list: the object cap everywhere
uniform int viewModelMoved;    // the first person weapon and arms moved in the world (the camera turned, the player walked)
#else
Texture2D<float4> colorTex : register(t0);    // demod/resolve: the average; a-trous: the last step
Texture2D<float4> guideTex : register(t1);    // normal, distance (w -1 for the sky)
Texture2D<float4> albedoTex : register(t2);
Texture2D<float4> accumTex : register(t3);    // resolve: the average, for its coverage
RWTexture2D<float4> outTex : register(u0);
Texture2D<float4> countTex : register(t6);    // resolve/upscale/a-trous: each pixel's samples (not rotating) in x
#endif

uniform int stepSize;
uniform float sigmaL;
uniform int pixelCounts;       // a-trous: pixels' own counts in countTex (they differ once reprojected)
uniform float totalSamples;
uniform int demodulated;       // resolve: the input is divided by the base colour
uniform int rotateScale;       // rotating pixels: the block's size (over 1), frames traced, samples a turn
uniform int rotateFrames;
uniform int samplesPerTurn;

// With rotating pixels, the samples a pixel has had (0 if still waiting
// for its first turn); otherwise totalSamples.
float pixelSamples(int2 pixel)
{
   if (rotateScale <= 1)
      return totalSamples;
   const uint area = (uint)(rotateScale * rotateScale);
   const uint k = rotatePhase(uint2(pixel) % (uint)rotateScale, (uint)rotateScale);
   const uint turns = (uint)rotateFrames > k ? ((uint)rotateFrames - k - 1) / area + 1 : 0;
   return float(turns * (uint)samplesPerTurn);
}

#if defined(PT_UPSCALE) || defined(PT_RESOLVE)
Texture2D<float4> deferredTex : register(t4);    // the raster's normal and depth, at the view's size
#endif
#ifdef PT_UPSCALE
Texture2D<float4> rasterColorTex : register(t5); // and its base colour (sRGB target: linear here)
uniform float4 lowViewport;    // the traced view in the traced textures
uniform int upScale;           // 2 or 4
#endif

#if defined(PT_UPSCALE) || defined(PT_RESOLVE)
// Over the scene by coverage, except where the raster drew a surface: there the
// picture is whole. A pixel of an alpha-tested leaf just uncovered has had few
// samples, and the ones that passed the leaf lower its coverage; by coverage the
// raster behind (the sky) showed through it until enough had gathered. There the
// average is the light of the samples that met something, so it's divided back
// out of the coverage. A pixel none has met yet keeps showing the raster.
float4 overRaster(float3 rgb, float coverage, bool rasterSky)
{
   coverage = saturate(coverage);
   if (rasterSky || coverage <= 0.0)
      return float4(rgb, coverage);
   return float4(rgb / coverage, 1.0);
}
#endif

#if !defined(PT_FILL) && !defined(PT_REPROJECT)
float3 albedoOf(int2 p)
{
   return max(pow(abs(albedoTex.Load(int3(p, 0)).rgb), 2.2), 0.02);
}
#endif

float luma(float3 c)
{
   return dot(c, float3(0.2126, 0.7152, 0.0722));
}

int2 clampToView(int2 p)
{
   return clamp(p, int2(viewport.xy), int2(viewport.xy + viewport.zw) - 1);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);

#if defined(PT_FILL)
   if (pixelSamples(int2(id.xy)) > 0.0)
      return;
   const uint scale = (uint)rotateScale;
   const int2 block = int2(id.xy) - int2(id.xy % scale);
   const float dp = gbufferDepth(deferredTex.Load(int3(tp, 0)));
   float best = -1.0;
   int2 from = tp;
   float fromSamples = 1.0;
   for (uint i = 0; i < scale * scale; i++)
   {
      const int2 q = block + int2(i % scale, i / scale);
      const float n = pixelSamples(q);
      if (n <= 0.0 || !inViewport(uint2(q)))
         continue;
      const float dq = gbufferDepth(deferredTex.Load(int3(texel(q), 0)));
      const float w = exp(-abs(dq - dp) / (0.02 * dp + 1e-4));
      if (w > best)
      {
         best = w;
         from = texel(q);
         fromSamples = n;
      }
   }
   if (best < 0.0)
      return;
   const float4 a = accumTex[from];
   accumTex[tp] = float4(a.rgb, a.a / fromSamples);
   guideTex[tp] = guideTex[from];
   albedoTex[tp] = albedoTex[from];

#elif defined(PT_DEMOD)
   const float4 c = colorTex.Load(int3(tp, 0));
   const bool sky = guideTex.Load(int3(tp, 0)).w < 0.0;
   float3 d = sky ? c.rgb : c.rgb / albedoOf(tp);
   float brightest = 0.0;
   for (int y = -1; y <= 1; y++)
   {
      for (int x = -1; x <= 1; x++)
      {
         if (x == 0 && y == 0)
            continue;
         const int2 q = clampToView(tp + int2(x, y));
         const float3 n = colorTex.Load(int3(q, 0)).rgb;
         brightest = max(brightest, luma(guideTex.Load(int3(q, 0)).w < 0.0 ? n : n / albedoOf(q)));
      }
   }
   const float l = luma(d);
   if (l > 2.0 * brightest && l > 0.0)
      d *= 2.0 * brightest / l;
   // The filter's targets are half floats: past 65504 a value is infinite,
   // and the weights it meets NaN, a black square the size of the blur.
   d = clamp(d, 0.0, 16384.0);
   // Alpha: the pixel's own count, for the a-trous steps (one read here, not
   // one a tap there); they take the luminance from the colour itself.
   outTex[tp] = float4(d, pixelCounts != 0 ? max(countTex.Load(int3(tp, 0)).x, 1.0) : 1.0);

#elif defined(PT_ATROUS)
   static const float kernel[5] = { 1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0 };
   const float4 c = colorTex.Load(int3(tp, 0));
   const float4 g = guideTex.Load(int3(tp, 0));
   if (g.w < 0.0)
   {
      outTex[tp] = c;      // the sky: nothing to blur
      return;
   }
   const float3 a = albedoTex.Load(int3(tp, 0)).rgb;
   const float lc = luma(c.rgb);
   // Where pixels have their own counts (kept as the camera moves), a pixel
   // just uncovered has a sample or two among neighbours with many: its
   // luminance tolerance follows its own count, and neighbours weigh by
   // theirs, so it borrows from the settled ones. Equal counts (a still
   // view) change nothing.
   const float sigma = pixelCounts != 0 ? 0.8 / sqrt(sqrt(c.a)) : sigmaL;
   float3 sum = 0;
   float wsum = 0;
   for (int y = -2; y <= 2; y++)
   {
      for (int x = -2; x <= 2; x++)
      {
         const int2 q = tp + int2(x, y) * stepSize;
         if (any(q < int2(viewport.xy)) || any(q >= int2(viewport.xy + viewport.zw)))
            continue;
         const float4 gq = guideTex.Load(int3(q, 0));
         if (gq.w < 0.0)
            continue;
         const float4 cq = colorTex.Load(int3(q, 0));
         const float wn = pow(saturate(dot(g.xyz, gq.xyz)), 64.0);
         const float wd = exp(-abs(g.w - gq.w) / (0.02 * g.w * stepSize + 0.001));
         const float lq = luma(cq.rgb);
         const float wl = exp(-abs(lc - lq) / (sigma * (lc + lq) * 0.5 + 1e-3));
         const float3 da = abs(a - albedoTex.Load(int3(q, 0)).rgb);
         const float wa = exp(-4.0 * (da.x + da.y + da.z));
         const float wc = cq.a;
         const float w = kernel[x + 2] * kernel[y + 2] * wn * wd * wl * wa * wc;
         sum += cq.rgb * w;
         wsum += w;
      }
   }
   outTex[tp] = float4(wsum > 0.0 ? sum / wsum : c.rgb, c.a);

#elif defined(PT_RESOLVE)
   const float4 c = colorTex.Load(int3(tp, 0));
   const bool sky = guideTex.Load(int3(tp, 0)).w < 0.0;
   const float3 rgb = demodulated != 0 && !sky ? c.rgb * albedoOf(tp) : c.rgb;
   const float coverage = demodulated != 0 ? accumTex.Load(int3(tp, 0)).a : c.a;
   // A pixel filled while it waits for its turn holds its coverage as a
   // fraction already.
   const float n = rotateScale > 1 ? pixelSamples(int2(id.xy)) : countTex.Load(int3(tp, 0)).x;
   outTex[tp] = overRaster(rgb, n > 0.0 ? coverage / n : coverage, isSky(gbufferDepth(deferredTex.Load(int3(tp, 0)))));

#elif defined(PT_UPSCALE)
   const float4 gb = deferredTex.Load(int3(tp, 0));
   const float depth = gbufferDepth(gb);
   const bool rasterSky = isSky(depth);
   float along;
   pixelRay(id.xy, along);
   const float dist = depth * nearFar.y / along;
   const float3 N = gbufferNormal(gb);

   // Where this pixel's centre falls among the traced ones.
   const float2 lp = (float2(id.xy) + 0.5) / float(upScale) - 0.5;
   const int2 l0 = int2(floor(lp));
   const float2 f = lp - float2(l0);
   const int2 lmax = int2(lowViewport.zw) - 1;
   float3 color = 0;
   float coverage = 0;
   float wsum = 0;
   float match = 0;            // how well the traced ones used see this surface (weighted)
   // 4x4 around it: bilinear weights on the inner 2x2, a little reach past
   // so an edge pixel finds its own surface when its 2x2 has none.
   for (int y = -1; y <= 2; y++)
   {
      for (int x = -1; x <= 2; x++)
      {
         const int2 q = clamp(l0 + int2(x, y), int2(0, 0), lmax);
         const int2 lq = q + int2(lowViewport.xy);
         const float bx = x == 0 ? 1.0 - f.x : (x == 1 ? f.x : 0.0);
         const float by = y == 0 ? 1.0 - f.y : (y == 1 ? f.y : 0.0);
         const float wb = bx * by + 0.01;   // the outer ring counts only where nothing nearer matches
         const float4 g = guideTex.Load(int3(lq, 0));
         const bool sky = g.w < 0.0;
         float w;
         // Sky and ground never stand in for each other while either kind is
         // near: the sky's samples hold only the air's light, no coverage.
         if (rasterSky || sky)
            w = wb * (rasterSky == sky ? 1.0 : 1e-6);
         else
         {
            const float wd = exp(-abs(dist - g.w) / (0.02 * dist + 0.05));
            const float wn = pow(saturate(dot(N, g.xyz)), 8.0);
            w = wb * (wd * wn + 1e-3);
            match += w * wd;
         }
         // Each one's light in its own base colour, then averaged: light
         // divided by one colour and multiplied by another blows out.
         const float4 c = colorTex.Load(int3(lq, 0));
         color += w * (demodulated != 0 && !sky ? c.rgb * albedoOf(lq) : c.rgb);
         coverage += w * (demodulated != 0 ? accumTex.Load(int3(lq, 0)).a : c.a) / max(countTex.Load(int3(lq, 0)).x, 1.0);
         wsum += w;
      }
   }
   color /= max(wsum, 1e-12);
   match /= max(wsum, 1e-12);
   coverage /= max(wsum, 1e-12);

   // Detail finer than a traced pixel: the raster's base colour here over
   // its average across a traced pixel's span (of the same surface), in
   // brightness only (the traced colour stays), and only as far as the
   // traced hits are the raster's surface (not water over its bed, say).
   float detail = 1.0;
   if (!rasterSky && match > 0.05)
   {
      const float3 here = rasterColorTex.Load(int3(tp, 0)).rgb;
      float3 avg = 0;
      float n = 0;
      const int h = upScale / 2;
      for (int y = -h; y < upScale - h; y++)
      {
         for (int x = -h; x < upScale - h; x++)
         {
            const int2 q = clampToView(tp + int2(x, y));
            const float qd = gbufferDepth(deferredTex.Load(int3(q, 0))) * nearFar.y / along;
            const float wq = exp(-abs(qd - dist) / (0.02 * dist + 0.05));
            avg += wq * rasterColorTex.Load(int3(q, 0)).rgb;
            n += wq;
         }
      }
      avg /= max(n, 1e-6);
      detail = lerp(1.0, clamp((luma(here) + 0.01) / (luma(avg) + 0.01), 0.25, 4.0), saturate(match));
   }
   const float3 rgb = color * detail;
   outTex[tp] = overRaster(rgb, coverage, rasterSky);

#elif defined(PT_REPROJECT)
   float along;
   const float3 dir = pixelRay(id.xy, along);
   // The raster's surface at this traced pixel's centre, looked up where it
   // was in last frame's view (RTMotion's velocity: moving objects carry
   // their history along); history there is kept where the raster saw the
   // same surface then (its linear depth matches). Raster against raster:
   // the traced first hits average cards and the ground behind them in
   // grass, and see water over its bed, where they'd never match.
   const int2 fp = clamp(int2(fullViewport.xy) + int2((float2(id.xy) + 0.5) * float(upScale)),
                         int2(fullViewport.xy), int2(fullViewport.xy + fullViewport.zw) - 1);
   const float depth = gbufferDepth(deferredTex.Load(int3(fp, 0)));
   const bool sky = isSky(depth);
   const float dist = depth * nearFar.y / along;
   const float3 P = eyePosWorld + dir * dist;
   bool havePrev = false;
   float2 pp = 0;
   float expect = 0.0;     // linear depth then, of the far plane
   if (haveVelocity != 0)
   {
      const float4 v = velocityTex.Load(int3(fp, 0));
      havePrev = v.w > 0.0;
      pp = (float2(fp - int2(fullViewport.xy)) + 0.5 + v.xy) / float(upScale) - 0.5;
      expect = v.z;
   }
   else
   {
      const float4 clip = mul(prevWorldToScreen, sky ? float4(dir, 0.0) : float4(P, 1.0));
      havePrev = clip.w > 1e-6;
      const float2 ndc = clip.xy / max(clip.w, 1e-6);
      pp = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * viewport.zw - 0.5;
      expect = clip.w / nearFar.y;
   }
   // Near something else that moved, or in its shadow from the sun: a short
   // history, so the change shows soon. A pixel on it gets its history from
   // where it was (above); its shadow and light around it from here.
   // Its distance from last frame's eye, about (along the ray it's on now).
   const float prevDist = expect * nearFar.y / along;
   float cap = historyCap;
   // On the first person weapon and arms while they move or animate (their
   // idle sway too): a short history, as on anything else moving, or the
   // still view gathers them smeared across their sway.
   if (viewModelMoved != 0 && !sky && dist <= PT_VIEW_REACH)
      cap = min(cap, objectCap);
   bool nearMoving = rtMovingCount < 0;
   if (rtMovingCount < 0)
      cap = min(cap, objectCap);
   else if (rtMovingCount > 0 && !sky)
   {
      const uint64_t boxes = (uint64_t(rtMovingBoxes.y) << 32) | uint64_t(rtMovingBoxes.x);
      for (int i = 0; i < rtMovingCount && cap > objectCap; i++)
      {
         float3 lo = vk::RawBufferLoad<float4>(boxes + uint64_t(i) * 32, 16).xyz;
         float3 hi = vk::RawBufferLoad<float4>(boxes + uint64_t(i) * 32 + 16, 16).xyz;
         const float pad = 0.5 * length(hi - lo) + 0.5;
         lo -= pad;
         hi += pad;
         // From P toward the sun, through the grown box?
         const float3 inv = 1.0 / (abs(toSun) > 1e-6 ? toSun : 1e-6);
         const float3 t0 = (lo - P) * inv, t1 = (hi - P) * inv;
         const float tNear = max(max(min(t0.x, t1.x), min(t0.y, t1.y)), min(t0.z, t1.z));
         const float tFar = min(min(max(t0.x, t1.x), max(t0.y, t1.y)), max(t0.z, t1.z));
         if (tFar >= max(tNear, 0.0))
         {
            cap = objectCap;
            nearMoving = true;
         }
      }
   }
   float4 acc = 0, alb = 0, gd = 0;
   float cnt = 0, wsum = 0, nearShare = 0, waterShare = 0;
   if (havePrev)
   {
      const int2 p0 = int2(floor(pp));
      const float2 f = pp - float2(p0);
      // Catmull-Rom over the 4x4 around it where all of them saw this
      // surface: bilinear, resampled every frame as the camera moves, blurs
      // the picture more each frame. Clamped to the inner four's range (no
      // halos). Near an edge (any of them didn't), bilinear over the inner
      // four that did.
      const float4 cx = float4(f.x * (-0.5 + f.x * (1.0 - 0.5 * f.x)), 1.0 + f.x * f.x * (-2.5 + 1.5 * f.x),
                               f.x * (0.5 + f.x * (2.0 - 1.5 * f.x)), f.x * f.x * (-0.5 + 0.5 * f.x));
      const float4 cy = float4(f.y * (-0.5 + f.y * (1.0 - 0.5 * f.y)), 1.0 + f.y * f.y * (-2.5 + 1.5 * f.y),
                               f.y * (0.5 + f.y * (2.0 - 1.5 * f.y)), f.y * f.y * (-0.5 + 0.5 * f.y));
      float3 cubicAcc = 0, cubicAlb = 0;
      float cubicW = 0;
      bool allValid = true;
      float3 loAcc = 1e30, hiAcc = -1e30, loAlb = 1e30, hiAlb = -1e30;
      for (int y = -1; y <= 2; y++)
      {
         for (int x = -1; x <= 2; x++)
         {
            const int2 q = p0 + int2(x, y);
            bool ok = all(q >= 0) && all(q < int2(viewport.zw));
            int3 lq = int3(0, 0, 0);
            float4 then = 0;
            if (ok)
            {
               lq = int3(q + int2(viewport.xy), 0);
               then = prevCountTex.Load(lq);
               ok = then.x > 0.0 &&
                    (sky ? then.y < 0.0 : then.y >= 0.0 && abs(then.y - expect) < 0.03 * expect + 0.05 / nearFar.y);
               // Near something that moved, the traced first hits must have
               // seen this surface too: the raster can be a frame apart from
               // the traced scene there, and what the traces saw in front of
               // it (a part sticking out) would linger.
               if (ok && nearMoving && !sky)
               {
                  const float w = prevGuideTex.Load(lq).w;
                  ok = w >= 0.0 && abs(w - prevDist) < 0.15 * prevDist + 0.05;
               }
               // While the weapon and arms move, history is kept only where it
               // met what the raster sees now: on a surface past them, history
               // that met them (their edge, where traced samples met them and
               // the raster saw the ground behind) would be dragged along it
               // as a dark trail (the sky too: dotted lines off the weapon).
               // On them, none: their swing is partly animation inside the
               // model, which the reprojection doesn't follow, so their
               // history would lay last frames' weapon under this one's, a
               // trailing copy as it swings.
               if (ok && viewModelMoved != 0)
                  ok = (sky || dist > PT_VIEW_REACH) && then.z <= 0.02;
               // Over the sky, history is carried by direction alone, as if
               // all of it were at infinity: samples that met something
               // nearer there (the edge of a branch the raster's pixel
               // centre missed) would be left behind in the sky as the view
               // moves on, dotted lines where the branch was. Only history
               // that met nothing is kept there.
               if (ok && sky)
                  ok = prevAlbedoTex.Load(lq).a <= 0.02 * then.x;
            }
            const bool inner = x >= 0 && x <= 1 && y >= 0 && y <= 1;
            if (!ok)
            {
               allValid = false;
               continue;
            }
            const float n = then.x;
            const float4 a = prevAccumTex.Load(lq);
            const float4 b = prevAlbedoTex.Load(lq);
            const float wc = cx[x + 1] * cy[y + 1];
            cubicAcc += wc * a.rgb;
            cubicAlb += wc * b.rgb;
            cubicW += wc;
            if (!inner)
               continue;
            loAcc = min(loAcc, a.rgb);
            hiAcc = max(hiAcc, a.rgb);
            loAlb = min(loAlb, b.rgb);
            hiAlb = max(hiAlb, b.rgb);
            const float w = (x == 0 ? 1.0 - f.x : f.x) * (y == 0 ? 1.0 - f.y : f.y) + 1e-4;
            acc += w * float4(a.rgb, a.a / n);     // hits as a share, scaled back below
            alb += w * float4(b.rgb, b.a / n);
            gd += w * prevGuideTex.Load(lq);
            nearShare += w * then.z;
            waterShare += w * then.w;
            cnt += w * n;
            wsum += w;
         }
      }
      if (allValid && wsum > 0.0 && cubicW > 1e-3)
      {
         // The colours sharp, the rest (hits, guide, count) as bilinear has them.
         acc.rgb = clamp(cubicAcc / cubicW, loAcc, hiAcc) * wsum;
         alb.rgb = clamp(cubicAlb / cubicW, loAlb, hiAlb) * wsum;
      }
   }
   // Uncovered (the weapon or arms were here a frame ago, or the view's
   // edge): nothing of this surface was seen here, so it starts over, and
   // a patch of fresh samples the shape of where they were stood out from
   // the gathered picture around it (smooth water most of all) until it
   // caught up. It starts from what its neighbours of the same surface
   // gathered (nearest ring of them that has any), worth one sample,
   // so its own samples soon take over.
   if (wsum <= 0.0 && havePrev && !sky && dist > PT_VIEW_REACH)
   {
      const float2 dirs[8] = { float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1),
                               float2(0.7071, 0.7071), float2(-0.7071, 0.7071),
                               float2(0.7071, -0.7071), float2(-0.7071, -0.7071) };
      for (float r = 4.0; r <= 64.0 && wsum <= 0.0; r *= 2.0)
      {
         for (int k = 0; k < 8; k++)
         {
            const int2 q = int2(floor(pp + dirs[k] * r + 0.5));
            if (any(q < 0) || any(q >= int2(viewport.zw)))
               continue;
            const int3 lq = int3(q + int2(viewport.xy), 0);
            const float4 then = prevCountTex.Load(lq);
            if (!(then.x > 0.0 && then.y >= 0.0 && then.z <= 0.02 &&
                  abs(then.y - expect) < 0.05 * expect + 0.05 / nearFar.y))
               continue;
            const float n = then.x;
            const float4 a = prevAccumTex.Load(lq);
            const float4 b = prevAlbedoTex.Load(lq);
            acc += float4(a.rgb, a.a / n);
            alb += float4(b.rgb, b.a / n);
            gd += prevGuideTex.Load(lq);
            waterShare += then.w;
            wsum += 1.0;
         }
      }
      cnt = wsum;                     // one sample's worth, once averaged
      nearShare = 0.0;
   }
   const float here = sky ? -1.0 : depth;
   if (wsum > 0.0)
   {
      acc /= wsum;
      alb /= wsum;
      gd /= wsum;
      const float n = min(cnt / wsum, cap);
      accumOut[tp] = float4(acc.rgb, acc.a * n);
      albedoOut[tp] = float4(alb.rgb, alb.a * n);
      guideOut[tp] = gd.w < 0.0 ? float4(0, 0, 0, -1) : float4(normalize(gd.xyz + float3(0, 0, 1e-6)), gd.w);
      countOut[tp] = float4(n, here, nearShare / wsum, waterShare / wsum);
   }
   else
   {
      accumOut[tp] = 0;
      albedoOut[tp] = 0;
      guideOut[tp] = float4(0, 0, 0, -1);
      countOut[tp] = float4(0, here, 0, 0);
   }
#endif
}
