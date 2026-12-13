#include "encoder.h"
#include "atomic.h"

Encoder *encoderInstance;
void staticInterruptHandler() { encoderInstance->interruptHandler(); }

Encoder::Encoder(hardwareAbstraction::HalInterface *hal, uint8_t pin_v1,
                 uint8_t pin_v2) {
  _hal = hal;
  _pin_v1 = pin_v1;
  _pin_v2 = pin_v2;

  _pin_v1_previous_state = UNDEFINED;

  _hal->pinMode(_pin_v1, INPUT);
  _hal->pinMode(_pin_v2, INPUT);

  _position = 0;

  encoderInstance = this;

  _hal->attachInterrupt(_pin_v1, staticInterruptHandler, CHANGE);
}

void Encoder::interruptHandler() {
  // Read current V1 & V2 states
  uint8_t pin_v1_current_state = _hal->digitalRead(_pin_v1);
  uint8_t pin_v2_current_state = _hal->digitalRead(_pin_v2);

  if (_pin_v1_previous_state == pin_v1_current_state) {
    // Spurious interrupt, ignore
    return;
  }

  // Update state when V2 is high
  if (pin_v2_current_state == HIGH) {
    const uint8_t next = (_head + 1) % capacity;
    if (next == _tail) {
      _overflow = true;
    } else {
      _steps[_head] = pin_v1_current_state == HIGH ? 1 : -1;
      _head = next;
    }
  }

  _pin_v1_previous_state = pin_v1_current_state;
}

// Calibration changes the origin, never the pending movements.
void Encoder::setPosition(int16_t position) { _position = position; }

int16_t Encoder::getPosition() { return _position; }

bool Encoder::schedule() {
  if (_tail == _head) return false;
  _position += _steps[_tail];
  _tail = (_tail + 1) % capacity;
  return true;
}

bool Encoder::overflowed() {
  bool lost;
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
    lost = _overflow;
    if (lost) {
      _tail = _head;
      _overflow = false;
    }
  }
  return lost;
}
