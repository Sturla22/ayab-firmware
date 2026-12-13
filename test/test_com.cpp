/*!`
 * \file test_serial_encoding.cpp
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
 *    Original Work Copyright 2013 Christian Obersteiner, Andreas Müller
 *    Modified Work Copyright 2020 Sturla Lange, Tom Price
 *    http://ayab-knitting.com
 */

#include <gtest/gtest.h>

#include <beeper.h>
#include <com.h>
#include <encoders.h>

#include <fsm_mock.h>
#include <knitter_mock.h>

using ::testing::_;
using ::testing::AtLeast;
using ::testing::Mock;
using ::testing::Return;

extern Com *com;
extern Beeper *beeper;

extern FsmMock *fsm;
extern KnitterMock *knitter;

class ComTest : public ::testing::Test {
protected:
  void SetUp() override {
    arduinoMock = arduinoMockInstance();
    serialMock = serialMockInstance();

    // pointer to global instance
    fsmMock = fsm;
    knitterMock = knitter;

    // The global instance does not get destroyed at the end of each test.
    // Ordinarily the mock instance would be local and such behaviour would
    // cause a memory leak. We must notify the test that this is not the case.
    Mock::AllowLeak(fsmMock);
    Mock::AllowLeak(knitterMock);

    beeper->init(true);
    expect_init();
    com->init();
  }

  void TearDown() override {
    releaseArduinoMock();
    ASSERT_TRUE(Mock::VerifyAndClear(serialMock));
    releaseSerialMock();
  }

  ArduinoMock *arduinoMock;
  FsmMock *fsmMock;
  KnitterMock *knitterMock;
  SerialMock *serialMock;

  void expect_init() {
    EXPECT_CALL(*serialMock, begin);
  }

  void expect_write(bool once) {
    const auto count = once ? ::testing::Exactly(1) : AtLeast(1);
    EXPECT_CALL(*serialMock, write(_, _)).Times(count);
    EXPECT_CALL(*serialMock, write(SLIP::END)).Times(count);
  }

  void expected_write_onPacketReceived(uint8_t *buffer, size_t size,
                                       bool once) {
    expect_write(once);
    com->onPacketReceived(buffer, size);
  }

  void reqInit(Machine_t machine) {
    const uint8_t checksum = machine == Machine_t::Kh910 ? 0xff : 0x43;
    uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqInit),
                        static_cast<uint8_t>(machine), checksum};
    EXPECT_CALL(*knitterMock, initMachine(machine))
        .WillOnce(Return(ErrorCode::success));
    expected_write_onPacketReceived(buffer, sizeof(buffer), true);
  }
};

/*
TEST_F(ComTest, test_API) {
  ASSERT_EQ(API_VERSION, 6);
}
*/

TEST_F(ComTest, test_reqInit_too_short_error) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqInit), static_cast<uint8_t>(Machine_t::Kh910)};
  //EXPECT_CALL(*serialMock, write(static_cast<uint8_t>(AYAB_API::cnfInit)));
  //EXPECT_CALL(*serialMock, write(EXPECTED_LONGER_MESSAGE));
  //EXPECT_CALL(*serialMock, write(SLIP::END));
  EXPECT_CALL(*fsmMock, setState(OpState::init)).Times(0);
  com->onPacketReceived(buffer, sizeof(buffer));

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(fsmMock));
}

TEST_F(ComTest, test_reqInit_checksum_error) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqInit), static_cast<uint8_t>(Machine_t::Kh910), 0};
  //EXPECT_CALL(*serialMock, write(static_cast<uint8_t>(AYAB_API::cnfInit)));
  //EXPECT_CALL(*serialMock, write(CHECKSUM_ERROR));
  //EXPECT_CALL(*serialMock, write(SLIP::END));
  EXPECT_CALL(*fsmMock, setState(OpState::init)).Times(0);
  com->onPacketReceived(buffer, sizeof(buffer));

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(fsmMock));
}

TEST_F(ComTest, test_reqtest) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqTest)};
  EXPECT_CALL(*fsmMock, setState(OpState::test));
  EXPECT_CALL(*knitterMock, getMachineType())
      .WillOnce(Return(Machine_t::Kh930));
  EXPECT_CALL(*knitterMock, setMachineType(Machine_t::Kh930));
  EXPECT_CALL(*arduinoMock, millis);
  expected_write_onPacketReceived(buffer, sizeof(buffer), false);

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(fsmMock));
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, test_reqstart_fail1) {
  // checksum wrong
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqStart), 0, 10, 1, 0x73};
  EXPECT_CALL(*knitterMock, startKnitting).Times(0);
  expected_write_onPacketReceived(buffer, sizeof(buffer), true);

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, test_reqstart_fail2) {
  // not enough bytes
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqStart), 0, 1, 0x74};
  EXPECT_CALL(*knitterMock, startKnitting).Times(0);
  expected_write_onPacketReceived(buffer, sizeof(buffer) - 1, true);

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, test_reqstart_success_KH910) {
  reqInit(Machine_t::Kh910);
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqStart), 0, 10, 1, 0x36};
  EXPECT_CALL(*knitterMock, startKnitting);
  expected_write_onPacketReceived(buffer, sizeof(buffer), false);

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, test_reqstart_success_KH270) {
  reqInit(Machine_t::Kh270);
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqStart), 0, 10, 1, 0x36};
  EXPECT_CALL(*knitterMock, startKnitting);
  expected_write_onPacketReceived(buffer, sizeof(buffer), false);

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, test_reqinfo) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqInfo)};
  expected_write_onPacketReceived(buffer, sizeof(buffer), true);
}

TEST_F(ComTest, test_helpCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::helpCmd)};
  expected_write_onPacketReceived(buffer, sizeof(buffer), false);
}

TEST_F(ComTest, test_sendCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::sendCmd)};
  expected_write_onPacketReceived(buffer, sizeof(buffer), false);
}

TEST_F(ComTest, test_beepCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::beepCmd)};
  expected_write_onPacketReceived(buffer, sizeof(buffer), true);
  EXPECT_CALL(*arduinoMock, millis).WillOnce(Return(0U));
  beeper->schedule();
  EXPECT_CALL(*arduinoMock, analogWrite(PIEZO_PIN, BEEP_ON_DUTY));
  EXPECT_CALL(*arduinoMock, millis).WillOnce(Return(1U));
  beeper->schedule();
}

TEST_F(ComTest, test_setSingleCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::setSingleCmd), 0, 0};
  expected_write_onPacketReceived(buffer, sizeof(buffer), true);
}

TEST_F(ComTest, test_setAllCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::setAllCmd), 0, 0};
  expected_write_onPacketReceived(buffer, sizeof(buffer), true);
}

TEST_F(ComTest, test_readEOLsensorsCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::readEOLsensorsCmd)};
  EXPECT_CALL(*arduinoMock, analogRead(EOL_PIN_L));
  EXPECT_CALL(*arduinoMock, analogRead(EOL_PIN_R));
  expected_write_onPacketReceived(buffer, sizeof(buffer), false);
}

TEST_F(ComTest, test_readEncodersCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::readEncodersCmd)};
  EXPECT_CALL(*arduinoMock, digitalRead(ENC_PIN_A));
  EXPECT_CALL(*arduinoMock, digitalRead(ENC_PIN_B));
  EXPECT_CALL(*arduinoMock, digitalRead(ENC_PIN_C));
  expected_write_onPacketReceived(buffer, sizeof(buffer), false);
}

TEST_F(ComTest, test_autoReadCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::autoReadCmd)};
  expected_write_onPacketReceived(buffer, sizeof(buffer), true);
}

TEST_F(ComTest, test_autoTestCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::autoTestCmd)};
  expected_write_onPacketReceived(buffer, sizeof(buffer), true);
}

TEST_F(ComTest, test_stopCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::stopCmd)};
  com->onPacketReceived(buffer, sizeof(buffer));
}

TEST_F(ComTest, test_quitCmd) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::quitCmd)};
  EXPECT_CALL(*fsmMock, setState(OpState::wait_for_machine));
  com->onPacketReceived(buffer, sizeof(buffer));

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(fsmMock));
}

TEST_F(ComTest, test_unrecognized) {
  uint8_t buffer[] = {0xFF};
  com->onPacketReceived(buffer, sizeof(buffer));
}

TEST_F(ComTest, test_empty_message_is_ignored) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::reqInfo)};
  EXPECT_CALL(*serialMock, write(_, _)).Times(0);

  com->onPacketReceived(buffer, 0);
}

TEST_F(ComTest, test_cnfline_kh910) {
  // dummy pattern
  uint8_t pattern[] = {1};

  // message for machine with 200 needles
  uint8_t buffer[30] = {static_cast<uint8_t>(AYAB_API::cnfLine) /* 0x42 */,
                        0,
                        0,
                        1,
                        0xDE,
                        0xAD,
                        0xBE,
                        0xEF,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0x00,
                        0xA7}; // CRC8

  // start KH910 job
  knitterMock->initMachine(Machine_t::Kh910);
  knitterMock->startKnitting(0, 199, pattern, false);

  // first call increments line number to zero, not accepted
  EXPECT_CALL(*knitterMock, setNextLine).WillOnce(Return(false));
  EXPECT_CALL(*knitterMock, setLastLine).Times(0);
  com->onPacketReceived(buffer, sizeof(buffer));

  // second call Line accepted, last line
  EXPECT_CALL(*knitterMock, setNextLine).WillOnce(Return(true));
  EXPECT_CALL(*knitterMock, setLastLine).Times(1);
  com->onPacketReceived(buffer, sizeof(buffer));

  // not last line
  buffer[3] = 0x00;
  buffer[29] = 0xC0;
  EXPECT_CALL(*knitterMock, setNextLine).WillOnce(Return(true));
  EXPECT_CALL(*knitterMock, setLastLine).Times(0);
  com->onPacketReceived(buffer, sizeof(buffer));

  // checksum wrong
  EXPECT_CALL(*knitterMock, setNextLine).Times(0);
  buffer[29]--;
  com->onPacketReceived(buffer, sizeof(buffer));

  // not enough bytes in buffer
  EXPECT_CALL(*knitterMock, setNextLine).Times(0);
  com->onPacketReceived(buffer, sizeof(buffer) - 1);

  // test expectations without destroying instance
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, test_cnfline_kh270) {
  EXPECT_CALL(*knitterMock, getMachineType())
      .WillRepeatedly(Return(Machine_t::Kh270));
  EXPECT_CALL(*knitterMock, setNextLine(0)).WillOnce(Return(true));
  EXPECT_CALL(*knitterMock, setLastLine());
  uint8_t row[19] = {static_cast<uint8_t>(AYAB_API::cnfLine), 0, 0, 1};
  row[17] = 0x80;
  row[18] = 0x09;
  com->onPacketReceived(row, sizeof(row));
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, rejected_rows_preserve_active_pattern) {
  uint8_t *active = nullptr;
  EXPECT_CALL(*knitterMock, startKnitting(_, _, _, _))
      .WillOnce(::testing::DoAll(::testing::SaveArg<2>(&active),
                                 Return(ErrorCode::success)));
  uint8_t start[] = {1, 0, 10, 1, 0x36};
  com->onPacketReceived(start, sizeof(start));
  ASSERT_NE(active, nullptr);
  EXPECT_CALL(*knitterMock, getMachineType())
      .WillRepeatedly(Return(Machine_t::Kh910));
  EXPECT_CALL(*knitterMock, retryLine()).Times(2);
  EXPECT_CALL(*knitterMock, setNextLine(0))
      .WillOnce(Return(false))
      .WillOnce(Return(true));
  uint8_t row[30] = {0x42, 0, 0, 0, 0xff};
  com->onPacketReceived(row, sizeof(row));
  com->onPacketReceived(row, sizeof(row) - 1);
  EXPECT_EQ(active[0], 0xff);
  row[29] = 0xff;
  com->onPacketReceived(row, sizeof(row));
  EXPECT_EQ(active[0], 0xff);
  com->onPacketReceived(row, sizeof(row));
  EXPECT_EQ(active[0], 0);
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, compact_rows_check_negotiation_bounds_crc_and_sequence) {
  uint8_t *active = nullptr;
  EXPECT_CALL(*knitterMock, getMachineType())
      .WillRepeatedly(Return(Machine_t::Kh270));
  EXPECT_CALL(*knitterMock, startKnitting(_, _, _, _))
      .Times(2)
      .WillRepeatedly(::testing::DoAll(::testing::SaveArg<2>(&active),
                                       Return(ErrorCode::success)));
  uint8_t start[] = {1, 0, 10, 0x80, 0xe4};
  expected_write_onPacketReceived(start, sizeof(start), true);
  ASSERT_NE(active, nullptr);
  uint8_t edge[] = {0x43, 0, 3, 26, 0xc0, 0x82};
  EXPECT_CALL(*knitterMock, setNextLine(0)).WillOnce(Return(true));
  com->onPacketReceived(edge, sizeof(edge));
  EXPECT_EQ(active[13], 0x3f);
  EXPECT_EQ(active[12], 0xff);

  uint8_t outside[] = {0x43, 0, 3, 28, 0xc0, 0x28};
  uint8_t overflow[] = {0x43, 0, 3, 26, 0xc0, 0xff, 0x05};
  uint8_t blank[] = {0x43, 1, 0, 1, 0x9d};
  EXPECT_CALL(*knitterMock, retryLine()).Times(4);
  EXPECT_CALL(*knitterMock, setNextLine(1))
      .WillOnce(Return(false))
      .WillOnce(Return(true));
  EXPECT_CALL(*knitterMock, setLastLine()).Times(1);
  com->onPacketReceived(outside, sizeof(outside));
  com->onPacketReceived(overflow, sizeof(overflow));
  com->onPacketReceived(blank, 4);
  blank[4] ^= 1;
  com->onPacketReceived(blank, sizeof(blank));
  blank[4] ^= 1;
  com->onPacketReceived(blank, sizeof(blank));
  EXPECT_EQ(active[13], 0x3f);
  com->onPacketReceived(blank, sizeof(blank));
  for (size_t i = 0; i < 14; i++) {
    EXPECT_EQ(active[i], 0xff);
  }

  uint8_t legacy[] = {1, 0, 10, 1, 0x36};
  expected_write_onPacketReceived(legacy, sizeof(legacy), true);
  EXPECT_CALL(*knitterMock, retryLine());
  com->onPacketReceived(edge, sizeof(edge));
  EXPECT_EQ(active[13], 0xff);
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}

TEST_F(ComTest, test_debug) {
  uint8_t buffer[] = {static_cast<uint8_t>(AYAB_API::debug)};
  com->onPacketReceived(buffer, sizeof(buffer));
}

TEST_F(ComTest, test_update) {
  //EXPECT_CALL(*serialMock, available);
  com->update();
}

TEST_F(ComTest, test_send) {
  expect_write(true);
  uint8_t p[] = {1, 2, 3};
  com->send(p, 3);
}

TEST_F(ComTest, test_sendMsg1) {
  expect_write(true);
  com->sendMsg(AYAB_API::testRes, "abc");
}

TEST_F(ComTest, test_sendMsg2) {
  char buf[] = "abc\0";
  expect_write(true);
  com->sendMsg(AYAB_API::testRes, buf);
}

TEST_F(ComTest, test_send_reqLine) {
  expect_write(true);
  com->send_reqLine(0);
}

TEST_F(ComTest, test_send_indState) {
  EXPECT_CALL(*arduinoMock, analogRead(EOL_PIN_L));
  EXPECT_CALL(*arduinoMock, analogRead(EOL_PIN_R));
  expect_write(true);
  com->send_indState(Carriage::Knit, 0, ErrorCode::success);
}

TEST_F(ComTest,
       repeated_prefix_requires_negotiation_and_a_valid_requested_row) {
  uint8_t *active = nullptr;
  EXPECT_CALL(*knitterMock, getMachineType())
      .WillRepeatedly(Return(Machine_t::Kh270));
  EXPECT_CALL(*knitterMock, startKnitting(_, _, _, _))
      .Times(2)
      .WillRepeatedly(::testing::DoAll(::testing::SaveArg<2>(&active),
                                       Return(ErrorCode::success)));
  uint8_t spansOnly[] = {1, 0, 10, 0x80, 0xe4};
  uint8_t start[] = {1, 0, 10, 0xa0, 0xc7};
  uint8_t row[] = {0x44, 0, 3, 0, 0xc0, 0xdb, 13, 0xa8};
  uint8_t empty[] = {0x44, 0, 3, 0, 0xbb};
  uint8_t offset[] = {0x44, 0, 3, 2, 0xc0, 0x49};
  uint8_t oversized[] = {0x44, 0, 3, 0, 8, 8, 8, 8, 8, 8, 8, 8, 0x48};
  EXPECT_CALL(*knitterMock, retryLine()).Times(5);
  expected_write_onPacketReceived(spansOnly, sizeof(spansOnly), true);
  com->onPacketReceived(row, sizeof(row));
  expected_write_onPacketReceived(start, sizeof(start), true);
  ASSERT_NE(active, nullptr);
  com->onPacketReceived(empty, sizeof(empty));
  com->onPacketReceived(offset, sizeof(offset));
  com->onPacketReceived(oversized, sizeof(oversized));
  row[7] ^= 1;
  com->onPacketReceived(row, sizeof(row));
  row[7] ^= 1;
  EXPECT_CALL(*knitterMock, setNextLine(0))
      .WillOnce(Return(false))
      .WillOnce(Return(true));
  com->onPacketReceived(row, sizeof(row));
  EXPECT_EQ(active[0], 0xff);
  com->onPacketReceived(row, sizeof(row));
  for (size_t i = 0; i < 14; ++i) {
    EXPECT_EQ(active[i], static_cast<uint8_t>(~row[4 + i % 3]));
  }
  uint8_t last[] = {0x44, 1, 0, 1, 0x55, 0x59};
  EXPECT_CALL(*knitterMock, setNextLine(1)).WillOnce(Return(true));
  EXPECT_CALL(*knitterMock, setLastLine()).Times(1);
  com->onPacketReceived(last, sizeof(last));
  EXPECT_EQ(active[13], 0xaa);
  ASSERT_TRUE(Mock::VerifyAndClear(knitterMock));
}
