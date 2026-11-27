#include "commands.h"
#include "contracts.h"

#include <stddef.h>

int main(void) {
  contracts_t contracts = {
      .derivative = derivative,
      .prime_count = prime_count,
  };
  return run_commands(&contracts, NULL, NULL);
}
