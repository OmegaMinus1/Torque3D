//-----------------------------------------------------------------------------
// Going into the water and coming out (WaterEntryPostFX.tscript).
//-----------------------------------------------------------------------------

#include "core/rendering/shaders/gl/hlslCompat.glsl"
#include "core/rendering/shaders/gl/torque.glsl"
#include "shadergen:/autogenConditioners.h"

uniform float  under;      // 0-1, eased: how far under water the view has gone
uniform float  splash;     // 1 going in, to 0
uniform float  wet;        // 1 coming out, to 0 as the lens dries
uniform float  waterTime;  // seconds
uniform float  dropTime;   // seconds since coming out
uniform vec2 oneOverTargetSize;
uniform vec4 targetViewport;
uniform sampler2D inputTex;

in vec2 uv0;
#define IN_uv0 uv0

out vec4 OUT_col;

float hash1(vec2 p)
{
   return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

vec4 sampleView(vec2 uv)
{
   uv.x = clamp(uv.x, targetViewport.x, targetViewport.z);
   uv.y = clamp(uv.y, targetViewport.y, targetViewport.w);
   return texture(inputTex, uv);
}

// A drop on the lens at uv: how far it bends what is behind it, and how
// much of it is drop (0 none). Each cell of a grid may hold one, which
// runs down at its own speed; fewer hold one as the lens dries.
vec3 lensDrop(vec2 uv, float aspect)
{
   vec2 cells = vec2(14.0 * aspect, 14.0);
   vec2 g = uv * cells;
   vec2 id = floor(g);
   float h = hash1(id);
   if (h > wet * 0.9)
      return vec3(0.0);
   // Runs down from where it was when the eye came out.
   float fall = dropTime * (0.03 + 0.25 * hash1(id + 7.0) * hash1(id + 3.0));
   g.y -= fall * cells.y;
   vec2 cell = floor(g);
   if (any(notEqual(cell, id)) && hash1(cell) > wet * 0.9)
      return vec3(0.0);
   vec2 f = fract(g) - vec2(0.3 + 0.4 * hash1(cell + 1.0), 0.3 + 0.4 * hash1(cell + 2.0));
   float r = 0.12 + 0.18 * hash1(cell + 5.0);
   float d = length(f * vec2(1.0, 0.8));
   if (d >= r)
      return vec3(0.0);
   // A little lens: it shows what is behind it flipped and shrunk.
   float edge = saturate((r - d) / (r * 0.25));
   vec2 bend = -f / cells * 2.2;
   return vec3(bend, edge);
}

void main()
{
   vec2 uv = IN_uv0;
   if (under <= 0.0 && splash <= 0.0 && wet <= 0.0)
      { OUT_col = sampleView(uv); return; }

   float aspect = oneOverTargetSize.y / max(oneOverTargetSize.x, 1e-6);

   // Under water: a slow sway, gentler than the old turbulence.
   vec2 sway = vec2(sin(uv.y * 7.0 + waterTime * 1.7), cos(uv.x * 6.0 + waterTime * 1.3)) * (0.0035 * under);
   uv += sway;

   // On the lens coming out.
   float dropShare = 0.0;
   if (wet > 0.0)
   {
      vec3 drop = lensDrop(uv, aspect);
      uv += drop.xy * drop.z;
      dropShare = drop.z;
   }

   vec4 c = sampleView(uv);

   // Soft under water, more in the splash, a touch in the drops.
   float soft = saturate(under * 0.55 + splash + dropShare * 0.35);
   if (soft > 0.0)
   {
      vec2 px = oneOverTargetSize * (1.5 + 4.0 * splash);
      vec4 b = vec4(0.0);
      b += sampleView(uv + px * vec2( 1.0,  0.0));
      b += sampleView(uv + px * vec2(-1.0,  0.0));
      b += sampleView(uv + px * vec2( 0.0,  1.0));
      b += sampleView(uv + px * vec2( 0.0, -1.0));
      b += sampleView(uv + px * vec2( 2.0,  2.0));
      b += sampleView(uv + px * vec2(-2.0,  2.0));
      b += sampleView(uv + px * vec2( 2.0, -2.0));
      b += sampleView(uv + px * vec2(-2.0, -2.0));
      c = mix(c, b * 0.125, soft);
   }

   // Darker toward the edges under water.
   vec2 e = IN_uv0 - 0.5;
   c.rgb *= 1.0 - under * 0.35 * saturate(dot(e, e) * 2.2);
   // The splash: the light of the churned water, brighter, clearing.
   c.rgb = mix(c.rgb, c.rgb * 1.25 + 0.04, splash * 0.6);
   OUT_col = c;
}
