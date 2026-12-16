/* psx_gpu_preference.c — ask a hybrid-graphics Windows PC for its dedicated GPU.
 *
 * On a PC with both integrated and dedicated graphics, the NVIDIA (Optimus)
 * and AMD (switchable graphics) drivers start a program on the integrated chip
 * unless its .exe exports these two symbols, which the drivers read when the
 * program starts. Upscaled rendering at display resolution is far beyond what
 * an integrated chip keeps up with, and players had no sign which GPU was used.
 *
 * Nothing changes on a PC with one GPU. Windows' Settings > System > Display >
 * Graphics and the driver's control panel still take precedence. The symbols
 * only work when exported from the .exe itself (not a DLL), so this file is
 * compiled straight into each game executable. A title that defines its own
 * copy of either symbol will fail to link; build with
 * -DPSX_PREFER_DEDICATED_GPU=OFF to leave them out. */

#if defined(_WIN32)
#include <stdint.h>

__declspec(dllexport) uint32_t NvOptimusEnablement = 0x00000001u;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
#endif
