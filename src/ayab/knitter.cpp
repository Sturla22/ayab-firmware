/*!
 * \file knitter.cpp
 * \brief Class containing methods for the finite state machine
 *    that co-ordinates the AYAB firmware.
 *
 * This file is part of AYAB.
 *
 *    AYAB is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    AYAB is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU General Public License for more details.
 *
 *    You should have received a copy of the GNU General Public License
 *    along with AYAB.  If not, see <http://www.gnu.org/licenses/>.
 *
 *    Original Work Copyright 2013-2015 Christian Obersteiner, Andreas Müller
 *    Modified Work Copyright 2020-3 Sturla Lange, Tom Price
 *    http://ayab-knitting.com
 */

#include "board.h"
#include <Arduino.h>

#include "beeper.h"
#ifdef __AVR__
#include <util/atomic.h>
#endif
#include "com.h"
#include "encoders.h"
#include "fsm.h"
#include "knitter.h"
#include "tester.h"

#ifdef CLANG_TIDY
// clang-tidy doesn't find these macros for some reason,
// no problem when building or testing though.
constexpr uint8_t UINT8_MAX = 0xFFU;
constexpr uint16_t UINT16_MAX = 0xFFFFU;
#endif

/*!
 * \brief Initialize Knitter object.
 *
 * Initialize the solenoids as well as pins and interrupts.
 */
void Knitter::init() {
  pinMode(ENC_PIN_A, INPUT);
  pinMode(ENC_PIN_B, INPUT);
  pinMode(ENC_PIN_C, INPUT);
  pinMode(LED_PIN_A, OUTPUT);
  pinMode(LED_PIN_B, OUTPUT);
  digitalWrite(LED_PIN_A, 1);
  digitalWrite(LED_PIN_B, 1);
#if DBG_NOMACHINE
  pinMode(DBG_BTN_PIN, INPUT);
#endif

  GlobalSolenoids::init();

  // explicitly initialize members

  // job parameters
  m_machineType = Machine_t::NoMachine;
  m_startNeedle = 0U;
  m_stopNeedle = 0U;
  m_lineBuffer = nullptr;
  m_continuousReportingEnabled = false;

  m_lineRequested = false;
  m_currentLineNumber = 0U;
  m_lastLineFlag = false;
  m_sOldPosition = 0U;
  m_firstRun = true;
  m_workedOnLine = false;
  m_lineDirection = Direction_t::NoDirection;
  m_lastHall = Direction_t::NoDirection;
  m_encoderChanged = false;
  m_direction = Direction_t::NoDirection;
  m_beltShift = BeltShift_t::Unknown;
  m_position = 0U;
  m_carriage = Carriage_t::NoCarriage;
  m_hallActive = Direction_t::NoDirection;
  m_pixelToSet = 0;
#ifdef DBG_NOMACHINE
  m_prevState = false;
#endif
}

/*!
 * \brief Initialize interrupt service routine for Knitter object.
 */
void Knitter::setUpInterrupt() {
  // (re-)attach ENC_PIN_A(=2), interrupt #0
  detachInterrupt(digitalPinToInterrupt(ENC_PIN_A));
#ifndef AYAB_TESTS
  // Attaching ENC_PIN_A, Interrupt #0
  // This interrupt cannot be enabled until
  // the machine type has been validated.
  attachInterrupt(digitalPinToInterrupt(ENC_PIN_A), GlobalKnitter::isr, CHANGE);
#endif // AYAB_TESTS
}

/*!
 * \brief Interrupt service routine.
 *
 * Update machine state data.
 * Must execute as fast as possible.
 * Machine type assumed valid.
 */
void Knitter::isr() {
  // update machine state data
  GlobalEncoders::encA_interrupt();
  m_pending.position = GlobalEncoders::getPosition();
  m_pending.direction = GlobalEncoders::getDirection();
  m_pending.hall = GlobalEncoders::getHallActive();
  m_pending.belt = GlobalEncoders::getBeltShift();
  m_pending.carriage = GlobalEncoders::getCarriage();
  m_encoderChanged = true;
}

void Knitter::captureEncoder() {
  if (!m_encoderChanged) {
    return;
  }
#ifdef __AVR__
  ATOMIC_BLOCK(ATOMIC_RESTORESTATE)
#endif
  {
    m_encoderChanged = false;
    m_position = m_pending.position;
    m_direction = m_pending.direction;
    m_hallActive = m_pending.hall;
    m_beltShift = m_pending.belt;
    m_carriage = m_pending.carriage;
  }
}

/*!
 * \brief Initialize machine type.
 * \param machineType Machine type.
 * \return Error code (0 = success, other values = error).
 */
Err_t Knitter::initMachine(Machine_t machineType) {
  if (GlobalFsm::getState() != OpState::wait_for_machine) {
    return ErrorCode::wrong_machine_state;
  }
  if (static_cast<uint8_t>(machineType) >= NUM_MACHINES) {
    return ErrorCode::no_machine_type;
  }
  m_machineType = machineType;

  GlobalEncoders::init(machineType);
  GlobalFsm::setState(OpState::init);

  // Now that we have enough start state, we can set up interrupts
  setUpInterrupt();

  return ErrorCode::success;
}

/*!
 * \brief Enter `OpState::knit` machine state.
 * \param startNeedle Position of first needle in the pattern.
 * \param stopNeedle Position of last needle in the pattern.
 * \param patternStart Pointer to buffer containing pattern data.
 * \param continuousReportingEnabled Flag variable indicating whether the device continuously reports its status to the host.
 * \return Error code (0 = success, other values = error).
 */
Err_t Knitter::startKnitting(uint8_t startNeedle,
                             uint8_t stopNeedle, uint8_t *pattern_start,
                             bool continuousReportingEnabled) {
  if (GlobalFsm::getState() != OpState::ready) {
    return ErrorCode::wrong_machine_state;
  }
  if (pattern_start == nullptr) {
    return ErrorCode::null_pointer_argument;
  }
  if ((startNeedle >= stopNeedle) || (stopNeedle >= NUM_NEEDLES[static_cast<uint8_t>(m_machineType)])) {
    return ErrorCode::needle_value_invalid;
  }

  // record argument values
  m_startNeedle = startNeedle;
  m_stopNeedle = stopNeedle;
  m_lineBuffer = pattern_start;
  m_continuousReportingEnabled = continuousReportingEnabled;

  m_firstRun = true;
  m_workedOnLine = false;
  m_lineDirection = m_direction;
  m_lastHall = Direction_t::NoDirection;
  m_sOldPosition = 0U;
  // reset variables to start conditions
  m_currentLineNumber = UINT8_MAX; // because counter will
                                   // be incremented before request
  m_lineRequested = false;
  m_lastLineFlag = false;

  // proceed to next state
  GlobalFsm::setState(OpState::knit);
  GlobalBeeper::ready();

  // success
  return ErrorCode::success;
}

/*!
 * \brief Record current encoder position.
 *
 * Used in hardware test procedure.
 */
void Knitter::encodePosition() {
  captureEncoder();
  if (m_sOldPosition != m_position) {
    // only act if there is an actual change of position
    // store current encoder position for next call of this function
    m_sOldPosition = m_position;
    calculatePixelAndSolenoid();
    indState(ErrorCode::unspecified_failure);
  }
}

/*!
 * \brief Assess whether the Finite State Machine is ready to move from state `OpState::init` to `OpState::ready`.
 * \return `true` if ready to move from state `OpState::init` to `OpState::ready`, false otherwise.
 */
bool Knitter::isReady() {
  captureEncoder();
#ifdef DBG_NOMACHINE
  // TODO(who?): check if debounce is needed
  bool state = digitalRead(DBG_BTN_PIN);

  if (m_prevState && !state) {
#else
  // In order to support the garter carriage, we need to wait and see if there
  // will be a second magnet passing the sensor.
  // Keep track of the last seen hall sensor because we may be making a decision
  // after it passes.
  if (m_hallActive != Direction_t::NoDirection) {
    m_lastHall = m_hallActive;
  }

  bool passedLeft = (Direction_t::Right == m_direction) && (Direction_t::Left == m_lastHall) &&
        (m_position > (END_LEFT_PLUS_OFFSET[static_cast<uint8_t>(m_machineType)] + GARTER_SLOP));
  bool passedRight = (Direction_t::Left == m_direction) && (Direction_t::Right == m_lastHall) &&
        (m_position < (END_RIGHT_MINUS_OFFSET[static_cast<uint8_t>(m_machineType)] - GARTER_SLOP));
  // Machine is initialized when the left Hall sensor is passed in Right
  // direction, or the right Hall sensor is passed in Left direction. Or, as
  // soon as we have detected a Garter carriage, because in that case we may
  // need to start setting solenoids before the carriage center has crossed the
  // turn mark.
  if (passedLeft || passedRight || m_carriage == Carriage_t::Garter) {

#endif // DBG_NOMACHINE
    GlobalSolenoids::setSolenoids(SOLENOIDS_BITMASK);
    indState(ErrorCode::success);
    return true; // move to `OpState::ready`
  }

#ifdef DBG_NOMACHINE
  m_prevState = state;
#endif
  return false; // stay in `OpState::init`
}

/*!
 * \brief Function that is repeatedly called during state `OpState::knit`
 */
void Knitter::knit() {
  captureEncoder();
  if (m_firstRun) {
    m_firstRun = false;
    GlobalBeeper::finishedLine();
    ++m_currentLineNumber;
    reqLine(m_currentLineNumber);
  } else if (m_lineRequested && millis() - m_requestedAt >= 500UL) {
    retryLine();
  }

#ifdef DBG_NOMACHINE
  // TODO(who?): check if debounce is needed
  bool state = digitalRead(DBG_BTN_PIN);

  if (m_prevState && !state && !m_lineRequested) {
      ++m_currentLineNumber;
      reqLine(m_currentLineNumber);
  }
  m_prevState = state;
#else
  // only act if there is an actual change of position
  if (m_sOldPosition == m_position) {
    return;
  }

  // store current carriage position for next call of this function
  m_sOldPosition = m_position;

  if (m_continuousReportingEnabled) {
    // send current position to GUI
    indState(ErrorCode::success);
  }

  if (!calculatePixelAndSolenoid()) {
    // This will only happen if there's an error
    GlobalBeeper::error();
    return;
  }

  // Outside the physical bed there is no pattern bit. Leave the
  // corresponding solenoid in the same state as an unselected needle.
  bool pixelValue = true;
  if (m_pixelToSet >= 0 &&
      m_pixelToSet < NUM_NEEDLES[static_cast<uint8_t>(m_machineType)]) {
    pixelValue = bitRead(m_lineBuffer[m_pixelToSet >> 3], m_pixelToSet & 7);
  }
  GlobalSolenoids::setSolenoid(m_solenoidToSet, pixelValue);

  // A reversal changes the selector offset by up to 26 needles. Only
  // movement in the expected traverse may arm or finish that line.
  if (m_direction != m_lineDirection) {
    return;
  }
  if (m_pixelToSet >= m_startNeedle && m_pixelToSet <= m_stopNeedle) {
    m_workedOnLine = true;
  }

  const auto machine = static_cast<uint8_t>(m_machineType);
  const bool right = m_lineDirection == Direction_t::Right;
  const bool cleared =
      right ? m_pixelToSet > m_stopNeedle + END_OF_LINE_OFFSET_R[machine]
            : m_pixelToSet < m_startNeedle - END_OF_LINE_OFFSET_L[machine];
  if (m_workedOnLine && cleared) {
    m_workedOnLine = false;
    m_lineDirection = right ? Direction_t::Left : Direction_t::Right;

    if (!m_lineRequested && !m_lastLineFlag) {
      // request new line from host
      ++m_currentLineNumber;
      reqLine(m_currentLineNumber);
    } else if (m_lastLineFlag) {
      stopKnitting();
    }
  }
#endif // DBG_NOMACHINE
}

/*!
 * \brief Send `indState` message.
 * \param error Error state (0 = success, other values = error).
 */
void Knitter::indState(Err_t error) {
  GlobalCom::send_indState(m_carriage, m_position, error);
}

/*!
 * \brief Get knitting machine type.
 * \return Machine type.
 */
Machine_t Knitter::getMachineType() {
  return m_machineType;
}

/*!
 * \brief Get start offset.
 * \return Start offset, or 0 if unobtainable.
 */
uint8_t Knitter::getStartOffset(const Direction_t direction) {
  if ((direction == Direction_t::NoDirection) ||
      (m_carriage == Carriage_t::NoCarriage) ||
      (m_machineType == Machine_t::NoMachine)) {
    return 0U;
  }
  return START_OFFSET[static_cast<uint8_t>(m_machineType)][static_cast<uint8_t>(direction)][static_cast<uint8_t>(m_carriage)];
}

/*!
 * \brief Set line number of next row to be knitted.
 * \param lineNumber Line number (0-indexed and modulo 256).
 * \return `true` if successful, `false` otherwise.
 */
bool Knitter::setNextLine(uint8_t lineNumber) {
  if (m_lineRequested) {
    // Is there even a need for a new line?
    if (lineNumber == m_currentLineNumber) {
      m_lineRequested = false;
      GlobalBeeper::finishedLine();
      return true;
    } else {
      // line numbers didn't match -> request again
      reqLine(m_currentLineNumber);
    }
  }
  return false;
}

/*!
 * \brief Get value of last line flag.
 * \param `true` if current line is the last line in the pattern, `false` otherwise.
 */
void Knitter::setLastLine() {
  m_lastLineFlag = true;
}

/*!
 * \brief Set machine type.
 * \param Machine type.
 */
void Knitter::setMachineType(Machine_t machineType) {
  m_machineType = machineType;
}

// private methods

/*!
 * \brief Send `reqLine` message.
 * \param lineNumber Line number requested.
 */
void Knitter::reqLine(uint8_t lineNumber) {
  GlobalCom::send_reqLine(lineNumber, ErrorCode::success);
  m_requestedAt = millis();
  m_lineRequested = true;
}

void Knitter::retryLine() {
  if (m_lineRequested) {
    reqLine(m_currentLineNumber);
  }
}

/*!
 * \brief Calculate the solenoid and pixel to be set.
 * \return `true` if successful, `false` otherwise.
 */
bool Knitter::calculatePixelAndSolenoid() {
  uint8_t startOffset = 0;

  bool beltShift = BeltShift_t::Shifted == m_beltShift;

  // 270 Doesn't care about belt shift
  if (Machine_t::Kh270 == m_machineType) {
    beltShift = false;
  }

  // 270 needs additional start offsets because of it's wierdness
  uint8_t bulkyOffset = 0;

  switch (m_direction) {
  // calculate the solenoid and pixel to be set
  // implemented according to machine manual
  // magic numbers from machine manual
  case Direction_t::Right:
    startOffset = getStartOffset(Direction_t::Left);

    // The Lace carriage is special
    // See page 7 of the 930 service manual https://mkmanuals.com/downloadable/download/sample/sample_id/27/
    if (Carriage_t::Lace == m_carriage) {
      beltShift = !beltShift;
    }

    // Page 6 of the 270 service manual: https://mostlyknittingmachines.weebly.com/uploads/8/4/6/7/846749/brother_kh270_service_manual.pdf
    // Pixel 0 needs to be written into solenoid 4 (indexed from 0) L -> R
    if (Machine_t::Kh270 == m_machineType) {
      bulkyOffset = 4;
    }

    break;
  case Direction_t::Left:
    startOffset = getStartOffset(Direction_t::Right);

    // Page 6 of the 270 service manual: https://mostlyknittingmachines.weebly.com/uploads/8/4/6/7/846749/brother_kh270_service_manual.pdf
    // Pixel 0 needs to be written into solenoid 10 (indexed from 0) R -> L
    if (Machine_t::Kh270 == m_machineType) {
      bulkyOffset = 10;
    }

    break;
  default:
    return false;
  }

  // Only the solenoid index is cyclic. Keep the pixel signed for the
  // pattern lookup and end-of-line checks at both edges of the bed.
  m_pixelToSet = static_cast<int16_t>(m_position) - startOffset;
  const auto machine = static_cast<uint8_t>(m_machineType);
  const int count = SOLENOIDS_NUM[machine];
  const int shift = beltShift ? HALF_SOLENOIDS_NUM[machine] : bulkyOffset;
  int index = (m_pixelToSet + shift) % count;
  m_solenoidToSet = index < 0 ? index + count : index;

  // The 270 has 12 solenoids but they get shifted over 3 bits
  if (m_machineType == Machine_t::Kh270) {
    m_solenoidToSet = m_solenoidToSet + 3;
  }
  return true;
}

/*!
 * \brief Finish knitting procedure.
 */
void Knitter::stopKnitting() const {
  GlobalBeeper::endWork();
  GlobalFsm::setState(OpState::init);

  GlobalSolenoids::setSolenoids(SOLENOIDS_BITMASK);
  // detaching ENC_PIN_A, Interrupt #0
  /* detachInterrupt(digitalPinToInterrupt(ENC_PIN_A)); */
}
