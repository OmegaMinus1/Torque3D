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

// AmbientLife's fish, its rings and its splash: the GL copy of lifeFishP.hlsl.

#include "hlslCompat.glsl"
#include "ambientLife.glsl"

uniform float3 eyePos;
uniform float4 fishAt;
uniform float4 fishWay;
uniform float4 tint;
uniform float3 fogData;
uniform float3 fogColor;

in float3 world;
in float3 ringUV;

out float4 OUT_col;

void main()
{
   float3 c = lifeFog( tint.rgb, eyePos, world, fogData, fogColor );
   if ( fishWay.z < 0.5 )
   {
      if ( world.z < fishAt.z - 0.02 )
         discard;
      OUT_col = float4( c, 1.0 );
      return;
   }
   float r = length( ringUV.xy );
   if ( fishWay.z < 2.5 )
      OUT_col = float4( c, ringUV.z * smoothstep( 0.62, 0.8, r ) * ( 1.0 - smoothstep( 0.86, 1.0, r ) ) );
   else
      OUT_col = float4( c, ringUV.z * ( 1.0 - smoothstep( 0.55, 1.0, r ) ) );
}
