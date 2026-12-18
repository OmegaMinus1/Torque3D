//-----------------------------------------------------------------------------
// Copyright (c) 2012 GarageGames, LLC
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

// Vivid colour ($pref::Video::vividColor): see vividColorP.hlsl.

#include "core/rendering/shaders/gl/hlslCompat.glsl"
#include "core/rendering/shaders/gl/torque.glsl"

uniform sampler2D backBuffer;
uniform float vividColor;

in vec2 uv0;

out vec4 OUT_col;

void main()
{
   vec4 color = texture( backBuffer, uv0.xy );
   vec3 v;
   v.r = dot( color.rgb, vec3(  1.2249, -0.2247,  0.0    ) );
   v.g = dot( color.rgb, vec3( -0.0420,  1.0419,  0.0    ) );
   v.b = dot( color.rgb, vec3( -0.0197, -0.0786,  1.0979 ) );
   color.rgb = mix( color.rgb, clamp( v, 0.0, 1.0 ), vividColor );
   OUT_col = color;
}
