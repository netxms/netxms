/*
** NetXMS Framebuffer Screenshot Subagent
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: pixels.cpp
**
**/

#include "fbdev.h"

/**
 * Check that color field is present and located within the pixel
 */
static inline bool IsValidColorField(const struct fb_bitfield& field, uint32_t bitsPerPixel)
{
   return (field.length > 0) && (field.length <= bitsPerPixel) && (field.offset <= bitsPerPixel - field.length);
}

/**
 * Check if framebuffer has pixel format that can be converted to RGB
 */
bool IsSupportedPixelFormat(const struct fb_var_screeninfo& vinfo)
{
   uint32_t bpp = vinfo.bits_per_pixel;
   return ((bpp == 16) || (bpp == 24) || (bpp == 32)) &&
      IsValidColorField(vinfo.red, bpp) && IsValidColorField(vinfo.green, bpp) && IsValidColorField(vinfo.blue, bpp);
}

/**
 * Check if visible area wraps from the last line of virtual screen to the first one
 */
static inline bool IsVerticalWrap(const struct fb_var_screeninfo& vinfo)
{
   return ((vinfo.vmode & FB_VMODE_YWRAP) != 0) && (vinfo.yres_virtual > 0);
}

/**
 * Check that visible area is completely within framebuffer memory
 */
bool IsVisibleAreaMapped(const struct fb_var_screeninfo& vinfo, uint32_t lineLength, size_t memorySize)
{
   if ((vinfo.xres == 0) || (vinfo.yres == 0))
      return false;

   uint64_t lastRow = static_cast<uint64_t>(vinfo.yoffset) + vinfo.yres - 1;
   if (IsVerticalWrap(vinfo) && (lastRow >= vinfo.yres_virtual))
      lastRow = vinfo.yres_virtual - 1;
   uint64_t rowEnd = (static_cast<uint64_t>(vinfo.xoffset) + vinfo.xres) * (vinfo.bits_per_pixel / 8);
   return (rowEnd <= memorySize) && (lastRow * lineLength <= memorySize - rowEnd);
}

/**
 * Get offset of first visible pixel of given visible row from the start of framebuffer memory
 */
size_t GetVisibleRowOffset(const struct fb_var_screeninfo& vinfo, uint32_t lineLength, uint32_t row)
{
   uint64_t line = static_cast<uint64_t>(vinfo.yoffset) + row;
   if (IsVerticalWrap(vinfo))
      line %= vinfo.yres_virtual;
   return static_cast<size_t>(line * lineLength + static_cast<uint64_t>(vinfo.xoffset) * (vinfo.bits_per_pixel / 8));
}

/**
 * Read pixel value (color field offsets are relative to pixel value in host byte order)
 */
static inline uint32_t ReadPixel(const BYTE *p, uint32_t bytesPerPixel)
{
   if (bytesPerPixel == 4)
   {
      uint32_t v;
      memcpy(&v, p, 4);
      return v;
   }
   if (bytesPerPixel == 2)
   {
      uint16_t v;
      memcpy(&v, p, 2);
      return v;
   }
#ifdef WORDS_BIGENDIAN
   return (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
#else
   return (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[0];
#endif
}

/**
 * Extract color field from pixel value and scale it to 8 bits
 */
static inline BYTE ExtractColor(uint32_t pixel, const struct fb_bitfield& field)
{
   uint32_t v = pixel >> field.offset;
   if (field.length >= 8)
      return static_cast<BYTE>(v >> (field.length - 8));
   uint32_t maxValue = (1u << field.length) - 1;
   return static_cast<BYTE>(((v & maxValue) * 255 + maxValue / 2) / maxValue);
}

/**
 * Convert one row of visible pixels to 8 bit per channel RGB. Pixel format should be checked with IsSupportedPixelFormat().
 */
void ConvertRowToRGB(const struct fb_var_screeninfo& vinfo, const BYTE *src, BYTE *dst)
{
   uint32_t bytesPerPixel = vinfo.bits_per_pixel / 8;
   for (uint32_t x = 0; x < vinfo.xres; x++)
   {
      uint32_t pixel = ReadPixel(src, bytesPerPixel);
      *dst++ = ExtractColor(pixel, vinfo.red);
      *dst++ = ExtractColor(pixel, vinfo.green);
      *dst++ = ExtractColor(pixel, vinfo.blue);
      src += bytesPerPixel;
   }
}
