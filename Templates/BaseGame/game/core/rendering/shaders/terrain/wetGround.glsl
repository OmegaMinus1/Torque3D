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

// The GL copy of terrain/wetGround.hlsl.

// The terrain's wet ground (TerrainWetnessFeat): puddles on flat ground
// while it's wet, in a pattern 9 m across whose level falls the harder it rains (shrinking as it dries), dark and
// glassy with rain's rings in them near the camera; the wet ground between them smoother.
// The lamps' streaks come from the lighting itself: a light seen in glassy ground at a low angle stretches toward
// the camera. Torque is Z up.

#ifndef _TERRAIN_WETGROUND_GLSL_
#define _TERRAIN_WETGROUND_GLSL_

// RainHash
float wetHash( float k, float salt )
{
   vec3 p = fract( float3( k * 0.1031, k * 0.1030 + salt, k * 0.0973 + salt * 0.37 ) );
   p += dot( p, p.yzx + 33.33 );
   return frac( ( p.x + p.y ) * p.z );
}

// Smooth value noise, 0 .. 1 (in place of a cloud picture, so there's no texture to bind)
float wetNoise1( float2 p )
{
   float2 i = floor( p );
   float2 f = frac( p );
   f = f * f * ( 3.0 - 2.0 * f );
   float k = i.x * 57.0 + i.y * 113.0;
   float a = wetHash( k, 0.17 ), b = wetHash( k + 57.0, 0.17 );
   float c = wetHash( k + 113.0, 0.17 ), d = wetHash( k + 170.0, 0.17 );
   return lerp( lerp( a, b, f.x ), lerp( c, d, f.x ), f.y );
}
float wetNoise( float2 p )
{
   return wetNoise1( p ) * 0.65 + wetNoise1( p * 2.13 + 7.3 ) * 0.35;
}

// RainRings: rain's rings at p (world x, y) at time t, rain amt (0 .. 1): their slopes. Two
// layers of 70 cm cells, offset and turned; now and then a drop lands in a cell and a ring runs out from it
float2 wetRings( float2 p, float t, float amt )
{
   float2 sl = float2( 0.0 );
   for ( int k = 0; k < 2; k++ )
   {
      float2 q = p / 0.7;
      if ( k == 1 )
         q = float2( q.x * 0.8 - q.y * 0.6, q.x * 0.6 + q.y * 0.8 ) + float2( 17.3, 5.1 );
      float2 id = floor( q );
      float ck = id.x * 7.13 + id.y * 113.71 + float( k ) * 0.5;
      float per = 0.6 + 1.2 * wetHash( ck, 0.21 );                // (this cell's beat: a drop may land once a beat)
      float cyc = floor( t / per + wetHash( ck, 0.63 ) );
      float age = ( t / per + wetHash( ck, 0.63 ) - cyc ) * per;
      if ( age < 0.9 && wetHash( ck + cyc * 3.7, 0.37 ) < amt * 0.85 )
      {
         float2 c = id + float2( 0.3 ) + float2( wetHash( ck + cyc, 0.11 ), wetHash( ck + cyc, 0.83 ) ) * 0.4;
         float2 d = ( q - c ) * 0.7;
         float r = length( d );
         if ( k == 1 )
            d = float2( d.x * 0.8 + d.y * 0.6, -d.x * 0.6 + d.y * 0.8 );   // (back into the world's turn)
         float rad = 0.25 * sqrt( age / 0.9 );
         float x = r - rad;
         if ( abs( x ) < 0.05 && r > 0.001 )
         {
            float fade = 1.0 - age / 0.9;
            fade *= fade;
            float env = exp( -x * x * 1600.0 );
            float dfdr = 0.35 * fade * env * ( 157.0 * cos( x * 157.0 ) - 3200.0 * x * sin( x * 157.0 ) ) / 157.0;
            sl += d / r * dfdr;
         }
      }
   }
   return sl;
}

// The wet ground at world xy, dist (m) from the camera. albedo, roughness and n (the view-space normal, the
// G-buffer's) are changed; geomN is the terrain's own (view space, no detail bumps); up and ax the world's up
// and x in view space. wet: x how wet (0 .. 1), y how hard it rains, z the clock (s)
void terrainWet( inout float3 albedo, inout float roughness, inout float3 n, float3 geomN, float3 up, float3 ax,
                 float2 xy, float dist, float3 wet )
{
   float flatness = smoothstep( 0.95, 0.99, dot( geomN, up ) );
   float lvl = lerp( 0.72, 0.5, wet.x );                            // (more puddles the wetter)
   float puddle = smoothstep( lvl, lvl + 0.06, wetNoise( xy / 9.0 ) ) * flatness * min( wet.x * 2.0, 1.0 );

   // The wet ground smoother, so the lamps and the sun glint off it; the puddles glassy and dark
   roughness = lerp( roughness, 0.18, wet.x * 0.85 );
   roughness = lerp( roughness, 0.03, puddle );
   albedo *= lerp( 1.0, 0.55, puddle );

   if ( puddle > 0.02 )
   {
      float3 pn = up;
      if ( wet.y > 0.0 && dist < 30.0 )                               // (the rain's rings, near the camera)
      {
         float2 sl = wetRings( xy, wet.z, wet.y ) * ( 1.0 - smoothstep( 15.0, 30.0, dist ) );
         float3 ay = cross( up, ax );                                 // (world y in view space)
         pn = normalize( up - ax * sl.x - ay * sl.y );
      }
      n = normalize( lerp( n, pn, puddle ) );
   }
}

#endif
