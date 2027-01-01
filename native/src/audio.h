// Sound output for BB10 programs: each of their PCM streams is an AAudio stream.
#pragma once
#include "cpu.h"

namespace q {
int audioOpen(int pid, int rate, int voices, int format, int fragment);      // format: QNX's sample format number. Returns a handle or -errno
int audioWrite(int pid, int id, const u8* data, u32 bytes, bool nonblock);   // returns bytes taken or -errno
void audioControl(int pid, int id, int what);                                // 0 close, 1 drop what is queued, 2 wait until played, 3 pause, 4 resume
void audioProcessExit(int pid);
void audioMute(bool m);                                                      // while the app is not on screen
}
