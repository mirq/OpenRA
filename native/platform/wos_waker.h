// platform/wos_waker.h -- the PPC-nap waker (WarpOS only; no-ops elsewhere).
//
// Amiberry's PPC naps when no PPC task is ready and 68k calls then stall
// (~59 s each, porting notes item 4). Start it at the beginning of every
// WarpOS run -- including headless ones: file I/O stalls the same way.
#ifndef OPENRA_WOS_WAKER_H
#define OPENRA_WOS_WAKER_H

#if defined(OPENRA_PORTABLE_BUILD) && !defined(OPENRA_SDL_BUILD) && !defined(OPENRA_M68K_BUILD)
namespace openra_port {
void StartWaker();
void StopWaker();
}
#else
namespace openra_port {
inline void StartWaker() {}
inline void StopWaker() {}
}
#endif
#endif
