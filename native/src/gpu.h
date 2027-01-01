// The phone's GPU as seen by BB10: window buffers, the compositor, and EGL/GLES calls passed straight to the phone's driver.
#pragma once
#include "kernel.h"
#include <atomic>
struct ANativeWindow;
namespace q {
void gpuSvc(Kernel& k, Thread& t);                         // svc #0x60 from the guest driver libraries
void gpuConfigure(int w, int h, int mmW, int mmH);         // the BB10 display, before anything starts
void gpuSetWindow(ANativeWindow* w);                       // where the display appears; null while in the background
void gpuThreadExit();                                      // a guest thread is ending: let go of its GL context
void gpuProcessExit(int pid);
extern std::atomic<int> gpuKeyboard;                       // height of BB10's on-screen keyboard, 0 while it is down
bool gpuSnapshot(const std::string& path);                 // raw RGBA of the display, for tests
bool gpuAwake(); extern bool gpuLogFrames;   // logs pauses between frames                                          // BB10 has drawn its status bar
std::string gpuStats(); void gpuRate();                   // logs frames since the last call
}
