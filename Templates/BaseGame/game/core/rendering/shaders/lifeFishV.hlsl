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

// AmbientLife's fish. No vertex buffer is read: six
// vertices. fishWay.z: 0 the fish, a silver lozenge half a metre long on an arc 1.6 m long and half a metre up, nose up
// then down; 1 and 2 a ring on the water where it went out and back in, spreading and fading. Torque is Z up.

#include "shaderModel.hlsl"

uniform float4x4 viewProj;
uniform float time;
uniform float4 fishAt;     // where on the water, w when it jumped (s)
uniform float4 fishWay;    // its way (x, y), z the mode
uniform float4 tint;       // the rings': rgb, w the most they show

struct Conn
{
   float4 hpos  : TORQUE_POSITION;
   float3 world : TEXCOORD0;
   float3 uv    : TEXCOORD1;   // the ring's corner (s, t), z how much it shows
};

#define FISH_TIME 0.9

Conn main( uint vertexID : SV_VertexID )
{
   Conn o;
   int c = int( vertexID % 6 );
   float3 way = float3( fishWay.xy, 0 );
   float3 p;
   o.uv = 0;
   if ( fishWay.z < 0.5 )
   {
      float u = saturate( ( time - fishAt.w ) / FISH_TIME );
      float3 m = fishAt.xyz + way * ( u * 1.6 - 0.8 );
      m.z = fishAt.z - 0.25 + 4.0 * u * ( 1.0 - u ) * 0.75;
      float3 fw = normalize( float3( way.xy, ( 1.0 - 2.0 * u ) * 1.6 ) );
      float3 rt = normalize( cross( fw, float3( 0, 0, 1 ) ) );
      float3 up = cross( rt, fw );
      p = m + fw * 0.27;
      if ( c == 1 || c == 4 ) p = m + up * 0.07;
      if ( c == 2 || c == 5 ) p = m - up * 0.07;
      if ( c == 3 ) p = m - fw * 0.24;
      if ( c == 1 || c == 2 ) p += rt * 0.04;
      if ( c == 4 || c == 5 ) p -= rt * 0.04;
   }
   else
   {
      float k = fishWay.z - 1.0;
      float s = ( c == 1 || c == 4 || c == 5 ) ? 1.0 : -1.0;
      float t = ( c == 2 || c == 3 || c == 5 ) ? 1.0 : -1.0;
      float age = time - fishAt.w - k * FISH_TIME;
      float r = 0.15 + max( age, 0.0 ) * 0.9;
      p = fishAt.xyz + float3( 0, 0, 0.02 ) + way * ( k * 1.6 - 0.8 ) + float3( s, t, 0 ) * r;
      o.uv = float3( s, t, ( 1.0 - smoothstep( 0.3, 1.6, age ) ) * tint.w * ( age >= 0.0 ? 1.0 : 0.0 ) );
   }
   o.world = p;
   o.hpos = mul( viewProj, float4( p, 1 ) );
   return o;
}
