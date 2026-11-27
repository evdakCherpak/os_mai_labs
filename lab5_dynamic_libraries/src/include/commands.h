#ifndef COMMANDS_H
#define COMMANDS_H

#include "contracts.h"

typedef int32_t (*switch_fn)(void*, contracts_t*);

int32_t run_commands(contracts_t* contracts, switch_fn switch_library, void* context);

#endif
