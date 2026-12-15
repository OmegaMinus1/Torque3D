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

#include "platform/platform.h"
#include "platformFreeType/freeTypeFont.h"

#include "console/console.h"
#include "core/strings/stringFunctions.h"
#include "core/strings/unicode.h"
#include "platformPOSIX/platformPOSIX.h"   // stristr

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H
#include <fontconfig/fontconfig.h>
#include <fontconfig/fcfreetype.h>

static FT_Library sFreeType = NULL;

static FT_Library freeTypeLibrary()
{
   if (!sFreeType && FT_Init_FreeType(&sFreeType) != 0)
   {
      Con::errorf("FreeTypeFont: FreeType didn't start");
      sFreeType = NULL;
   }
   return sFreeType;
}

static FcBool patternBool(FcPattern* pattern, const char* object, FcBool fallback)
{
   FcBool value;
   return FcPatternGetBool(pattern, object, 0, &value) == FcResultMatch ? value : fallback;
}

static int patternInt(FcPattern* pattern, const char* object, int fallback)
{
   int value;
   return FcPatternGetInteger(pattern, object, 0, &value) == FcResultMatch ? value : fallback;
}

// The pattern the Xft code built: the same names, the same size cut and the
// same low DPI ("the native DPI makes fonts too big for the widgets").
static FcPattern* buildPattern(const char* name, S32 size)
{
   const char* family = name;
   if (dStrlen(family) == 0)
      family = "arial";
   else if (stristr(name, "arial") != NULL)
      family = "arial";
   else if (stristr(name, "lucida console") != NULL)
      family = "lucida console";

   const char* weight = stristr(name, "bold") != NULL ? "bold" : "medium";
   const char* slant = stristr(name, "italic") != NULL ? "italic" : "roman";

   const S32 points = size - 2 - (S32)((F32)size * 0.1f);
   char spec[512];
   dSprintf(spec, sizeof(spec), "%s-%d:%s:slant=%s:dpi=76", family, points, weight, slant);
   return FcNameParse((const FcChar8*)spec);
}

// fontconfig's match with Xft's defaults for what nothing set: antialiased,
// hinted, full hinting, no autohinter (XftDefaultSubstitute).
static FcPattern* matchPattern(FcPattern* pattern)
{
   FcConfigSubstitute(NULL, pattern, FcMatchPattern);
   FcValue value;
   if (FcPatternGet(pattern, FC_ANTIALIAS, 0, &value) != FcResultMatch)
      FcPatternAddBool(pattern, FC_ANTIALIAS, FcTrue);
   if (FcPatternGet(pattern, FC_HINTING, 0, &value) != FcResultMatch)
      FcPatternAddBool(pattern, FC_HINTING, FcTrue);
   if (FcPatternGet(pattern, FC_HINT_STYLE, 0, &value) != FcResultMatch)
      FcPatternAddInteger(pattern, FC_HINT_STYLE, FC_HINT_FULL);
   if (FcPatternGet(pattern, FC_AUTOHINT, 0, &value) != FcResultMatch)
      FcPatternAddBool(pattern, FC_AUTOHINT, FcFalse);
   FcDefaultSubstitute(pattern);

   FcResult result;
   return FcFontMatch(NULL, pattern, &result);
}

PlatformFont *createPlatformFont(const char *name, dsize_t size, U32 charset /* = TGE_ANSI_CHARSET */)
{
   PlatformFont *font = new FreeTypeFont;
   if (font->create(name, size, charset))
      return font;

   delete font;
   return NULL;
}

FreeTypeFont::FreeTypeFont()
   : mFace(NULL), mLoadFlags(FT_LOAD_DEFAULT), mEmbolden(false), mAntialias(true), mHeight(0), mBaseline(0)
{
}

FreeTypeFont::~FreeTypeFont()
{
   if (mFace)
      FT_Done_Face((FT_Face)mFace);
}

bool FreeTypeFont::create(const char *name, dsize_t size, U32 charset)
{
   FT_Library library = freeTypeLibrary();
   if (!library || !FcInit())
   {
      Con::errorf("FreeTypeFont: no FreeType or fontconfig for font '%s'", name);
      return false;
   }

   FcPattern* pattern = buildPattern(name, (S32)size);
   FcPattern* match = pattern ? matchPattern(pattern) : NULL;
   if (pattern)
      FcPatternDestroy(pattern);

   FcChar8* file = NULL;
   if (!match || FcPatternGetString(match, FC_FILE, 0, &file) != FcResultMatch)
   {
      Con::errorf("Error: Could not load font -%s-", name);
      if (match)
         FcPatternDestroy(match);
      return false;
   }

   double pixelSize = 12.0;
   FcPatternGetDouble(match, FC_PIXEL_SIZE, 0, &pixelSize);
   double aspect = 1.0;
   FcPatternGetDouble(match, FC_ASPECT, 0, &aspect);

   FT_Face face = NULL;
   if (FT_New_Face(library, (const char*)file, patternInt(match, FC_INDEX, 0), &face) != 0)
   {
      Con::errorf("Error: Could not load font -%s- from %s", name, (const char*)file);
      FcPatternDestroy(match);
      return false;
   }

   // Sizes and load flags the way Xft (xftfreetype.c) sets them.
   const FT_F26Dot6 ySize = (FT_F26Dot6)(pixelSize * 64.0);
   const FT_F26Dot6 xSize = (FT_F26Dot6)(pixelSize * aspect * 64.0);
   if (FT_Set_Char_Size(face, xSize, ySize, 0, 0) != 0 && face->num_fixed_sizes > 0)
      FT_Select_Size(face, 0);

   mAntialias = patternBool(match, FC_ANTIALIAS, FcTrue);
   const bool hinting = patternBool(match, FC_HINTING, FcTrue);
   const int hintStyle = patternInt(match, FC_HINT_STYLE, FC_HINT_FULL);

   S32 flags = FT_LOAD_DEFAULT;
   if (!hinting || hintStyle == FC_HINT_NONE)
      flags |= FT_LOAD_NO_HINTING;
   if (!mAntialias)
      flags |= FT_LOAD_TARGET_MONO;
   else if (hintStyle == FC_HINT_SLIGHT || hintStyle == FC_HINT_MEDIUM)
      flags |= FT_LOAD_TARGET_LIGHT;
   else
      flags |= FT_LOAD_TARGET_NORMAL;
   if (patternBool(match, FC_AUTOHINT, FcFalse))
      flags |= FT_LOAD_FORCE_AUTOHINT;
   if (!patternBool(match, FC_EMBEDDED_BITMAP, FcTrue))
      flags |= FT_LOAD_NO_BITMAP;
   mLoadFlags = flags;
   mEmbolden = patternBool(match, FC_EMBOLDEN, FcFalse);

   const FT_Size_Metrics& metrics = face->size->metrics;
   const S32 descent = -(S32)(metrics.descender >> 6);   // descender is negative: floor
   const S32 ascent = (S32)((metrics.ascender + 63) >> 6);
   mBaseline = (U32)ascent;
   mHeight = (U32)((metrics.height + 63) >> 6);
   if (mHeight == 0)
      mHeight = (U32)(ascent + descent);

   mFace = face;
   FcPatternDestroy(match);
   return true;
}

bool FreeTypeFont::isValidChar(const UTF16 ch) const
{
   // The range the X11 fonts drew; anything past it only where the face has it.
   if (ch < 0x20)
      return false;
   if (ch <= 0x100)
      return true;
   return mFace && FT_Get_Char_Index((FT_Face)mFace, ch) != 0;
}

bool FreeTypeFont::isValidChar(const UTF8 *str) const
{
   return isValidChar(oneUTF32toUTF16(oneUTF8toUTF32(str, NULL)));
}

PlatformFont::CharInfo &FreeTypeFont::getCharInfo(const UTF16 ch) const
{
   static PlatformFont::CharInfo c;
   dMemset(&c, 0, sizeof(c));
   c.bitmapIndex = 0;
   c.height = mHeight;
   c.yOrigin = (S32)mBaseline;

   FT_Face face = (FT_Face)mFace;
   if (!face || FT_Load_Char(face, ch, mLoadFlags) != 0)
      return c;

   FT_GlyphSlot slot = face->glyph;
   if (mEmbolden)
      FT_GlyphSlot_Embolden(slot);

   // Xft's advance: the hinted one, rounded to whole pixels.
   const S32 advance = (S32)((slot->advance.x + 32) >> 6);
   c.xIncrement = advance;
   c.width = advance > 0 ? advance : 0;
   if (c.width == 0 || c.height == 0)
      return c;

   if (FT_Render_Glyph(slot, mAntialias ? FT_RENDER_MODE_NORMAL : FT_RENDER_MODE_MONO) != 0)
      return c;

   // As the X11 code did: one cell the glyph's advance wide and the font's
   // height tall, the glyph drawn at pen x 0 on the baseline, clipped to it.
   const U32 cellSize = c.width * c.height;
   c.bitmapData = new U8[cellSize];
   dMemset(c.bitmapData, 0, cellSize);

   const FT_Bitmap& bitmap = slot->bitmap;
   const S32 left = slot->bitmap_left;
   const S32 top = (S32)mBaseline - slot->bitmap_top;
   for (U32 row = 0; row < bitmap.rows; row++)
   {
      const S32 y = top + (S32)row;
      if (y < 0 || y >= (S32)c.height)
         continue;
      const U8* src = bitmap.buffer + (S32)row * bitmap.pitch;
      for (U32 col = 0; col < bitmap.width; col++)
      {
         const S32 x = left + (S32)col;
         if (x < 0 || x >= (S32)c.width)
            continue;
         U8 coverage;
         if (bitmap.pixel_mode == FT_PIXEL_MODE_MONO)
            coverage = (src[col >> 3] & (0x80 >> (col & 7))) ? 255 : 0;
         else
            coverage = src[col];
         c.bitmapData[y * c.width + x] = coverage;
      }
   }
   return c;
}

PlatformFont::CharInfo &FreeTypeFont::getCharInfo(const UTF8 *str) const
{
   return getCharInfo(oneUTF32toUTF16(oneUTF8toUTF32(str, NULL)));
}
