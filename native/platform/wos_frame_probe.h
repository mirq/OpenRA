#ifndef OPENRA_WOS_FRAME_PROBE_H
#define OPENRA_WOS_FRAME_PROBE_H

namespace openra_port {

#if defined(OPENRA_PORTABLE_BUILD) && !defined(OPENRA_SDL_BUILD) && !defined(OPENRA_M68K_BUILD)
// Emulator diagnostics only. Unset OPENRA_FRAME_PROBE for normal runs:
// each marker otherwise makes an extra DOS write.
void StartWosFrameProbe();
void MarkWosFrameProbe(const char* stage);
void SetWosProbeFrame(unsigned frame);
void StopWosFrameProbe();
#else
inline void StartWosFrameProbe() {}
inline void MarkWosFrameProbe(const char*) {}
inline void SetWosProbeFrame(unsigned) {}
inline void StopWosFrameProbe() {}
#endif

}
#endif
