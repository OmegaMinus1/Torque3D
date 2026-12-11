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


// The path tracer's camera rays and nothing else, for timing (debug 9): each
// pixel's ray through both structures, cut-outs tested as the trace does,
// its hit distance written out. The path tracer's own kernel is large enough
// to run few rays at a time; this one shows what the structures alone cost.

#include "rtCommon.hlsl"

SamplerState materialSampler : register(s0);
#define RT_SAMPLER materialSampler
#define RT_TRANSLUCENT_HITS
#include "rtScene.hlsl"

RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
RWTexture2D<float4> accumTex : register(u0);
uniform int benchOpaque;   // 1: every triangle taken as opaque (no cut-out tests)

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   float along;
   RayDesc ray;
   ray.Origin = eyePosWorld;
   ray.Direction = pixelRay(id.xy, along);
   ray.TMin = 0.0;
   ray.TMax = 1e5;
   RTTraceHit h;
   rtAcceptTranslucent = true;
   if (benchOpaque != 0)
      RT_TRACE_CLOSEST(RAY_FLAG_FORCE_OPAQUE, 0xFB, ray, h)
   else
      RT_TRACE_CLOSEST(RAY_FLAG_NONE, 0xFB, ray, h)
   const float t = h.hit ? h.t : -1.0;
   accumTex[texel(id.xy)] = float4(t, t, t, 1.0);
}
