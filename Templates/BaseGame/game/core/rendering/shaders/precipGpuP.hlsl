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

// GPU rain and snow (Precipitation's gpuDrops): the streak's colour, the sky's horizon lit by the ambient.
// A streak's soft at its edges and both ends, brightest just behind the drop; a flake's a soft round dot.

#include "shaderModel.hlsl"

uniform float3 skyColor;
uniform float3 ambient;
uniform float snow;

struct Conn
{
   float4 hpos  : TORQUE_POSITION;
   float  a     : TEXCOORD0;
   float2 uv    : TEXCOORD1;
};

float4 main( Conn IN ) : TORQUE_TARGET0
{
   float across = 1 - abs( IN.uv.x * 2 - 1 );
   float streakShape = saturate( across * 1.6 ) * smoothstep( 0, 0.12, IN.uv.y ) * ( 1 - smoothstep( 0.35, 1, IN.uv.y ) );
   float flakeShape = 1 - smoothstep( 0.35, 1, length( IN.uv * 2 - 1 ) );
   float shape = lerp( streakShape, flakeShape, snow );
   float3 rain = skyColor * 1.1 + ambient * 0.3;
   float3 flake = skyColor * 1.1 + ambient * 1.2;
   return float4( min( lerp( rain, flake, snow ), 1.0 ), min( IN.a * shape * lerp( 1.0, 0.32, snow ), 0.85 ) );
}
