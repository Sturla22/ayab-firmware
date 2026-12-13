#include "mcp23008.h"

void Mcp23008::update(uint8_t value) {
  write(OLAT, value);
}

bool Mcp23008::write(uint8_t reg, uint8_t value) {
  if (reg == OLAT && !_cache_invalid && value == _output_latch_cache)
    return true;
  const bool ok = _hal->i2c->write(_i2cAddress, reg, value);
  if (reg == OLAT) {
    _cache_invalid = !ok;
    if (ok) _output_latch_cache = value;
  }
  return ok;
}
