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

// AmbientLife's birds: dark against the sky, a little of the ambient on them, in half the scene's fog, so a far
// flock still shows dark (BirdFrag)

#include "shaderModel.hlsl"
#include "ambientLife.hlsl"

uniform float3 eyePos;
uniform float4 birdColor;
uniform float4 ambient;
uniform float3 fogData;
uniform float3 fogColor;

struct Conn
{
   float4 hpos  : TORQUE_POSITION;
   float3 world : TEXCOORD0;
};

float4 main( Conn IN ) : TORQUE_TARGET0
{
   float3 c = birdColor.rgb + ambient.rgb * 0.15;
   return float4( lerp( c, lifeFog( c, eyePos, IN.world, fogData, fogColor ), 0.5 ), 1 );
}
