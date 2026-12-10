//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D contributors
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

// Wide view (GuiTSCtrl wideProjection): for each pixel, the direction its projection gives, then
// the colour from whichever of the six rendered views (cube faces) that direction falls in.
// Where the first-person view model (weapon, arms) covers the pixel, the colour comes instead
// from an ordinary view at the camera's own field of view, so the view model isn't warped.
// Directions are in Torque camera space: x right, y forward, z up. Keep the projections in step
// with GuiTSCtrl::wideDirection() and the face choice with GuiTSCtrl::wideFaceOf()
// (Engine/source/gui/3d/guiTSWideView.cpp).

#include "../shaderModel.hlsl"

struct Conn
{
   float4 hpos       : TORQUE_POSITION;
   float2 screen     : TEXCOORD0;
};

TORQUE_UNIFORM_SAMPLER2D(faceFront, 0);
TORQUE_UNIFORM_SAMPLER2D(faceBack, 1);
TORQUE_UNIFORM_SAMPLER2D(faceRight, 2);
TORQUE_UNIFORM_SAMPLER2D(faceLeft, 3);
TORQUE_UNIFORM_SAMPLER2D(faceUp, 4);
TORQUE_UNIFORM_SAMPLER2D(faceDown, 5);
TORQUE_UNIFORM_SAMPLER2D(viewModel, 6);     // the ordinary view, for the first-person view model
TORQUE_UNIFORM_SAMPLER2D(viewModelMask, 7); // alpha 1 where the view model covers it

uniform float4 wideParams;    // projection x and y at the edges, panini distance, 1 / tan(face half-angle)
uniform float wideProjection; // 1 rectilinear, 2 panini, 3 cylindrical, 4 stereographic
uniform float wideViewModel;  // 1 if viewModel and viewModelMask are set
uniform float4 wideViewModelUV; // the view model textures' area: origin (0-1, top left) in xy, control size / texture size in zw

float3 wideDirection(float2 p)
{
   if (wideProjection > 1.5 && wideProjection < 2.5)
   {
      float d = wideParams.z;
      float k = 1.0 + d;
      float q = p.x * p.x + k * k;
      float t = (d * k + sqrt(max(d * d * k * k - q * (d * d - 1.0), 0.0))) / q;
      return float3(p.x * t, k * t - d, p.y * t);
   }
   if (wideProjection > 2.5 && wideProjection < 3.5)
      return float3(sin(p.x), cos(p.x), p.y);
   if (wideProjection > 3.5)
   {
      float r = length(p);
      if (r < 1e-6)
         return float3(0.0, 1.0, 0.0);
      float a = 2.0 * atan(r * 0.5);
      float s = sin(a) / r;
      return float3(p.x * s, cos(a), p.y * s);
   }
   return float3(p.x, 1.0, p.y);
}

// u across and v up on a face, -1..1 over 90 degrees, to texture coordinates.
float4 faceUV(float u, float v)
{
   return float4(0.5 + 0.5 * u * wideParams.w, 0.5 - 0.5 * v * wideParams.w, 0.0, 0.0);
}

float4 main( Conn IN ) : TORQUE_TARGET0
{
   // The view model isn't warped: it's drawn as in the ordinary view, over the scene.
   if (wideViewModel > 0.5)
   {
      float2 st = (float2(0.5 + 0.5 * IN.screen.x, 0.5 - 0.5 * IN.screen.y) - wideViewModelUV.xy) * wideViewModelUV.zw;
      float4 uv = float4(st, 0.0, 0.0);
      if (all(st >= 0.0) && all(st <= 1.0) && TORQUE_TEX2DLOD(viewModelMask, uv).a > 0.5)
         return TORQUE_TEX2DLOD(viewModel, uv);
   }

   float3 d = wideDirection(IN.screen * wideParams.xy);
   float3 a = abs(d);
   if (a.y >= a.x && a.y >= a.z)
   {
      if (d.y >= 0.0)
         return TORQUE_TEX2DLOD(faceFront, faceUV(d.x / d.y, d.z / d.y));
      return TORQUE_TEX2DLOD(faceBack, faceUV(d.x / d.y, -d.z / d.y));
   }
   if (a.x >= a.z)
   {
      if (d.x >= 0.0)
         return TORQUE_TEX2DLOD(faceRight, faceUV(-d.y / d.x, d.z / d.x));
      return TORQUE_TEX2DLOD(faceLeft, faceUV(-d.y / d.x, -d.z / d.x));
   }
   if (d.z >= 0.0)
      return TORQUE_TEX2DLOD(faceUp, faceUV(d.x / d.z, -d.y / d.z));
   return TORQUE_TEX2DLOD(faceDown, faceUV(-d.x / d.z, -d.y / d.z));
}
