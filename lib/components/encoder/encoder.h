#ifndef ENCODER_H
#define ENCODER_H

#include "hal.h"

class Encoder {
 public:
  Encoder(hardwareAbstraction::HalInterface *hal, uint8_t pin_v1,
          uint8_t pin_v2);
  ~Encoder() = default;

  // ISR called upon v1/encA change
  void interruptHandler();
  // Return current encoder position
  int16_t getPosition();
  // Define encoder position
  void setPosition(int16_t position);
  // Update internal variables/state machine
  bool schedule();
  bool overflowed();

 private:
  hardwareAbstraction::HalInterface *_hal;
  uint8_t _pin_v1, _pin_v2;
  uint8_t _pin_v1_previous_state;
  int16_t _position;
  // Single ISR producer and single loop consumer, with byte-sized indices.
  static constexpr uint8_t capacity = 16;
  volatile int8_t _steps[capacity];
  volatile uint8_t _head = 0, _tail = 0;
  volatile bool _overflow = false;
};

#endif
