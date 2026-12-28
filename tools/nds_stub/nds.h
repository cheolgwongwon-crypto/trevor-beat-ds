/*
 * tools/nds_stub/nds.h - tiny stub of the libnds v2 (calico) API used by
 * source/main.c, ONLY so a host compiler can syntax/warning-check main.c
 * without devkitARM. It is never used for the real NDS build.
 */
#ifndef NDS_STUB_H
#define NDS_STUB_H

#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define POWER_ALL_2D 0x0001
#define MODE_5_2D 5

/* calico system clock / tick counter (calico/system/sysclock.h + tick.h) */
#define SYSTEM_CLOCK 0x1FF61FE
#define TICK_FREQ (SYSTEM_CLOCK / 64)

typedef enum { VRAM_A_MAIN_BG = 1 } VRAM_A_TYPE;
typedef enum { VRAM_C_SUB_BG = 3 } VRAM_C_TYPE;
typedef enum { BgType_Bmp16 = 0 } BgType;
typedef enum { BgSize_B16_256x256 = 0 } BgSize;
typedef enum {
    DutyCycle_12 = 0,
    DutyCycle_25 = 1,
    DutyCycle_50 = 2,
    DutyCycle_75 = 3
} DutyCycle;

#define KEY_TOUCH 0x1000

typedef struct {
    u16 px, py;
    u16 x, y;
} touchPosition;

#define RGB15(r, g, b) ((u16)(0x8000u | (u16)(r) | ((u16)(g) << 5) | ((u16)(b) << 10)))

extern volatile u16 REG_VCOUNT;
extern u16 *BG_GFX;
extern u16 *BG_GFX_SUB;

void powerOn(u32 bits);
void videoSetMode(u32 mode);
void videoSetModeSub(u32 mode);
void vramSetBankA(VRAM_A_TYPE bank);
void vramSetBankC(VRAM_C_TYPE bank);
int bgInit(int layer, BgType type, BgSize size, int mapBase, int tileBase);
int bgInitSub(int layer, BgType type, BgSize size, int mapBase, int tileBase);
void lcdMainOnTop(void);

void soundEnable(void);
void soundDisable(void);
int soundPlayPSG(DutyCycle duty, u16 freq, u8 volume, u8 pan);
int soundPlayNoise(u16 freq, u8 volume, u8 pan);
void soundKill(int channel);
void soundSetFreq(int channel, u16 freq);

void tickInit(void);
u64 tickGetCount(void);

int pmMainLoop(void);

void scanKeys(void);
u16 keysDown(void);
u16 keysHeld(void);
int touchRead(touchPosition *touchPos);

void DC_FlushRange(const void *base, u32 size);
void swiWaitForVBlank(void);
void dmaCopyWords(int channel, const void *source, void *dest, u32 size);

#endif /* NDS_STUB_H */
