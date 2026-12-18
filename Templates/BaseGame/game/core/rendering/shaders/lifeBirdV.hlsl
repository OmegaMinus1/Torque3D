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

// AmbientLife's birds. No vertex buffer is read: 9 cells x
// a flock's birds x 6 vertices (two wing triangles), each flock in its own cell of a 3 x 3 round the camera's.
// Circling, flapping in bursts and gliding between. Torque is Z up.

#include "shaderModel.hlsl"
#include "ambientLife.hlsl"

uniform float4x4 viewProj;
uniform float3 eyePos;
uniform float time;
uniform float4 flock;      // the cell (m), birds a flock, how much shows (0 .. 1), the ground under the camera
uniform float4 shape;      // height over it: least, range; each bird's circle: least, range
uniform float4 birdColor;  // rgb, w the least speed (m/s)
uniform float4 ambient;    // rgb, w the speed's range

struct Conn
{
   float4 hpos  : TORQUE_POSITION;
   float3 world : TEXCOORD0;
};

Conn main( uint vertexID : SV_VertexID )
{
   Conn o;
   uint per = uint( flock.y );
   uint id = vertexID / 6;
   uint c = vertexID % 6;
   uint k = id / per;
   float j = float( id % per );
   float2 cc = floor( eyePos.xy / flock.x );
   float cx = cc.x + float( k % 3 ) - 1;
   float cy = cc.y + float( k / 3 ) - 1;
   float ck = cx * 7.31 + cy * 113.17;
   float show = flock.z;

   o.hpos = float4( 0, 0, 2, 1 );
   o.world = 0;
   if ( lifeHash( ck, 0.5 ) > show * 0.75 && ( k != 4 || show < 0.3 ) )   // (no flock in this cell now; the camera's always has one)
      return o;

   float3 centre = float3( ( cx + 0.2 + 0.6 * lifeHash( ck, 1.1 ) ) * flock.x,
                           ( cy + 0.2 + 0.6 * lifeHash( ck, 3.7 ) ) * flock.x,
                           flock.w + shape.x + shape.y * lifeHash( ck, 2.3 ) );
   float r = shape.z + shape.w * lifeHash( ck + j, 4.1 );                   // (each its own circle round the middle)
   float dir = lifeHash( ck, 5.3 ) > 0.5 ? -1.0 : 1.0;
   float w = dir * ( birdColor.w + ambient.w * lifeHash( ck + j, 6.7 ) ) / r;
   float a = time * w + lifeHash( ck + j, 7.9 ) * 6.283;
   float3 p = centre + float3( cos( a ) * r, sin( a ) * r, 3 * sin( time * 0.3 + j ) + j * 1.3 );
   float3 fw = normalize( float3( -sin( a ), cos( a ), 0 ) * dir );
   float3 up = float3( 0, 0, 1 );
   float3 rt = normalize( cross( fw, up ) );
   float burst = smoothstep( 0.2, 0.7, sin( time * 0.5 + j * 2.1 + ck ) * 0.5 + 0.5 );   // (flapping in bursts)
   float flap = sin( time * 11 + j * 1.7 ) * burst * 0.45 + 0.08;
   p += up * ( 0.25 * flap );
   if ( c == 0 || c == 3 ) p += fw * 0.42;
   if ( c == 1 || c == 4 ) p -= fw * 0.3;
   if ( c == 2 ) p += -rt * 0.95 + up * flap * 0.9 - fw * 0.18;
   if ( c == 5 ) p += rt * 0.95 + up * flap * 0.9 - fw * 0.18;

   o.world = p;
   o.hpos = mul( viewProj, float4( p, 1 ) );
   return o;
}
