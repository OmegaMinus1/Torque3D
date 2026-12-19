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

// The weather on a shape of its own (MFT_WeatherCoat: players, weapons, vehicles): wet in the rain, darker and
// glossier with drops running down its sides and beads on top, and snow settling on what faces up. The shape
// keeps its own wetness and snow (ShapeBase: drying under cover, melting when the snow stops), so the G-buffer's
// material info flag 16 keeps the level's dampness (lighting.hlsl dampen) off it.
// Bits 5-7 of the flags hold how wet it shows (0 .. 7): the probe pass gives a wet non-metal the water
// film's reflection, and RT reflections trace it (rtCommon.hlsl gbufferReflects).
//
// coat:  x wet 0 .. 1, y snow 0 .. 1, z seconds (the drops' clock), w 1 when the shape has a coat (else as before)
// p:     the object space position (m), w how high it is in the world above the object's origin (m)
// up:    the vertex normal's world z
// Called on the deferred pass's targets: albedo (gamma, as the material wrote it) and the material info
// (r flags, g ao, b roughness, a metalness).

#ifndef WEATHER_COAT_HLSL
#define WEATHER_COAT_HLSL

float wxCoatHash(float2 p)
{
   return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float wxCoatNoise(float3 p)
{
   float3 i = floor(p);
   float3 f = frac(p);
   f = f * f * (3.0 - 2.0 * f);
   float2 o = i.xy + i.z * float2(37.0, 17.0);
   float a = lerp(wxCoatHash(o), wxCoatHash(o + float2(1, 0)), f.x);
   float b = lerp(wxCoatHash(o + float2(0, 1)), wxCoatHash(o + float2(1, 1)), f.x);
   float c = lerp(wxCoatHash(o + float2(37, 17)), wxCoatHash(o + float2(38, 17)), f.x);
   float d = lerp(wxCoatHash(o + float2(37, 18)), wxCoatHash(o + float2(38, 18)), f.x);
   return lerp(lerp(a, b, f.y), lerp(c, d, f.y), f.z);
}

void applyWeatherCoat(inout float4 albedo, inout float4 matInfo, float4 coat, float4 p, float up)
{
   if (coat.w <= 0.0)
      return;

   uint flags = (uint)round(matInfo.r * 255.0);
   const bool metalHeld = (flags & 6u) == 0u;   // (hair and skin keep other things where metalness is)
   const float metal = metalHeld ? matInfo.a : 0.0;
   const float n = wxCoatNoise(p.xyz * 7.0);

   // Wet: a film darker and glossier (metal darkens less: it doesn't soak)
   const float wet = saturate(coat.x);
   float wetShow = 0.0;   // how much of it is a water film (for its reflection)
   if (wet > 0.0)
   {
      float film = wet * (0.8 + 0.2 * n);
      albedo.rgb *= lerp(1.0, 0.62, film * (1.0 - 0.6 * metal));
      matInfo.b = min(matInfo.b, lerp(matInfo.b, 0.14, film));

      // Drops: running down the sides in thin columns, beads sitting on top
      const float side = saturate(1.0 - abs(up));
      const float u = (p.x + p.y) * 55.0;
      const float column = floor(u);
      const float h = wxCoatHash(float2(column, 3.1));
      const float across = 1.0 - smoothstep(0.15, 0.5, abs(frac(u) - 0.5));
      const float y = frac(p.w * 3.0 + coat.z * (0.12 + 0.3 * h) + h * 11.0);
      const float runs = step(h, 0.45 * wet) * across * side;
      const float head = 1.0 - smoothstep(0.0, 0.08, y);
      const float trail = (1.0 - smoothstep(0.0, 0.45, y)) * 0.55;
      float drop = runs * max(head, trail);

      const float2 cell = p.xy * 38.0;
      const float2 ci = floor(cell);
      const float hb = wxCoatHash(ci + 0.37);
      const float bead = step(hb, 0.5 * wet) * (1.0 - smoothstep(0.18, 0.32, length(frac(cell) - 0.5 - (hb - 0.25) * 0.3)))
                       * smoothstep(0.25, 0.6, up);
      drop = max(drop, bead);
      wetShow = max(film, drop);

      matInfo.b = lerp(matInfo.b, 0.02, drop);
      albedo.rgb *= lerp(1.0, 0.85, drop);
   }

   // Snow on what faces up, raggedly, further down the slopes the more of it there is (never on the sides)
   const float snow = saturate(coat.y);
   if (snow > 0.0)
   {
      const float lie = saturate((up - (1.0 - snow * 0.75)) * 4.0 + (n - 0.5) * 0.9) * smoothstep(0.0, 0.15, snow);
      albedo.rgb = lerp(albedo.rgb, float3(0.92, 0.93, 0.95), lie);
      matInfo.b = lerp(matInfo.b, 0.7, lie);
      if (metalHeld)
         matInfo.a = lerp(matInfo.a, 0.0, lie);
      wetShow *= 1.0 - lie;
   }

   matInfo.r = (float)(flags | 16u | ((uint)round(saturate(wetShow) * 7.0) << 5)) / 255.0;
}

#endif
