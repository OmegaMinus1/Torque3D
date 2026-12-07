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

// Ray traced GI, pass 3: the volume's irradiance at each G-buffer pixel,
// for the probe pass to use in place of its cubemaps' diffuse.
//    rgb  irradiance, sRGB encoded as the probes' cubemaps hold it
//    a    how much of it to use: 0 for the sky and outside the volume,
//         fading in over the volume's outermost cell
// debugMode 1 writes it opaque, for viewing; 2 shows the irradiance atlas
// stretched over the view, 3 which probes are in use (white) or inside
// geometry (red).

#include "rtCommon.hlsl"

Texture2D deferredTex : register(t0);

#define GI_SAMPLE_VOLUME
#define GI_IRRADIANCE_REGISTER t1
#define GI_DISTANCE_REGISTER t2
#define GI_OFFSETS_REGISTER t3
#define GI_SAMPLER_REGISTER s2
#include "rtGIVolume.hlsl"

RWTexture2D<float4> outTex : register(u0);

uniform int debugMode;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);
   if (debugMode == 2 || debugMode == 3)
   {
      const float2 uv = (float2(id.xy) + 0.5) / viewport.zw;
      const float4 a = giIrradiance.SampleLevel(giSampler, uv, 0);
      outTex[tp] = debugMode == 2 ? float4(a.rgb, 1.0) : float4(1.0, a.a, a.a, 1.0);
      return;
   }
   const float4 g = deferredTex.Load(int3(tp, 0));
   const float depth = gbufferDepth(g);
   if (isSky(depth))
   {
      outTex[tp] = debugMode != 0 ? float4(0, 0, 0, 1) : 0;
      return;
   }
   const float3 N = gbufferNormal(g);
   float distance;
   const float3 P = pixelPosition(id.xy, depth, distance);
   const float3 V = normalize(eyePosWorld - P);
   float4 gi = giSampleVolume(P, N, V);
   gi.rgb = giToGamma(gi.rgb);
   if (debugMode != 0)
      gi = float4(gi.rgb * gi.a, 1.0);
   outTex[tp] = gi;
}
