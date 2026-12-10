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

// Wide view (GuiTSCtrl wideProjection); see ../wideViewP.hlsl, which this follows line for line.

#include "../../gl/hlslCompat.glsl"

in vec2 screen;

uniform sampler2D faceFront;
uniform sampler2D faceBack;
uniform sampler2D faceRight;
uniform sampler2D faceLeft;
uniform sampler2D faceUp;
uniform sampler2D faceDown;
uniform sampler2D viewModel;
uniform sampler2D viewModelMask;

uniform vec4 wideParams;
uniform float wideProjection;
uniform float wideViewModel;
uniform vec4 wideViewModelUV;

out vec4 OUT_col;

vec3 wideDirection(vec2 p)
{
   if (wideProjection > 1.5 && wideProjection < 2.5)
   {
      float d = wideParams.z;
      float k = 1.0 + d;
      float q = p.x * p.x + k * k;
      float t = (d * k + sqrt(max(d * d * k * k - q * (d * d - 1.0), 0.0))) / q;
      return vec3(p.x * t, k * t - d, p.y * t);
   }
   if (wideProjection > 2.5 && wideProjection < 3.5)
      return vec3(sin(p.x), cos(p.x), p.y);
   if (wideProjection > 3.5)
   {
      float r = length(p);
      if (r < 1e-6)
         return vec3(0.0, 1.0, 0.0);
      float a = 2.0 * atan(r * 0.5);
      float s = sin(a) / r;
      return vec3(p.x * s, cos(a), p.y * s);
   }
   return vec3(p.x, 1.0, p.y);
}

vec2 faceUV(float u, float v)
{
   return vec2(0.5 + 0.5 * u * wideParams.w, 0.5 - 0.5 * v * wideParams.w);
}

void main()
{
   if (wideViewModel > 0.5)
   {
      vec2 uv = (vec2(0.5 + 0.5 * screen.x, 0.5 - 0.5 * screen.y) - wideViewModelUV.xy) * wideViewModelUV.zw;
      if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))) && textureLod(viewModelMask, uv, 0.0).a > 0.5)
      {
         OUT_col = textureLod(viewModel, uv, 0.0);
         return;
      }
   }

   vec3 d = wideDirection(screen * wideParams.xy);
   vec3 a = abs(d);
   if (a.y >= a.x && a.y >= a.z)
   {
      if (d.y >= 0.0)
         OUT_col = textureLod(faceFront, faceUV(d.x / d.y, d.z / d.y), 0.0);
      else
         OUT_col = textureLod(faceBack, faceUV(d.x / d.y, -d.z / d.y), 0.0);
   }
   else if (a.x >= a.z)
   {
      if (d.x >= 0.0)
         OUT_col = textureLod(faceRight, faceUV(-d.y / d.x, d.z / d.x), 0.0);
      else
         OUT_col = textureLod(faceLeft, faceUV(-d.y / d.x, -d.z / d.x), 0.0);
   }
   else if (d.z >= 0.0)
      OUT_col = textureLod(faceUp, faceUV(d.x / d.z, -d.y / d.z), 0.0);
   else
      OUT_col = textureLod(faceDown, faceUV(-d.x / d.z, -d.y / d.z), 0.0);
}
