#ifndef HK_CORE_IDS_H
#define HK_CORE_IDS_H

#include "../../include/HookKit/HookKitBase.h"

// Never repeats within the process and is never {0, 0}. Not a secret, and with no
// promise about other processes.
hk_id_t hk_id_generate(void);

#endif // HK_CORE_IDS_H
