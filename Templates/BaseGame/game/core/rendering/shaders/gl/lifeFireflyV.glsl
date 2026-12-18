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

// AmbientLife's fireflies: the GL copy of lifeFireflyV.hlsl (see there).

#include "hlslCompat.glsl"
#include "ambientLife.glsl"

uniform float4x4 viewProj;
uniform float3 eyePos;
uniform float time;
uniform float4 flyColor;

in float3 vPosition;
in float2 vTexCoord0;

out float2 uv;
out float4 col;

void main()
{
   float k = vTexCoord0.x;
   int c = int( vTexCoord0.y + 0.5 );
   float s = ( c == 1 || c == 4 || c == 5 ) ? 1.0 : -1.0;
   float t = ( c == 2 || c == 3 || c == 5 ) ? 1.0 : -1.0;
   float3 p = float3( vPosition.x + sin( time * 0.21 + k ) * 0.5, vPosition.y + cos( time * 0.17 + k * 1.3 ) * 0.5,
                      vPosition.z + 0.5 + 1.8 * lifeHash( k, 0.29 ) + 0.25 * sin( time * 0.6 + k * 0.7 ) );
   float d = length( p - eyePos );
   float blink = smoothstep( 0.35, 0.9, sin( time * ( 0.8 + 0.9 * lifeHash( k, 0.83 ) ) + k * 5.1 ) ) * flyColor.w;
   blink *= ( 1.0 - smoothstep( 13.0, 19.0, d ) ) * smoothstep( 1.2, 2.5, d );
   float3 fw = ( p - eyePos ) / max( d, 0.001 );
   float3 rt = normalize( cross( fw, float3( 0.0, 0.0, 1.0 ) ) );
   float3 up = cross( rt, fw );
   p += ( rt * s + up * t ) * 0.07;
   gl_Position = blink > 0.01 ? tMul( viewProj, float4( p, 1.0 ) ) : float4( 0.0, 0.0, 2.0, 1.0 );
   uv = float2( s, t );
   col = float4( flyColor.rgb, blink * 2.5 );
   correctSSP( gl_Position );
}
