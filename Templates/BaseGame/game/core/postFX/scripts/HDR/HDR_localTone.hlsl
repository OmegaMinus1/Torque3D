//-----------------------------------------------------------------------------
// Copyright (c) 2026 the Torque3D fork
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

// Local tone mapping with a bilateral grid. The image is cut into
// LT_GW x LT_GH cells, and each cell into LT_GD bins of brightness
// (log2 luminance LT_LO .. LT_HI). A cell's bin holds the mean log2
// luminance of the pixels in that cell with that brightness. Each pixel
// is then moved toward the image's mean by how far its neighbourhood
// (same place, similar brightness) is from that mean, so shadows lift and
// highlights come down without haloes across edges.
//
// The grid lives in one LT_GW*LT_GD x LT_GH texture: bin z of cell (x, y)
// is texel (z * LT_GW + x, y).

#define LT_GW 32.0
#define LT_GH 18.0
#define LT_GD 16.0
#define LT_LO -10.0
#define LT_HI 10.0

float ltLogLum(float3 c)
{
   return clamp(log2(max(hdrLuminance(c), 0.000001)), LT_LO, LT_HI);
}

// The bin's position for log2 luminance l, in bins (0 .. LT_GD).
float ltBin(float l)
{
   return (l - LT_LO) / (LT_HI - LT_LO) * LT_GD;
}
