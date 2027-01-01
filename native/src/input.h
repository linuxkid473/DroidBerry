// Touches and keys on their way into BB10. Coordinates are BB10 display pixels; y may go past the bottom edge (the lower bezel).
#pragma once
#include "space.h"
namespace q {
struct InputEvent { u32 kind = 0, v[7] = {}; };
void inputTouch(int event, int finger, int x, int y);                         // event 0 down, 1 move, 2 up
void inputKey(u32 sym, bool down, u32 mods = 0, u32 cap = 0, bool repeat = false);
void inputBattery(int level, int state);        // percent; 0 on battery, 1 plugged in, 2 charging
void inputNetwork(int kind);                      // 0 offline, 1 Wi-Fi, 2 mobile
bool inputWait(InputEvent& e, int ms);
void inputCommand(const char* line);                                          // "tap X Y", "swipe X0 Y0 X1 Y1 MS", "key HEX", "text ...", "snap FILE", "wait MS"
}
