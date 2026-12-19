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

// GLSL twin of weatherCoat.hlsl (keep the two the same).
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

#ifndef WEATHER_COAT_GLSL
#define WEATHER_COAT_GLSL

float clamp01(float v) { return clamp(v, 0.0, 1.0); }

float wxCoatHash(vec2 p)
{
   return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float wxCoatNoise(vec3 p)
{
   vec3 i = floor(p);
   vec3 f = fract(p);
   f = f * f * (3.0 - 2.0 * f);
   vec2 o = i.xy + i.z * vec2(37.0, 17.0);
   float a = mix(wxCoatHash(o), wxCoatHash(o + vec2(1, 0)), f.x);
   float b = mix(wxCoatHash(o + vec2(0, 1)), wxCoatHash(o + vec2(1, 1)), f.x);
   float c = mix(wxCoatHash(o + vec2(37, 17)), wxCoatHash(o + vec2(38, 17)), f.x);
   float d = mix(wxCoatHash(o + vec2(37, 18)), wxCoatHash(o + vec2(38, 18)), f.x);
   return mix(mix(a, b, f.y), mix(c, d, f.y), f.z);
}

void applyWeatherCoat(inout vec4 albedo, inout vec4 matInfo, vec4 coat, vec4 p, float up)
{
   if (coat.w <= 0.0)
      return;

   uint flags = uint(round(matInfo.r * 255.0));
   bool metalHeld = (flags & 6u) == 0u;   // (hair and skin keep other things where metalness is)
   float metal = metalHeld ? matInfo.a : 0.0;
   float n = wxCoatNoise(p.xyz * 7.0);

   // Wet: a film darker and glossier (metal darkens less: it doesn't soak)
   float wet = clamp01(coat.x);
   float wetShow = 0.0;   // how much of it is a water film (for its reflection)
   if (wet > 0.0)
   {
      float film = wet * (0.8 + 0.2 * n);
      albedo.rgb *= mix(1.0, 0.62, film * (1.0 - 0.6 * metal));
      matInfo.b = min(matInfo.b, mix(matInfo.b, 0.14, film));

      // Drops: running down the sides in thin columns, beads sitting on top
      float side = clamp01(1.0 - abs(up));
      float u = (p.x + p.y) * 55.0;
      float column = floor(u);
      float h = wxCoatHash(vec2(column, 3.1));
      float across = 1.0 - smoothstep(0.15, 0.5, abs(fract(u) - 0.5));
      float y = fract(p.w * 3.0 + coat.z * (0.12 + 0.3 * h) + h * 11.0);
      float runs = step(h, 0.45 * wet) * across * side;
      float head = 1.0 - smoothstep(0.0, 0.08, y);
      float trail = (1.0 - smoothstep(0.0, 0.45, y)) * 0.55;
      float drop = runs * max(head, trail);

      vec2 cell = p.xy * 38.0;
      vec2 ci = floor(cell);
      float hb = wxCoatHash(ci + 0.37);
      float bead = step(hb, 0.5 * wet) * (1.0 - smoothstep(0.18, 0.32, length(fract(cell) - 0.5 - (hb - 0.25) * 0.3)))
                       * smoothstep(0.25, 0.6, up);
      drop = max(drop, bead);
      wetShow = max(film, drop);

      matInfo.b = mix(matInfo.b, 0.02, drop);
      albedo.rgb *= mix(1.0, 0.85, drop);
   }

   // Snow on what faces up, raggedly, further down the slopes the more of it there is (never on the sides)
   float snow = clamp01(coat.y);
   if (snow > 0.0)
   {
      float lie = clamp01((up - (1.0 - snow * 0.75)) * 4.0 + (n - 0.5) * 0.9) * smoothstep(0.0, 0.15, snow);
      albedo.rgb = mix(albedo.rgb, vec3(0.92, 0.93, 0.95), lie);
      matInfo.b = mix(matInfo.b, 0.7, lie);
      if (metalHeld)
         matInfo.a = mix(matInfo.a, 0.0, lie);
      wetShow *= 1.0 - lie;
   }

   matInfo.r = float(flags | 16u | (uint(round(clamp01(wetShow) * 7.0)) << 5)) / 255.0;
}

#endif
