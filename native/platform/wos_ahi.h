/* platform/wos_ahi.h -- AHI output on WarpOS (wos_ahi.c, from OpenCMR2). Plain C. */
#ifndef OPENRA_NATIVE_PLATFORM_WOS_AHI_H
#define OPENRA_NATIVE_PLATFORM_WOS_AHI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fills a block of native interleaved 16-bit stereo. */
typedef void (*AmigaAhiRenderFunc)(int16_t *output, uint32_t frames);

/* rate: the requested rate; the mode's actual rate comes back through it. mode: AHI audio ID,
   0 = the AHI prefs default. Blocks are blockMs
   long, never over maxBlockFrames. 0 on failure (AmigaAhi_Message says why). */
int AmigaAhi_Open(uint32_t *rate, uint32_t mode, uint32_t blockMs, uint32_t maxBlockFrames, AmigaAhiRenderFunc render);
void AmigaAhi_Close(void);
/* Renders whatever the ring needs; no OS call (call once a frame). */
void AmigaAhi_Pump(void);
uint32_t AmigaAhi_GetLatencyMs(void);
/* Prints every AHI audio mode (ID, name, bits, mixing rates, driver) to stdout. 0 on failure. */
int AmigaAhi_ListModes(void);
const char *AmigaAhi_Message(void);
void AmigaAhi_Lock(void);
void AmigaAhi_Unlock(void);

#ifdef __cplusplus
}
#endif

#endif
