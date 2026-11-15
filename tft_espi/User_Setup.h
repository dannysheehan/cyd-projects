// TFT_eSPI per-board setup selector for these CYD projects.
// Install: copy this file over <Arduino>/libraries/TFT_eSPI/User_Setup.h and copy the
// cyd_setups/ folder next to it (<Arduino>/libraries/TFT_eSPI/cyd_setups/).
// Select a board with a define passed to BOTH C and C++ compiles, e.g.
//   --build-property "compiler.cpp.extra_flags=-DCYD_BOARD4" --build-property "compiler.c.extra_flags=-DCYD_BOARD4"
// No define = board 1 (2-USB ST7789, HA remote).
#if defined(CYD_BOARD2)
  #include "cyd_setups/board2_ili9341_1usb.h"
#elif defined(CYD_BOARD4)
  #include "cyd_setups/board4_st7789_1usb_touch.h"
#elif defined(CYD_BOARD4_ILI9341)
  #include "cyd_setups/board4_ili9341_1usb_touch.h"
#else
  #include "cyd_setups/board1_st7789_2usb.h"
#endif
