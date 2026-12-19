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

// GPU rain and snow (Precipitation's gpuDrops): the GL copy of precipGpuV.hlsl (see there).

#include "hlslCompat.glsl"
#include "precipGpu.glsl"

uniform float4x4 viewProj;
uniform float3 eyePos;
uniform float time;
uniform float3 wind;
uniform float4 layer;
uniform float snow;
uniform float4 streak;
uniform float4 roofGrid;
uniform float4 roofs[64];

out float a;
out float2 uv;

void main()
{
   int id = gl_VertexID / 6;
   int c = gl_VertexID % 6;
   float k = float(id) + layer.w;
   float box = layer.x;
   float s = ( c == 1 || c == 4 || c == 5 ) ? 1.0 : 0.0;
   float t = ( c == 2 || c == 3 || c == 5 ) ? 1.0 : 0.0;
   float sn = snow;

   float3 vel = float3( wind.x, wind.y, -( 7.5 + 2.5 * precipHash( k, 0.71 ) ) );
   if ( sn > 0.0 )
      vel = lerp( vel, float3( vel.x * 0.35, vel.y * 0.35, -( 0.8 + 0.6 * precipHash( k, 0.71 ) ) ), sn );
   float3 q = float3( precipHash( k, 0.13 ), precipHash( k, 0.29 ), precipHash( k, 0.47 ) ) * box + vel * time;
   if ( sn > 0.0 )
      q += float3( sin( time * 0.9 + k ), cos( time * 0.7 + k * 1.3 ), 0.0 ) * ( 0.35 * sn );

   float3 p = q - eyePos;
   p = ( frac( p / box + 0.5 ) - 0.5 ) * box + eyePos;
   float d = length( p - eyePos );

   bool covered = false;
   if ( roofGrid.w > 0.0 )
   {
      float2 cell = floor( ( p.xy - roofGrid.xy ) / roofGrid.z );
      if ( cell.x >= 0.0 && cell.y >= 0.0 && cell.x < roofGrid.w && cell.y < roofGrid.w )
      {
         int i = int( cell.y * roofGrid.w + cell.x );
         covered = p.z < roofs[i >> 2][i & 3];
      }
   }

   float px = d * streak.y;
   float below = lerp( 0.25, 1.0, smoothstep( -0.6, 0.3, p.z - eyePos.z ) );
   float len = length( vel ) * streak.x;
   float lenR = max( len, px * 6.0 );
   float wdR = max( 0.003, px * 2.0 );
   float cover = pow( saturate( 0.003 / wdR ) * saturate( len / lenR ), 0.4 );
   float3 along = normalize( vel ) * lenR;
   float wd = wdR;
   if ( sn > 0.0 )
   {
      along = lerp( along, float3( 0.0, 0.0, -1.0 ) * ( 0.012 + d * 0.0016 ), sn );
      wd = lerp( wd, 0.012 + d * 0.0016, sn );
   }
   float3 side = cross( normalize( along ), normalize( p - eyePos + float3( 0.0, 0.0, 1e-4 ) ) );
   if ( length( side ) < 0.001 )
      side = float3( 1.0, 0.0, 0.0 );
   side = normalize( side ) * wd;
   p = p - along * t + side * ( s - 0.5 );

   gl_Position = tMul( viewProj, float4( p, 1.0 ) );
   uv = float2( s, t );
   a = ( 1.0 - smoothstep( box * 0.3, box * 0.5, d ) ) * smoothstep( layer.y, layer.z, d )
     * lerp( cover * below, 2.4 * ( 1.0 + max( d - 13.0, 0.0 ) * 0.05 ), sn );
   if ( covered )
   {
      gl_Position = float4( 2.0, 2.0, 2.0, 1.0 );
      a = 0.0;
   }
   correctSSP( gl_Position );
}
