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

// GPU rain and snow (Precipitation's gpuDrops): the GL copy of precipGpuP.hlsl.

#include "hlslCompat.glsl"

uniform float3 skyColor;
uniform float3 ambient;
uniform float snow;

in float a;
in float2 uv;

out float4 OUT_col;

void main()
{
   float across = 1.0 - abs( uv.x * 2.0 - 1.0 );
   float streakShape = saturate( across * 1.6 ) * smoothstep( 0.0, 0.12, uv.y ) * ( 1.0 - smoothstep( 0.35, 1.0, uv.y ) );
   float flakeShape = 1.0 - smoothstep( 0.35, 1.0, length( uv * 2.0 - 1.0 ) );
   float shape = lerp( streakShape, flakeShape, snow );
   float3 rain = skyColor * 1.1 + ambient * 0.3;
   float3 flake = skyColor * 1.1 + ambient * 1.2;
   OUT_col = float4( min( lerp( rain, flake, snow ), float3( 1.0 ) ), min( a * shape * lerp( 1.0, 0.32, snow ), 0.85 ) );
}
