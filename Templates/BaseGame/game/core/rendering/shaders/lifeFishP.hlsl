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

// AmbientLife's fish (silver, lit by the ambient and the sun, in the scene's fog: FishFrag) and its rings (a thin
// bright circle, blended: RingFrag)

#include "shaderModel.hlsl"
#include "ambientLife.hlsl"

uniform float3 eyePos;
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
   if ( fishWay.z < 0.5 )
      return float4( lifeFog( tint.rgb, eyePos, IN.world, fogData, fogColor ), 1.0 );
   float r = length( IN.uv.xy );
   float a = IN.uv.z * smoothstep( 0.7, 0.85, r ) * ( 1.0 - smoothstep( 0.88, 1.0, r ) );
   return float4( lifeFog( tint.rgb, eyePos, IN.world, fogData, fogColor ), a );
}
