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

// AmbientLife's birds: the GL copy of lifeBirdV.hlsl (see there).

#include "hlslCompat.glsl"
#include "ambientLife.glsl"

uniform float4x4 viewProj;
uniform float3 eyePos;
uniform float time;
uniform float4 flock;
uniform float4 shape;
uniform float4 birdColor;
uniform float4 ambient;
uniform float4 flocks[9];
uniform float4 size;

out float3 world;

void main()
{
   int per = int( flock.y );
   int id = gl_VertexID / 6;
   int c = gl_VertexID % 6;
   int k = min( id / per, 8 );
   float j = float( id % per );
   float4 f = flocks[k];

   gl_Position = float4( 0.0, 0.0, 2.0, 1.0 );
   world = float3( 0.0 );
   if ( f.w < -1.0e5 )
      return;

   float ck = f.w;
   float3 centre = f.xyz;
   float r = shape.z + shape.w * lifeHash( ck + j, 4.1 );
   float dir = lifeHash( ck, 5.3 ) > 0.5 ? -1.0 : 1.0;
   float w = dir * ( birdColor.w + ambient.w * lifeHash( ck + j, 6.7 ) ) / r;
   float a = time * w + lifeHash( ck + j, 7.9 ) * 6.283;
   float3 p = centre + float3( cos( a ) * r, sin( a ) * r, 3.0 * sin( time * 0.3 + j ) + j * 1.3 );
   float sc = size.x / 1.9 * max( 1.0, length( p - eyePos ) * size.y / size.x );
   float3 fw = normalize( float3( -sin( a ), cos( a ), 0.0 ) * dir );
   float3 up = float3( 0.0, 0.0, 1.0 );
   float3 rt = normalize( cross( fw, up ) );
   float burst = smoothstep( 0.2, 0.7, sin( time * 0.5 + j * 2.1 + ck ) * 0.5 + 0.5 );
   float flap = sin( time * 11.0 + j * 1.7 ) * burst * 0.45 + 0.08;
   float3 d = up * ( 0.25 * flap );
   if ( c == 0 || c == 3 ) d += fw * 0.42;
   if ( c == 1 || c == 4 ) d -= fw * 0.3;
   if ( c == 2 ) d += -rt * 0.95 + up * flap * 0.9 - fw * 0.18;
   if ( c == 5 ) d += rt * 0.95 + up * flap * 0.9 - fw * 0.18;
   p += d * sc;

   world = p;
   gl_Position = tMul( viewProj, float4( p, 1.0 ) );
   correctSSP( gl_Position );
}
