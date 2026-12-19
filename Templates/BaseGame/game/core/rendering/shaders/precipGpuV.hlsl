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

// GPU rain and snow (Precipitation's gpuDrops).
// No vertex buffer: each streak is 6 vertices from SV_VertexID, its place and speed from a hash of its number,
// in a box round the camera that it wraps round as it falls (so the rain is as thick wherever the camera goes).
// Slanted by the wind; a thin quad facing the camera; fading toward the box's edge and right at the eye.
// A raindrop is a few mm across, smeared down by how far it falls while the shutter's open (streak.x): a thin,
// faint line, soft at both ends (the pixel shader). Never under 2 px wide or 6 px long; what's drawn wider or
// longer than the drop is that much fainter, the same light over more pixels, so far rain thins to a haze;
// and fainter again below the eye, where it's seen against the ground.
// Snow: slow, wandering, round flakes. Torque is Z up.

#include "shaderModel.hlsl"
#include "precipGpu.hlsl"

uniform float4x4 viewProj;
uniform float3 eyePos;
uniform float time;
uniform float3 wind;     // m/s
uniform float4 layer;    // x the box (m), y and z where it fades in (m from the eye), w the first streak's number
uniform float snow;      // 0 rain .. 1 snow
uniform float4 streak;   // x the exposure (s), y the angle one pixel spans (radians)
uniform float4 roofGrid;   // the cover round the eye (Precipitation::_updateRoofs): x, y its corner (m), z a cell (m), w cells a side (0 none)
uniform float4 roofs[64];  // the cover's underside over each cell (world z), four cells a float4

struct Conn
{
   float4 hpos  : TORQUE_POSITION;
   float  a     : TEXCOORD0;
   float2 uv    : TEXCOORD1;   // x across the streak, y along it (0 the drop, 1 its tail)
};

Conn main( uint vertexID : SV_VertexID )
{
   Conn o;
   uint id = vertexID / 6;
   uint c = vertexID % 6;
   float k = float(id) + layer.w;
   float box = layer.x;
   float s = ( c == 1 || c == 4 || c == 5 ) ? 1.0 : 0.0;
   float t = ( c == 2 || c == 3 || c == 5 ) ? 1.0 : 0.0;
   float sn = snow;

   float3 vel = float3( wind.x, wind.y, -( 7.5 + 2.5 * precipHash( k, 0.71 ) ) );
   if ( sn > 0 )
      vel = lerp( vel, float3( vel.x * 0.35, vel.y * 0.35, -( 0.8 + 0.6 * precipHash( k, 0.71 ) ) ), sn );
   float3 q = float3( precipHash( k, 0.13 ), precipHash( k, 0.29 ), precipHash( k, 0.47 ) ) * box + vel * time;
   if ( sn > 0 )
      q += float3( sin( time * 0.9 + k ), cos( time * 0.7 + k * 1.3 ), 0 ) * ( 0.35 * sn );   // (flakes wander)

   float3 p = q - eyePos;
   p = ( frac( p / box + 0.5 ) - 0.5 ) * box + eyePos;                  // (wrapped round the camera)
   float d = length( p - eyePos );

   // Under cover none falls (the grid's cell has a roof over the drop)
   bool covered = false;
   if ( roofGrid.w > 0 )
   {
      float2 cell = floor( ( p.xy - roofGrid.xy ) / roofGrid.z );
      if ( cell.x >= 0 && cell.y >= 0 && cell.x < roofGrid.w && cell.y < roofGrid.w )
      {
         int i = int( cell.y * roofGrid.w + cell.x );
         covered = p.z < roofs[i >> 2][i & 3];
      }
   }

   float px = d * streak.y;                                             // (a pixel's size there)
   // Below the eye a streak's mostly seen against the ground: fainter (no white posts standing on it)
   float below = lerp( 0.25, 1, smoothstep( -0.6, 0.3, p.z - eyePos.z ) );
   float len = length( vel ) * streak.x;
   float lenR = max( len, px * 6 );
   float wdR = max( 0.003, px * 2.0 );
   float cover = pow( saturate( 0.003 / wdR ) * saturate( len / lenR ), 0.4 );
   float3 along = normalize( vel ) * lenR;
   float wd = wdR;
   if ( sn > 0 )                                                        // (a flake: as tall as it's wide)
   {
      along = lerp( along, float3( 0, 0, -1 ) * ( 0.012 + d * 0.0016 ), sn );
      wd = lerp( wd, 0.012 + d * 0.0016, sn );
   }
   float3 side = cross( normalize( along ), normalize( p - eyePos + float3( 0, 0, 1e-4 ) ) );
   if ( length( side ) < 0.001 )
      side = float3( 1, 0, 0 );
   side = normalize( side ) * wd;
   p = p - along * t + side * ( s - 0.5 );

   o.hpos = mul( viewProj, float4( p, 1 ) );
   o.uv = float2( s, t );
   o.a = ( 1 - smoothstep( box * 0.3, box * 0.5, d ) ) * smoothstep( layer.y, layer.z, d )
       * lerp( cover * below, 2.4 * ( 1 + max( d - 13, 0 ) * 0.05 ), sn );     // (a far flake, a pixel wide: stronger)
   if ( covered )                                                        // (every corner the same: nothing drawn)
   {
      o.hpos = float4( 2, 2, 2, 1 );
      o.a = 0;
   }
   return o;
}
