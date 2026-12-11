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

// Where each G-buffer pixel was last frame (RTMotion, the #rtVelocity
// target), moved with the camera and with the object under it:
//    x, y  where the point was last frame minus where it is now, in pixels
//    z     its linear depth then (of the far plane), for disocclusion tests
//    w     1 where x, y and z hold; 0 where the point was behind the camera
//          or there is no last frame
// Sky pixels move with the camera's turn only. Readers go through
// rtPreviousPixel (rtMotion.hlsl).

#include "rtCommon.hlsl"
#include "rtMotion.hlsl"

// The scene is two structures (RTSceneManager): the static part, rebuilt only
// when the camera has gone far or something in it changed, and the part
// rebuilt every frame (characters, animated shapes, terrain). Rays trace both.
RaytracingAccelerationStructure rtScene : register(t0, space1);
RaytracingAccelerationStructure rtDynamicScene : register(t1, space1);
Texture2D deferredTex : register(t0);
RWTexture2D<float4> outTex : register(u0);

uniform float4x4 prevWorldToScreen;
uniform float3 prevEyePos;
uniform float3 prevCamForward;
uniform int historyValid;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
   if (!inViewport(id.xy))
      return;
   const int2 tp = texel(id.xy);
   if (historyValid == 0)
   {
      outTex[tp] = 0;
      return;
   }
   const float depth = gbufferDepth(deferredTex.Load(int3(tp, 0)));
   float3 prevPosition;
   float expected = 1.0;
   if (isSky(depth))
   {
      // Infinitely far: where its direction was, from last frame's eye.
      float along;
      prevPosition = prevEyePos + pixelRay(id.xy, along) * (nearFar.y * 0.5);
   }
   else
   {
      float distance;
      const float3 position = pixelPosition(id.xy, depth, distance);
      prevPosition = rtPreviousPosition(rtDynamicScene, position, distance);
      expected = dot(prevPosition - prevEyePos, prevCamForward) / nearFar.y;
   }
   const float4 clip = mul(prevWorldToScreen, float4(prevPosition, 1.0));
   if (clip.w <= 0.0)
   {
      outTex[tp] = 0;
      return;
   }
   const float2 ndc = clip.xy / clip.w;
   const float2 prevPixel = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * viewport.zw;
   outTex[tp] = float4(prevPixel - (float2(id.xy) + 0.5), expected, 1.0);
}
