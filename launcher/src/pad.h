#pragma once
#include <cstdint>
#include <cstdlib>
enum { PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_START = 0x10, PAD_BACK = 0x20, PAD_L = 0x100, PAD_R = 0x200, PAD_A = 0x1000, PAD_B = 0x2000, PAD_X = 0x4000, PAD_Y = 0x8000 };   // A = the lower face button of any pad
enum { PAD_NONE = -1, PAD_PLAYSTATION, PAD_XBOX, PAD_SWITCH };
struct PadState { uint32_t buttons = 0; int style = PAD_NONE; };
bool pad_read(PadState& s);   // the stick counts as the direction buttons; false = no controller
