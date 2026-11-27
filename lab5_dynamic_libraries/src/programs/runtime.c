#include <dlfcn.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "commands.h"
#include "contracts.h"

typedef struct {
    void* handle;
    int32_t num;
} library_t;

static const char* library_paths[] = {
    "./lib/libimplementation1.so",
    "./lib/libimplementation2.so",
};

static int32_t load_symbol(void* handle, const char* name, void* destination) {
    dlerror();
    void* symbol = dlsym(handle, name);
    const char* error = dlerror();
    if (error != NULL) {
        fprintf(stderr, "dlsym %s: %s\n", name, error);
        return -1;
    }
    if (symbol == NULL) {
        fprintf(stderr, "dlsym %s: null function address\n", name);
        return -1;
    }
    memcpy(destination, &symbol, sizeof(symbol));
    return 0;
}

static int32_t close_library(library_t* library) {
    if (library->handle == NULL) {
        return 0;
    }
    if (dlclose(library->handle) != 0) {
        fprintf(stderr, "dlclose: %s\n", dlerror());
        return -1;
    }
    library->handle = NULL;
    return 0;
}

static int32_t open_library(int32_t num, library_t* library, contracts_t* contracts) {
    const char* path = library_paths[num - 1];
    void* handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        fprintf(stderr, "dlopen %s: %s\n", path, dlerror());
        return -1;
    }

    library_t candidate = {.handle = handle, .num = num};
    contracts_t functions = {0};
    if (load_symbol(handle, "derivative", &functions.derivative) != 0 ||
        load_symbol(handle, "prime_count", &functions.prime_count) != 0)
    {
        close_library(&candidate);
        return -1;
    }
    *library = candidate;
    *contracts = functions;
    return 0;
}

static int32_t switch_library(void* context, contracts_t* contracts) {
    library_t* current = context;
    int32_t next_num = 3 - current->num;
    library_t next = {0};
    contracts_t next_contracts = {0};
    if (open_library(next_num, &next, &next_contracts) != 0) {
        return -1;
    }
    if (close_library(current) != 0) {
        close_library(&next);
        return -1;
    }
    *current = next;
    *contracts = next_contracts;
    if (printf("Library: %" PRId32 "\n", current->num) < 0) {
        perror("write library num");
        return -1;
    }
    return 0;
}

int main(void) {
    library_t library = {0};
    contracts_t contracts = {0};
    if (open_library(1, &library, &contracts) != 0) {
        return 1;
    }

    int32_t status = run_commands(&contracts, switch_library, &library);
    if (close_library(&library) != 0) {
        status = 1;
    }
    return status;
}
