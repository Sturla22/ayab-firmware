#include "pcf8574.h"

void Pcf8574::update(uint8_t value) {
  if (!_cache_invalid && value == _output_latch_cache) return;
  _cache_invalid = !_hal->i2c->write(_i2cAddress, value);
  if (!_cache_invalid) _output_latch_cache = value;
}
