#include <lcms2.h>
#include <stdio.h>
#include <stdlib.h>
/* Reference converter for tools/icc-check.py: in.icc, RGB8 on stdin -> sRGB RGB8 on stdout. */
int main(int argc, char **argv) {
  cmsHPROFILE in = cmsOpenProfileFromFile(argv[1], "r");
  cmsHPROFILE out = cmsCreate_sRGBProfile();
  if (!in) return 2;
  cmsHTRANSFORM t = cmsCreateTransform(in, TYPE_RGB_8, out, TYPE_RGB_8, INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOCACHE | cmsFLAGS_NOOPTIMIZE);
  static unsigned char buf[3 << 20], dst[3 << 20];
  size_t n = fread(buf, 1, sizeof buf, stdin);
  cmsDoTransform(t, buf, dst, (cmsUInt32Number)(n / 3));
  fwrite(dst, 1, n, stdout);
  return 0;
}
