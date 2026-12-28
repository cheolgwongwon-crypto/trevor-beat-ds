/*
 * tools/nds_stub/fat.h - tiny stub of libfat's <fat.h> so a host compiler can
 * syntax/warning-check source/main.c without devkitARM. It is never used for
 * the real NDS build (which links -lfat from devkitPro).
 */
#ifndef FAT_STUB_H
#define FAT_STUB_H

int fatInitDefault(void);

#endif /* FAT_STUB_H */
