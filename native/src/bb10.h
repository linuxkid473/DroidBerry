// The BB10 machine: its file layout, environment and first program. Shared by the app and the command-line tester.
#pragma once
#include "kernel.h"
namespace q {
// The device BB10 is told it runs on: a Passport with its square screen, or a touch-only phone such as the Z10.
struct Device { int w = 1440, h = 1440; bool touch = false; };
void bb10Setup(Kernel& k, const std::string& root, Device d = {});       // root holds boot/ os/ user/ gpu/ and gets rw/
std::vector<std::string> bb10Env();
}
namespace fw {
// Unpacks a Passport autoloader (or its bare images) into root. progress gets 0..100 and a short text; returns an error text or "".
std::string importImage(int fd, const std::string& root, const std::function<bool(int, const char*)>& progress);
}
