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
** File: fbdev.h
**
**/

#ifndef _fbdev_h_
#define _fbdev_h_

#include <nms_common.h>
#include <nms_util.h>
#include <linux/fb.h>

#define DEBUG_TAG _T("fbdev")

bool IsSupportedPixelFormat(const struct fb_var_screeninfo& vinfo);
bool IsVisibleAreaMapped(const struct fb_var_screeninfo& vinfo, uint32_t lineLength, size_t memorySize);
size_t GetVisibleRowOffset(const struct fb_var_screeninfo& vinfo, uint32_t lineLength, uint32_t row);
void ConvertRowToRGB(const struct fb_var_screeninfo& vinfo, const BYTE *src, BYTE *dst);

#endif
