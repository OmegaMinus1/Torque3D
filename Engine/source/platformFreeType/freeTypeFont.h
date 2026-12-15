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

#ifndef _FREETYPEFONT_H_
#define _FREETYPEFONT_H_

#ifndef _PLATFORMFONT_H_
#include "platform/platformFont.h"
#endif

/// Fonts on Linux, straight from FreeType with fontconfig choosing the file:
/// no X server needed, so the game runs on Wayland alone. It asks fontconfig
/// for what the old Xft code asked for, and copies Xft's metrics, hinting and
/// glyph cells, so text looks as it did.
class FreeTypeFont : public PlatformFont
{
public:
   FreeTypeFont();
   virtual ~FreeTypeFont();

   bool isValidChar(const UTF16 ch) const override;
   bool isValidChar(const UTF8 *str) const override;

   U32 getFontHeight() const override { return mHeight; }
   U32 getFontBaseLine() const override { return mBaseline; }

   PlatformFont::CharInfo &getCharInfo(const UTF16 ch) const override;
   PlatformFont::CharInfo &getCharInfo(const UTF8 *str) const override;

   bool create(const char *name, dsize_t size, U32 charset = TGE_ANSI_CHARSET) override;

private:
   void* mFace;         ///< FT_Face, kept out of this header.
   S32 mLoadFlags;      ///< FT_LOAD_* from fontconfig's hinting settings.
   bool mEmbolden;      ///< fontconfig asked for a synthetic bold.
   bool mAntialias;
   U32 mHeight;
   U32 mBaseline;
};

#endif // _FREETYPEFONT_H_
