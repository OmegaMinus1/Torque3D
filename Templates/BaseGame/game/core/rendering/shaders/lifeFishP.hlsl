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

// AmbientLife's fish (dark steel blue, lit by the ambient and the sun, in the scene's fog: FishFrag; nothing of it under the
// water), its rings (a bright circle, blended: RingFrag) and its splash (round white drops, blended)

#include "shaderModel.hlsl"
#include "ambientLife.hlsl"

uniform float3 eyePos;
uniform float4 fishAt;
uniform float4 fishWay;
uniform float4 tint;
uniform float3 fogData;
uniform float3 fogColor;

struct Conn
{
   float4 hpos  : TORQUE_POSITION;
   float3 world : TEXCOORD0;
   float3 uv    : TEXCOORD1;
};

float4 main( Conn IN ) : TORQUE_TARGET0
{
   float3 c = lifeFog( tint.rgb, eyePos, IN.world, fogData, fogColor );
   if ( fishWay.z < 0.5 )
   {
      clip( IN.world.z - fishAt.z + 0.02 );
      return float4( c, 1.0 );
   }
   float r = length( IN.uv.xy );
   if ( fishWay.z < 2.5 )
      return float4( c, IN.uv.z * smoothstep( 0.62, 0.8, r ) * ( 1.0 - smoothstep( 0.86, 1.0, r ) ) );
   return float4( c, IN.uv.z * ( 1.0 - smoothstep( 0.55, 1.0, r ) ) );
}
