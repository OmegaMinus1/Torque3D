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

// AmbientLife's fish. No vertex buffer is read. fishWay.z: 0 the fish (six vertices), a steel blue lozenge nearly a metre
// long on an arc 2.4 m long and 1.3 m up, nose up then down; 1 and 2 a ring on the water where it went out and back
// in, spreading and fading; 3 and 4 the splash there, droplets thrown up and falling back (sixteen quads). Each at
// least size.x of the view across (rad: its size over the distance), so a far jump still shows. Torque is Z up.

#include "shaderModel.hlsl"
#include "ambientLife.hlsl"

uniform float4x4 viewProj;
uniform float3 eyePos;
uniform float time;
uniform float4 fishAt;     // where on the water, w when it jumped (s)
uniform float4 fishWay;    // its way (x, y), z the mode
uniform float4 tint;       // the rings' and the splash's: rgb, w the most they show
uniform float4 size;       // x the least it looks (rad)

struct Conn
{
   float4 hpos  : TORQUE_POSITION;
   float3 world : TEXCOORD0;
   float3 uv    : TEXCOORD1;   // the ring's or the droplet's corner (s, t), z how much it shows
};

#define FISH_TIME 1.1
#define FISH_ARC 2.4

// How much bigger something size m across must be drawn at p to look at least size.x across
float fishGrow( float3 p, float across )
{
   return max( 1.0, length( p - eyePos ) * size.x / across );
}

Conn main( uint vertexID : SV_VertexID )
{
   Conn o;
   int c = int( vertexID % 6 );
   float3 way = float3( fishWay.xy, 0 );
   float s = ( c == 1 || c == 4 || c == 5 ) ? 1.0 : -1.0;
   float t = ( c == 2 || c == 3 || c == 5 ) ? 1.0 : -1.0;
   float3 p;
   o.uv = 0;
   if ( fishWay.z < 0.5 )
   {
      float u = saturate( ( time - fishAt.w ) / FISH_TIME );
      float3 m = fishAt.xyz + way * ( u * FISH_ARC - FISH_ARC * 0.5 );
      m.z = fishAt.z - 0.3 + 4.0 * u * ( 1.0 - u ) * 1.3;
      float3 fw = normalize( float3( way.xy, ( 1.0 - 2.0 * u ) * 2.2 ) );
      float3 rt = normalize( cross( fw, float3( 0, 0, 1 ) ) );
      float3 up = cross( rt, fw );
      float g = fishGrow( m, 0.95 );
      p = m + fw * 0.5 * g;
      if ( c == 1 || c == 4 ) p = m + up * 0.13 * g;
      if ( c == 2 || c == 5 ) p = m - up * 0.13 * g;
      if ( c == 3 ) p = m - fw * 0.45 * g;
      if ( c == 1 || c == 2 ) p += rt * 0.07 * g;
      if ( c == 4 || c == 5 ) p -= rt * 0.07 * g;
   }
   else if ( fishWay.z < 2.5 )
   {
      float k = fishWay.z - 1.0;
      float age = time - fishAt.w - k * FISH_TIME;
      float r = 0.3 + max( age, 0.0 ) * 1.4;
      p = fishAt.xyz + float3( 0, 0, 0.03 ) + way * ( k * FISH_ARC - FISH_ARC * 0.5 ) + float3( s, t, 0 ) * r;
      o.uv = float3( s, t, ( 1.0 - smoothstep( 0.5, 2.6, age ) ) * tint.w * ( age >= 0.0 ? 1.0 : 0.0 ) );
   }
   else
   {
      float k = fishWay.z - 3.0;
      float n = float( vertexID / 6 ) + k * 17.0;
      float age = time - fishAt.w - k * FISH_TIME;
      float a = lifeHash( n, 0.61 ) * 6.283;
      float3 outv = float3( cos( a ), sin( a ), 0 ) * ( 0.5 + 1.3 * lifeHash( n, 0.37 ) ) + way * ( k < 0.5 ? 0.8 : -0.3 );
      float rise = 2.2 + 2.4 * lifeHash( n, 0.83 );
      float tt = max( age, 0.0 );
      float3 m = fishAt.xyz + way * ( k * FISH_ARC - FISH_ARC * 0.5 ) + outv * tt + float3( 0, 0, rise * tt - 4.9 * tt * tt );
      float3 fw = normalize( m - eyePos );
      float3 rt = normalize( cross( fw, float3( 0, 0, 1 ) ) );
      float3 up = cross( rt, fw );
      float d = 0.09 * fishGrow( m, 0.09 );
      p = m + ( rt * s + up * t ) * d;
      float life = 0.25 + 0.45 * lifeHash( n, 0.19 ) + rise / 4.9;
      o.uv = float3( s, t, ( 1.0 - smoothstep( life * 0.6, life, age ) ) * ( age >= 0.0 ? 1.0 : 0.0 ) *
                           ( m.z > fishAt.z - 0.05 ? 1.0 : 0.0 ) );
   }
   o.world = p;
   o.hpos = mul( viewProj, float4( p, 1 ) );
   return o;
}
