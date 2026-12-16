// -*- c++ -*-
//
//  'Moe' window sitter for BeOS.
//  Copyright (C) 2001
//  Okada Jun (yun@be-in.org)
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, write to the Free Software
//  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
//
//  Moe is window sitter running on BeOS Intel and PPC,
//  originally designed and developed by Okada Jun in 2001.
//  http://www.be-in.org/~yun/
//


#include <dlfcn.h>
#include <cstdlib>
#include <View.h>
#include "MoeUtils.h"


static inline rgb_color
mix_color(const rgb_color *color, uint32 n)
{
  uint32 i, red, green, blue, alpha;
  rgb_color result;

  for  (i = red = green = blue = alpha = 0; i < n; i++)
    {
      red   += color[i].red;
      blue  += color[i].blue;
      green += color[i].green;
      alpha += color[i].alpha;
    }
  
  result.red   = red / n;
  result.blue  = blue / n;
  result.green = green / n;
  result.alpha = alpha / n;

  return result;
}


void
MoeUtils::TransparentLeftTop(BBitmap *bitmap)
{
  rgb_color leftTopColor, *color, *colorTop;
  uint32 i, n;
  bool hasAlphaChannel = false;

  colorTop = reinterpret_cast<rgb_color*>(bitmap->Bits());
  leftTopColor = *colorTop;
  n = bitmap->BitsLength() / sizeof(rgb_color);

  // Check if image has a real alpha channel (mixed alpha values)
  // vs BMP-style images where all alpha values are identical.
  for (i = 1, color = colorTop + 1; i < n; i++, color++)
    if (color->alpha != leftTopColor.alpha)
      {
	hasAlphaChannel = true;
	break;
      }

  if (!hasAlphaChannel)
    {
      // BMP Translator BUG workaround: all alpha values are identical,
      // so this is a BMP-style image without real alpha channel.
      // Force all alpha to 255 and use the top-left pixel color as
      // the transparency key color.
      leftTopColor.alpha = 255;
      for (i = 0, color = colorTop; i < n; i++, color++)
	color->alpha = 255;
    }

  // Fill transparent pixels with B_TRANSPARENT_32_BIT.
  for (i = 0, color = colorTop; i < n; i++, color++)
    {
      if (hasAlphaChannel)
	{
	  // PNG with real alpha channel: only use alpha == 0 for
	  // transparency. Do NOT use the top-left pixel as a key color,
	  // because if it's opaque (part of the character), all pixels
	  // with the same color would be incorrectly made transparent.
	  if (color->alpha == 0)
	    *color = B_TRANSPARENT_32_BIT;
	}
      else
	{
	  // BMP-style image: use the top-left pixel color as key color
	  // to determine which pixels are background (transparent).
	  if (color->alpha == 0 || *color == leftTopColor)
	    *color = B_TRANSPARENT_32_BIT;
	}
    }
}


BBitmap *
MoeUtils::EnsureRGBA32(BBitmap *bitmap)
{
  if (bitmap->ColorSpace() == B_RGBA32)
    return bitmap;

  // Create a new B_RGBA32 bitmap and copy pixel data row by row.
  // Raw memcpy preserves the alpha byte exactly as-is, unlike
  // ImportBits which may set alpha=255 when converting from B_RGB32
  // (a "no alpha" format) to B_RGBA32 (an "with alpha" format).
  BBitmap *rgba = new BBitmap(bitmap->Bounds(), B_RGBA32);
  int32 h = bitmap->Bounds().IntegerHeight() + 1;
  int32 srcBpr = bitmap->BytesPerRow();
  int32 dstBpr = rgba->BytesPerRow();
  int32 rowBytes = srcBpr < dstBpr ? srcBpr : dstBpr;
  for (int32 y = 0; y < h; y++)
    ::memcpy((char*)rgba->Bits() + y * dstBpr,
	     (char*)bitmap->Bits() + y * srcBpr,
	     rowBytes);
  delete bitmap;
  return rgba;
}


void
MoeUtils::MapBitmap(BBitmap *dist, const BBitmap *src,
		    const BRect *srcRect)
{
  BBitmap *buf;
  BView *bufView;
  int x, y;
  rgb_color c[4];

  buf = new BBitmap(BRect(0, 0,
			  (dist->Bounds().right + 1) * 2 - 1,
			  (dist->Bounds().bottom + 1) * 2 - 1),
		    B_RGBA32, true);
  
  bufView = new BView(buf->Bounds(), "", 0, B_WILL_DRAW);
  buf->Lock();
  buf->AddChild(bufView);
  if (srcRect)
    bufView->DrawBitmap(src, *srcRect, buf->Bounds());
  else
    bufView->DrawBitmap(src, src->Bounds(), buf->Bounds());
  bufView->Sync();
  buf->Unlock();

  for (x = 0; x <= dist->Bounds().right; x++)
    for (y = 0; y <= dist->Bounds().bottom; y++)
      {
	c[0] = *pixel_at(buf, x * 2    , y * 2    );
	c[1] = *pixel_at(buf, x * 2 + 1, y * 2    );
	c[2] = *pixel_at(buf, x * 2    , y * 2 + 1);
	c[3] = *pixel_at(buf, x * 2 + 1, y * 2 + 1);

	*pixel_at(dist, x, y) = mix_color(c, 4);
      }

  delete buf;
}


float
MoeUtils::Rand(void)
{
  static bool isInitiarized;

  if (! isInitiarized)
    {
      ::srand(::system_time());
      isInitiarized = true;
    }
  
  return float(::rand()) / RAND_MAX;
}


int32
MoeUtils::Rand(int32 max)
{
  return int(Rand() * max);
}





// B_TRANSPARENT_WINDOW in RenkuOS's <Window.h>; not in Haiku's headers.
static const uint32 kTransparentWindow = 0x80000000;


bool
MoeUtils::IsCompositedDesktop(void)
{
  // The answer does not change while app_server runs. The function only
  // exists in RenkuOS's libbe, so look it up instead of linking to it.
  static int32 sComposited = -1;
  if (sComposited < 0)
    {
      bool (*composited)(void) = NULL;
      void *libbe = dlopen("libbe.so", RTLD_LAZY);
      if (libbe != NULL)
	composited = (bool (*)(void))dlsym(libbe, "is_composited_desktop");
      sComposited = (composited != NULL && composited()) ? 1 : 0;
      if (getenv("MOE_NO_TRANSPARENCY") != NULL)
	sComposited = 0;
    }
  return sComposited == 1;
}


uint32
MoeUtils::TransparentWindowFlag(void)
{
  return IsCompositedDesktop() ? kTransparentWindow : 0;
}
