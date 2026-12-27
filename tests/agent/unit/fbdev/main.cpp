/*
** NetXMS framebuffer screenshot subagent unit tests
** Copyright (C) 2026 Raden Solutions
*/

#include <nms_common.h>
#include <nms_util.h>
#include <testtools.h>
#include <netxms-version.h>
#include "fbdev.h"

NETXMS_EXECUTABLE_HEADER(test-unit-fbdev)

/**
 * Create screen information for one row framebuffer with given pixel format
 */
static struct fb_var_screeninfo CreateScreenInfo(uint32_t width, uint32_t bpp, uint32_t redOffset, uint32_t redLength,
   uint32_t greenOffset, uint32_t greenLength, uint32_t blueOffset, uint32_t blueLength)
{
   struct fb_var_screeninfo vinfo;
   memset(&vinfo, 0, sizeof(vinfo));
   vinfo.xres = vinfo.xres_virtual = width;
   vinfo.yres = vinfo.yres_virtual = 1;
   vinfo.bits_per_pixel = bpp;
   vinfo.red.offset = redOffset;
   vinfo.red.length = redLength;
   vinfo.green.offset = greenOffset;
   vinfo.green.length = greenLength;
   vinfo.blue.offset = blueOffset;
   vinfo.blue.length = blueLength;
   return vinfo;
}

/**
 * Check conversion of single pixel
 */
template<typename T> static void AssertPixel(const struct fb_var_screeninfo& vinfo, T pixel, int r, int g, int b)
{
   BYTE rgb[3];
   ConvertRowToRGB(vinfo, reinterpret_cast<const BYTE*>(&pixel), rgb);
   AssertEquals(static_cast<int>(rgb[0]), r);
   AssertEquals(static_cast<int>(rgb[1]), g);
   AssertEquals(static_cast<int>(rgb[2]), b);
}

/**
 * Test pixel conversion
 */
static void TestPixelConversion()
{
   StartTest(_T("Pixel conversion - RGB565"));
   struct fb_var_screeninfo vinfo = CreateScreenInfo(1, 16, 11, 5, 5, 6, 0, 5);
   AssertTrue(IsSupportedPixelFormat(vinfo));
   AssertPixel<uint16_t>(vinfo, 0xF800, 255, 0, 0);
   AssertPixel<uint16_t>(vinfo, 0x07E0, 0, 255, 0);
   AssertPixel<uint16_t>(vinfo, 0x001F, 0, 0, 255);
   AssertPixel<uint16_t>(vinfo, 0x8410, 132, 130, 132);
   EndTest();

   StartTest(_T("Pixel conversion - BGR565"));
   vinfo = CreateScreenInfo(1, 16, 0, 5, 5, 6, 11, 5);
   AssertPixel<uint16_t>(vinfo, 0xF800, 0, 0, 255);
   AssertPixel<uint16_t>(vinfo, 0x07E0, 0, 255, 0);
   AssertPixel<uint16_t>(vinfo, 0x001F, 255, 0, 0);
   EndTest();

   StartTest(_T("Pixel conversion - RGB555"));
   vinfo = CreateScreenInfo(1, 16, 10, 5, 5, 5, 0, 5);
   AssertPixel<uint16_t>(vinfo, 0x7C00, 255, 0, 0);
   AssertPixel<uint16_t>(vinfo, 0x03E0, 0, 255, 0);
   AssertPixel<uint16_t>(vinfo, 0x801F, 0, 0, 255);   // Unused bit is set
   EndTest();

   StartTest(_T("Pixel conversion - 32 bpp"));
   vinfo = CreateScreenInfo(1, 32, 16, 8, 8, 8, 0, 8);
   AssertPixel<uint32_t>(vinfo, 0xFF123456, 0x12, 0x34, 0x56);
   vinfo = CreateScreenInfo(1, 32, 0, 8, 8, 8, 16, 8);
   AssertPixel<uint32_t>(vinfo, 0xFF123456, 0x56, 0x34, 0x12);
   vinfo = CreateScreenInfo(1, 32, 20, 10, 10, 10, 0, 10);
   AssertTrue(IsSupportedPixelFormat(vinfo));
   AssertPixel<uint32_t>(vinfo, 0xC0000000 | (0x3FF << 20) | (0x200 << 10) | 0x004, 255, 128, 1);
   EndTest();

   StartTest(_T("Pixel conversion - 24 bpp"));
   vinfo = CreateScreenInfo(2, 24, 16, 8, 8, 8, 0, 8);
#ifdef WORDS_BIGENDIAN
   static const BYTE src[] = { 0x12, 0x34, 0x56, 0xAB, 0xCD, 0xEF };
#else
   static const BYTE src[] = { 0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB };
#endif
   static const BYTE expected[] = { 0x12, 0x34, 0x56, 0xAB, 0xCD, 0xEF };
   BYTE rgb[6];
   ConvertRowToRGB(vinfo, src, rgb);
   AssertTrue(!memcmp(rgb, expected, sizeof(expected)));
   EndTest();
}

/**
 * Test pixel format validation
 */
static void TestPixelFormatValidation()
{
   StartTest(_T("Pixel format validation"));
   AssertTrue(IsSupportedPixelFormat(CreateScreenInfo(1, 24, 16, 8, 8, 8, 0, 8)));
   AssertFalse(IsSupportedPixelFormat(CreateScreenInfo(1, 8, 0, 8, 0, 8, 0, 8)));
   AssertFalse(IsSupportedPixelFormat(CreateScreenInfo(1, 16, 0, 0, 0, 0, 0, 0)));
   AssertFalse(IsSupportedPixelFormat(CreateScreenInfo(1, 16, 12, 5, 5, 6, 0, 5)));
   AssertFalse(IsSupportedPixelFormat(CreateScreenInfo(1, 32, 0xFFFFFFFF, 8, 8, 8, 0, 8)));
   AssertFalse(IsSupportedPixelFormat(CreateScreenInfo(1, 32, 0, 33, 8, 8, 0, 8)));
   EndTest();
}

/**
 * Test location of visible area
 */
static void TestVisibleArea()
{
   StartTest(_T("Visible area - pan offsets"));
   struct fb_var_screeninfo vinfo = CreateScreenInfo(100, 32, 16, 8, 8, 8, 0, 8);
   vinfo.xres_virtual = 120;
   vinfo.yres = 50;
   vinfo.yres_virtual = 100;
   AssertEquals(GetVisibleRowOffset(vinfo, 512, 0), static_cast<size_t>(0));
   AssertEquals(GetVisibleRowOffset(vinfo, 512, 3), static_cast<size_t>(3 * 512));
   vinfo.xoffset = 20;
   vinfo.yoffset = 50;
   AssertEquals(GetVisibleRowOffset(vinfo, 512, 0), static_cast<size_t>(50 * 512 + 80));
   AssertEquals(GetVisibleRowOffset(vinfo, 512, 49), static_cast<size_t>(99 * 512 + 80));
   EndTest();

   StartTest(_T("Visible area - memory size check"));
   AssertTrue(IsVisibleAreaMapped(vinfo, 512, 100 * 512));
   AssertTrue(IsVisibleAreaMapped(vinfo, 512, 99 * 512 + 480));
   AssertFalse(IsVisibleAreaMapped(vinfo, 512, 99 * 512 + 479));
   AssertFalse(IsVisibleAreaMapped(vinfo, 512, 0));
   vinfo.yoffset = 0xFFFFFFFF;
   AssertFalse(IsVisibleAreaMapped(vinfo, 512, 100 * 512));
   EndTest();

   StartTest(_T("Visible area - vertical wrap"));
   vinfo.yoffset = 80;
   AssertFalse(IsVisibleAreaMapped(vinfo, 512, 100 * 512));
   vinfo.vmode = FB_VMODE_YWRAP;
   AssertTrue(IsVisibleAreaMapped(vinfo, 512, 100 * 512));
   AssertEquals(GetVisibleRowOffset(vinfo, 512, 19), static_cast<size_t>(99 * 512 + 80));
   AssertEquals(GetVisibleRowOffset(vinfo, 512, 20), static_cast<size_t>(80));
   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);
   TestPixelConversion();
   TestPixelFormatValidation();
   TestVisibleArea();
   return 0;
}
