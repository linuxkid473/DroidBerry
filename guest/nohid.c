// keyboard-imf, the service that puts up the on-screen keyboard of touch-only phones, also listens to USB keyboards and gives up
// when there is no USB input server. Preloaded into it: a server that answers and has no keyboard.
#include "bb.h"
API int hidd_connect(const void* parm, void** connection) { static int none; *connection = &none; return 0; }
API int hidd_disconnect(void* c) { return 0; }
API int hidd_get_collections(void* c, void* at, void** list, u16* n) { *n = 0; return 0; }
API int hidd_collection_usage(void* collection, u16* page, u16* usage) { return 0; }
