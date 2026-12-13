#include "knitter.h"

#include <stdio.h>

#include "api.h"
#include "mcp23008.h"
#include "pcf8574.h"
#include "shield.h"

//----------------------------------------------------------------------------
// Knitter class
//----------------------------------------------------------------------------

Knitter::Knitter(hardwareAbstraction::HalInterface *hal) : API(hal) {
  // Platform
  _hal = hal;

  // Knitter hardware
  _encoder = new Encoder(_hal, Shield::Encoder::ENC_A_PIN, Shield::Encoder::ENC_B_PIN);
  _hal->pinMode(Shield::Encoder::ENC_C_PIN, INPUT);

  _hall_left = new HallSensor(_hal, Shield::HallDetectors::EOL_L_PIN);
  _hall_right = new HallSensor(
                  _hal,
                  Shield::HallDetectors::EOL_R_PIN,
                  Shield::HallDetectors::EOL_R_L_PIN,
                  Shield::HallDetectors::EOL_R_DETECT_PIN
                );

  GpioExpander *gpio_expander[2] = {};
  _detectGpioExpanders(_hal, Shield::GpioExpanders::I2C_ADDRESSES, gpio_expander);
  _hasExpanders = gpio_expander[0] && gpio_expander[1];
  _solenoids = new Solenoids(_hal, gpio_expander);

  // Knitter objects
  _machine = new Machine();
  _carriage = new Carriage();
  _beltShift = BeltShift::Unknown;
  _direction = Direction::Unknown;

  // Ayab hardware
  _beeper = new Beeper(_hal, Shield::Piezo::PIEZO_PIN);

  _led_a = new Led(_hal, Shield::Leds::LED_A_PIN, HIGH, LOW);
  _led_b = new Led(_hal, Shield::Leds::LED_B_PIN, HIGH, LOW);

  _keepMachine = false;
  reset();
}

void Knitter::reset() { _state = KnitterState::Reset; }

void Knitter::schedule() {
  API::schedule();
  _beeper->schedule();
  _led_a->schedule();
  _led_b->schedule();

  if (_encoder->overflowed()) {
    reset();
    _error = ErrorCode::EncoderOverrun;
    _apiRxIndicateState();
  }
  // Process every edge in order, including reversals between two polls.
  for (uint8_t i = 0; i < 16 && _encoder->schedule(); ++i) {
    if (_state != KnitterState::Reset && _state != KnitterState::Test)
      _runMachine();
  }

  // Finite State Machine of this knitting machine
  bool isStateChange = _state != _lastState;
  _lastState = _state;
  switch (_state) {
    case KnitterState::Reset:
      // Skip machine reset when initiated from reqInit
      if (_keepMachine) {
        _keepMachine = false;
      } else {
        _machine->reset();
      }
      _currentLine.reset();
      _config = {};
      _autoRead = _autoTest = false;
      _direction = Direction::Unknown;
      _beltShift = BeltShift::Unknown;
      _carriage->reset();
      _carriage->setPosition(_encoder->getPosition());

      _solenoids->reset();

      _led_a->on();
      _led_b->on();

      _state = KnitterState::Init;

      break;

    case KnitterState::Init:
      if (isStateChange) {
        _led_a->blink(LED_SLOW_ON, LED_SLOW_OFF);
        if (!_beeper->busy()) _beeper->beep(BEEPER_INIT);
      }
      if (_machine->isDefined() && _carriage->isDefined()) {
        _state = KnitterState::Ready;
        _config.valid = false;
      }
      break;

    case KnitterState::Ready:
      if (isStateChange) {
        _led_a->blink(LED_FAST_ON, LED_FAST_OFF);
      }
      if (_config.valid) {
        _state = KnitterState::Operate;
        _currentLine.reset();
      }
      break;

    case KnitterState::Test:
      if (_hal->millis() - _lastTest >= 250UL) {
        _lastTest = _hal->millis();
        if (_autoRead) _reportSensors();
        if (_autoTest) {
          _solenoids->set(static_cast<uint16_t>(1U << _testIndex));
          _testIndex = (_testIndex + 1) % 16;
        }
      }
      break;

    case KnitterState::Operate:
      if (isStateChange) {
        _led_a->off();  // turn off, used for API Rx indication
        _led_b->off();  // turn off, used for API Tx indication
      }
      if (_currentLine.finished) {
        if (_currentLine.isLastLine()) {
          _beeper->beep(10);
          reset();
        } else if (!_currentLine.requested ||
                   _hal->millis() - _requestedAt >= 500UL) {
          _currentLine.requested = true;
          _retryLine();
        }
      }
      break;

    default:
      _state = KnitterState::Reset;
      break;
  }
}

void Knitter::_detectGpioExpanders(hardwareAbstraction::HalInterface *hal, const uint8_t i2cAddress[][2], GpioExpander* gpio_expander[2]) {
  int i2c_address_set = -1;
  for (int id = 0; (i2cAddress[id][0] != 0) || (i2cAddress[id][1] != 0); id++) {
    if (hal->i2c->detect(i2cAddress[id][0]) && hal->i2c->detect(i2cAddress[id][1])) {
      i2c_address_set = id;
      break;
    };
  }

  if (i2c_address_set < 0) return;
  for (int i = 0; i < 2; i++) {
    // Detect GPIO expander type
    // MCP23008 IOCON.0 always reads as 0 while PCF8574 will latch the last written value
    if (!hal->i2c->write(i2cAddress[i2c_address_set][i], Mcp23008::IOCON, 0x01))
      return;
    if ((hal->i2c->read(i2cAddress[i2c_address_set][i], Mcp23008::IOCON) & 0x01) == 0x00) {
      Mcp23008 *mcp23008 = new Mcp23008(hal, i2cAddress[i2c_address_set][i]);
      if (!mcp23008->write(Mcp23008::IODIR, 0)) return;
      gpio_expander[i] = mcp23008;
    } else {
      gpio_expander[i] = new Pcf8574(hal, i2cAddress[i2c_address_set][i]);
    }
  }
}

void Knitter::_apiRxTrafficIndication() { _led_a->flash(LED_FLASH_DURATION); }

void Knitter::_apiTxTrafficIndication() { _led_b->flash(LED_FLASH_DURATION); }

void Knitter::_apiRequestReset() { reset(); }

ErrorCode Knitter::_apiRequestInit(MachineType machine) {
  if (!_hasExpanders) return ErrorCode::NoExpanders;
  if (machine > MachineType::Kh270) return ErrorCode::MessageInvalidArguments;
  if (_state == KnitterState::Init || _state == KnitterState::Operate ||
      _state == KnitterState::Ready || _state == KnitterState::Test) {
    _machine->setType(machine);
    _hall_left->config(_machine->getSensorConfig(MachineSide::Left));
    _hall_right->config(_machine->getSensorConfig(MachineSide::Right));
    // Reset the job when reconnecting from an existing session
    // because there is no reqReset API call from ayab-desktop as of today
    // and there is no hardware reset when the serial is open on all platforms
    // e.g. UNO R4
    if (_state != KnitterState::Init) {
      _keepMachine = true;
      reset();
    }
    return ErrorCode::Success;
  }
  return ErrorCode::MachineInvalidState;
}

ErrorCode Knitter::_apiRxSetConfig(uint8_t startNeedle, uint8_t stopNeedle,
                                   bool continuousReporting,
                                   bool beeperEnabled) {
  _config.valid = false;
  if (_state == KnitterState::Ready) {
    if ((stopNeedle < _machine->getNumberofNeedles()) &&
        (startNeedle < stopNeedle)) {
      _config = {.startNeedle = startNeedle,
                 .stopNeedle = stopNeedle,
                 .continuousReporting = continuousReporting};
      _beeper->config(beeperEnabled);
      _config.valid = true;
      return ErrorCode::Success;
    }
    return ErrorCode::MessageInvalidArguments;
  }
  return ErrorCode::MachineInvalidState;
}

ErrorCode Knitter::_apiRxSetLine(uint8_t lineNumber, const uint8_t *pattern,
                                 uint8_t size, bool isLastLine) {
  if (_state != KnitterState::Operate || !_currentLine.requested)
    return ErrorCode::MachineInvalidState;
  if (size != _machine->getNumberofNeedles() / 8)
    return ErrorCode::MessageIncorrectLenght;
  if (!_currentLine.setPattern(lineNumber, pattern, size, isLastLine))
    return ErrorCode::MessageInvalidArguments;
  _beeper->beep(BEEPER_NEXT_LINE);
  return ErrorCode::Success;
}

void Knitter::_retryLine() {
  if (_state == KnitterState::Operate && _currentLine.requested) {
    _requestedAt = _hal->millis();
    _apiRequestLine(_currentLine.getNextLineNumber(), ErrorCode::Success);
  }
}

void Knitter::_apiRxIndicateState() {
  MachineSide hallActive = _hall_left->isActive()    ? MachineSide::Left
                           : _hall_right->isActive() ? MachineSide::Right
                                                     : MachineSide::None;
  CarriageType carriage = _carriage->getType();
  if (carriage == CarriageType::Knit270) {
    // FIXME: APIv6 doesn't know about Knit270
    carriage = CarriageType::Knit;
  }
  _apiIndicateState(_state, _hall_left->getSensorValue(),
                    _hall_right->getSensorValue(), carriage,
                    _carriage->getPosition(), _direction, hallActive,
                    _beltShift);
}

// (Re)set carriage type/position and beltshift when crossing one sensor
void Knitter::_checkHallSensors() {
  // When crossing left/right sensors towards the center, update carriage
  // (via isCrossing), encoder and beltshift states
  bool beltPhase = _hal->digitalRead(Shield::Encoder::ENC_C_PIN) != 0;
  CarriageType lastCarriageType = _carriage->getType();

  if (_hall_left->isDetected(_encoder, _direction, beltPhase)) {
    if (_carriage->isCrossing(_hall_left, Direction::Right)) {
      _encoder->setPosition(_carriage->getPosition());
      if (_carriage->getType() == CarriageType::Knit) {
        _beltShift = _hall_left->getDetectedBeltPhase() ? BeltShift::Shifted
                                                        : BeltShift::Regular;
      } else if (_carriage->getType() == CarriageType::Knit270) {
        _beltShift = BeltShift::Regular;
      } else {  // CarriageType::Lace and CarriageType::Garter
        _beltShift = _hall_left->getDetectedBeltPhase() ? BeltShift::Regular
                                                        : BeltShift::Shifted;
      }
      _apiRxIndicateState();
      if (_carriage->getType() != lastCarriageType ) {
        _beeper->beep(BEEPER_CARRIAGE);
      }
    }
  } else if (_hall_right->isDetected(_encoder, _direction, beltPhase)) {
    if (_carriage->isCrossing(_hall_right, Direction::Left)) {
      _encoder->setPosition(_carriage->getPosition());
      if (_carriage->getType() == CarriageType::Lace) {
        _beltShift = _hall_right->getDetectedBeltPhase() ? BeltShift::Shifted
                                                         : BeltShift::Regular;
      } else if (_carriage->getType() == CarriageType::Knit270) {
        _beltShift = BeltShift::Regular;
      } else {  // CarriageType::Knit and CarriageType::Garter
        _beltShift = _hall_right->getDetectedBeltPhase() ? BeltShift::Regular
                                                         : BeltShift::Shifted;
      }
      _apiRxIndicateState();
      if (_carriage->getType() != lastCarriageType ) {
        _beeper->beep(BEEPER_CARRIAGE);
      }
    }
  }
}

void Knitter::_runMachine() {
  if (_machine->isDefined()) {
    int16_t newPosition = _encoder->getPosition();
    if (newPosition != _carriage->getPosition()) {
      // Infer current direction and update carriage position
      _direction = ((newPosition - _carriage->getPosition()) > 0)
                       ? Direction::Right
                       : Direction::Left;
      _carriage->setPosition(newPosition);

      _checkHallSensors();

      if (_carriage->isDefined()) {
        // Get needle to set given current carriage position/type/direction
        int16_t selectPosition = _carriage->getSelectPosition(_direction);
        // Map needle to set to solenoid
        uint8_t solenoidToSet = _machine->solenoidToSet(selectPosition);
        // Belt shift handling
        if (_beltShift == BeltShift::Shifted) {
          _machine->solenoidShift(solenoidToSet);
        }      
        // For the Lace and K270 carriages, the solenoid to set when moving
        // to the left is offset by 8 and 6 needles (half the number of solenoids)
        // compared to a movement to the right.
        if (((_carriage->getType() == CarriageType::Lace) ||
              (_carriage->getType() == CarriageType::Knit270)) &&
              (_direction == Direction::Left)) {
          _machine->solenoidShift(solenoidToSet);
        }
        _machine->solenoidMap(solenoidToSet);

        // Set solenoid according to current machine state
        if (_state == KnitterState::Operate && !_currentLine.finished) {
          MachineSide machineSide = MachineSide::None;
          // Set solenoid
          if ((selectPosition >= _config.startNeedle) &&
              (selectPosition <= _config.stopNeedle)) {
            _solenoids->set(solenoidToSet,
                            _currentLine.getNeedleValue(selectPosition));
          } else {
            _solenoids->reset(solenoidToSet);
            // Delay _currentLine.finished until safe 
            if (selectPosition < _config.startNeedle) {
              machineSide = MachineSide::Left;    
            } else { // equivalent to > _config.stopNeedle
              machineSide = MachineSide::Right;       
            }
          }
          _currentLine.finished = _carriage->workFinished(machineSide, _direction);
        } else {
          _solenoids->reset(solenoidToSet);
        }
      }
      // Update host SW
      if (_config.continuousReporting) {
        _apiRxIndicateState();
      }
    }
  }
}

void Knitter::_reportSensors() {
  char text[56];
  snprintf(text, sizeof(text), "Hall %d %d, encoder %d %d %d\n",
           _hal->analogRead(Shield::HallDetectors::EOL_L_PIN),
           _hal->analogRead(Shield::HallDetectors::EOL_R_PIN),
           _hal->digitalRead(Shield::Encoder::ENC_A_PIN),
           _hal->digitalRead(Shield::Encoder::ENC_B_PIN),
           _hal->digitalRead(Shield::Encoder::ENC_C_PIN));
  _testResult(text);
}

ErrorCode Knitter::_testCommand(const uint8_t *data, size_t size) {
  const auto cmd = static_cast<AYAB_API>(data[0]);
  if (cmd == AYAB_API::requestTest) {
    if (!_hasExpanders) return ErrorCode::NoExpanders;
    if (size != 1 ||
        (_state != KnitterState::Init && _state != KnitterState::Ready))
      return ErrorCode::MachineInvalidState;
    _state = KnitterState::Test;
    _lastTest = _hal->millis();
    _testIndex = 0;
    _beeper->config(true);
    return ErrorCode::Success;
  }
  if (_state != KnitterState::Test) return ErrorCode::MachineInvalidState;
  switch (cmd) {
    case AYAB_API::help:
      _testResult(
          "Read sensors, beep, set solenoids, auto read/test, stop or quit.\n");
      break;
    case AYAB_API::send:
      _testResult("AYAB hardware test\n");
      break;
    case AYAB_API::readHall:
    case AYAB_API::readEncoder:
      _reportSensors();
      break;
    case AYAB_API::beep:
      _beeper->beep(1);
      break;
    case AYAB_API::setSingle:
      if (size != 3 || data[1] >= 16 || data[2] > 1)
        return ErrorCode::MessageInvalidArguments;
      _solenoids->set(data[1], data[2]);
      break;
    case AYAB_API::setAll:
      if (size != 3) return ErrorCode::MessageIncorrectLenght;
      _solenoids->set((uint16_t(data[1]) << 8) | data[2]);
      break;
    case AYAB_API::autoRead:
      _autoRead = true;
      break;
    case AYAB_API::autoTest:
      _autoTest = true;
      break;
    case AYAB_API::stop:
    case AYAB_API::quit:
      _autoTest = _autoRead = false;
      _solenoids->reset();
      if (cmd == AYAB_API::quit) reset();
      break;
    default:
      return ErrorCode::MessageUnknown;
  }
  return ErrorCode::Success;
}
