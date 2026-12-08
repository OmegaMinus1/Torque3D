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

#include "core/rendering/shaders/postFX/postFx.hlsl"
#include "core/rendering/shaders/torque.hlsl"
#include "core/rendering/shaders/shaderModelAutoGen.hlsl"

uniform float4x4 matPrevScreenToWorld;
uniform float4x4 matWorldToScreen;

// Passed in from setShaderConsts()
uniform float velocityMultiplier;
uniform float samples;
// 1 when ray tracing's #rtVelocity is this frame's: each pixel's motion,
// the camera's and its object's, in pixels (rtMotionC.hlsl).
uniform float useRTVelocity;
uniform float rtShutter;   // how much of the frame's motion blurs, 0-1
uniform float2 oneOverTargetSize;

TORQUE_UNIFORM_SAMPLER2D(backBuffer, 0);
TORQUE_UNIFORM_SAMPLER2D(deferredTex, 1);
TORQUE_UNIFORM_SAMPLER2D(rtVelocity, 2);

float4 main(PFXVertToPix IN) : TORQUE_TARGET0
{
   if (useRTVelocity > 0.5)
   {
      // Along the way the pixel came this frame, centred on it.
      const float4 motion = TORQUE_TEX2DLOD(rtVelocity, float4(IN.uv0, 0, 0));
      // 2: the velocity over the image, |x| red and |y| green up to 16
      // pixels, blue where it doesn't hold.
      if (useRTVelocity > 1.5)
         return float4(lerp(TORQUE_TEX2DLOD(backBuffer, float4(IN.uv0, 0, 0)).rgb,
                            float3(saturate(abs(motion.xy) / 16.0), motion.w > 0.0 ? 0.0 : 1.0), 0.7), 1.0);
      const float2 span = motion.w > 0.0 ? motion.xy * oneOverTargetSize * rtShutter : float2(0, 0);
      const int count = max((int)samples, 1);
      float4 sum = 0;
      for (int k = 0; k < count; k++)
      {
         const float t = count > 1 ? (float)k / (float)(count - 1) - 0.5 : 0.0;
         sum += TORQUE_TEX2DLOD(backBuffer, float4(IN.uv0 + span * t, 0, 0));
      }
      return sum / count;
   }

   // First get the deferred texture for uv channel 0
   float4 deferred = TORQUE_DEFERRED_UNCONDITION( deferredTex, IN.uv0 );
   
   // Next extract the depth
   float depth = deferred.a;
   
   // Create the screen position
   float4 screenPos = float4(IN.uv0.x*2-1, IN.uv0.y*2-1, depth*2-1, 1);

   // Calculate the world position
   float4 D = mul(screenPos, matWorldToScreen);
   float4 worldPos = D / D.w;
   
   // Now calculate the previous screen position
   float4 previousPos = mul( worldPos, matPrevScreenToWorld );
   previousPos /= previousPos.w;
	
   // Calculate the XY velocity
   float2 velocity = ((screenPos - previousPos) / velocityMultiplier).xy;
   
   // Generate the motion blur
   float4 color = TORQUE_TEX2D(backBuffer, IN.uv0);
	IN.uv0 += velocity;
	
   for(int i = 1; i<samples; ++i, IN.uv0 += velocity)
   {
      float4 currentColor = TORQUE_TEX2D(backBuffer, IN.uv0);
      color += currentColor;
   }
   
   return color / samples;
}