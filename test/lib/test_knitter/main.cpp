#include <gtest/gtest.h>

#include <vector>

#include "crc8.h"
#include "knitter.h"
#include "mcp23008.h"
#include "pcf8574.h"
#include "shield.h"

namespace {
using namespace hardwareAbstraction;
using Bytes = std::vector<uint8_t>;
struct Mock : HalInterface, PacketSerialInterface, I2cInterface {
  void (*receive)(const uint8_t *, size_t);
  void (*interrupt)();
  bool pulseOnSample = false;
  int ledValue = 0;
  int a = 0, b = 0, left = 512;
  unsigned long clock = 0;
  int low = 255, high = 255;
  int lastError = -1, lastConfirm = -1, lastPosition = -1, response = -1;
  std::vector<int> requests;
  Mock() {
    i2c = this;
    packetSerial = this;
  }
  void pinMode(uint8_t, uint8_t) override {}
  void digitalWrite(uint8_t pin, uint8_t value) override {
    if (pin == 5) ledValue = value;
  }
  int digitalRead(uint8_t p) override {
    return p == 2 ? a : p == 3 ? b : p == 7 ? 1 : 0;
  }
  void analogWrite(uint8_t, uint8_t) override {}
  int analogRead(uint8_t pin) override {
    if (pulseOnSample && pin == 15) {
      pulseOnSample = false;
      pulse();
    }
    return pin == 15 ? left : 512;
  }
  unsigned long millis() override { return clock; }
  void delayMicroseconds(unsigned int) override {}
  void attachInterrupt(uint8_t, void (*fn)(), int) override { interrupt = fn; }
  void setPacketHandler(void (*fn)(const uint8_t *, size_t)) override {
    receive = fn;
  }
  void schedule() override {}
  void send(const uint8_t *p, size_t n) override {
    response = p[0];
    if (p[0] == 0x84) {
      lastError = p[1];
      lastPosition = p[8];
    }
    if (p[0] == 0xc5 || p[0] == 0xc1) lastConfirm = p[1];
    if (p[0] == 0x82) requests.push_back(p[1]);
  }
  bool present = true, ack = true;
  int writes = 0;
  bool detect(uint8_t) override { return present; }
  uint8_t read(uint8_t, uint8_t) override { return 0; }
  bool write(uint8_t, uint8_t) override {
    ++writes;
    return ack;
  }
  bool write(uint8_t addr, uint8_t reg, uint8_t v) override {
    ++writes;
    if (!ack) return false;
    if (reg == 10) (addr == 32 ? low : high) = v;
    return true;
  }
  void cmd(Bytes p, bool bad = false) {
    p.push_back(crc8(p.data(), p.size()) ^ (bad ? 1 : 0));
    receive(p.data(), p.size());
  }
  void row(int number, int bits, bool bad = false, bool final = false) {
    Bytes p = {0x42, (uint8_t)number, 0, (uint8_t) final};
    p.resize(29, bits);
    cmd(p, bad);
  }
  void pulse() {
    b = 1;
    a = 1;
    interrupt();
    b = 0;
    a = 0;
    interrupt();
  }
};
struct Rig {
  Mock h;
  Knitter k{&h};
  Rig() { run(2); }
  void run(int n = 1) {
    while (n--) {
      h.clock++;
      k.schedule();
    }
  }
  void steps(int n) {
    while (n--) {
      h.pulse();
      run();
    }
  }
  void align() {
    h.left = 900;
    steps(1);
    h.left = 512;
    steps(3);
  }
  void init() {
    h.cmd({5, 1});
    ASSERT_TRUE(h.lastConfirm == 0);
    run(2);
    align();
  }
  void start() {
    h.cmd({1, 0, 10, 1});
    ASSERT_TRUE(h.lastConfirm == 0);
    run(2);
    ASSERT_FALSE(h.requests.empty());
    ASSERT_EQ(h.requests.back(), 0);
  }
};

TEST(Controller, DuplicateDoesNotReplaceActiveLine) {
  Rig r;
  r.init();
  r.start();
  r.h.row(0, 255);
  r.steps(13);
  ASSERT_EQ(r.h.low, 0xfe);
  r.h.row(0, 0);
  r.h.row(1, 0);
  r.steps(1);
  EXPECT_EQ(r.h.low, 0xfc);
  EXPECT_EQ(r.h.requests.size(), 1u);
}

TEST(Controller, RetriesOnlyPendingRequests) {
  Rig r;
  r.init();
  r.start();
  r.h.row(0, 255, true);
  EXPECT_EQ(r.h.lastError, 4);
  r.run(500);
  r.h.row(1, 0);
  EXPECT_EQ(r.h.requests, std::vector<int>({0, 0, 0, 0}));
  r.h.row(0, 255);
  r.h.row(1, 0, true);
  r.run(1000);
  EXPECT_EQ(r.h.requests.size(), 4u);
}

TEST(Controller, ProcessesAdjacentEdgesAndStopsOnOverrun) {
  Rig r;
  r.init();
  r.start();
  r.h.row(0, 255);
  r.steps(13);
  r.h.pulse();
  r.h.pulse();
  r.run();
  EXPECT_EQ(r.h.low, 0xf8);
  for (int i = 0; i < 20; ++i) r.h.pulse();
  r.run();
  EXPECT_EQ(r.h.low, 255);
  EXPECT_EQ(r.h.lastError, 0x25);
}

TEST(Controller, MovementDuringHallCalibrationIsRetained) {
  Rig r;
  r.h.cmd({5, 1});
  r.run(2);
  r.h.left = 900;
  r.steps(1);
  r.h.left = 512;
  r.steps(2);
  r.h.pulseOnSample = true;
  r.steps(1);
  r.run();
  r.h.cmd({0x44});
  EXPECT_EQ(r.h.lastPosition, 4);
}

TEST(Controller, NegativePositionDoesNotWrap) {
  Rig r;
  r.h.cmd({5, 1});
  r.run(2);
  r.h.left = 100;
  r.steps(1);
  r.h.left = 900;
  r.steps(1);
  r.h.left = 512;
  r.steps(2);
  EXPECT_EQ(r.h.lastPosition, 0);
}

TEST(Controller, ReconnectFromReadyAndMidRow) {
  Rig r;
  r.init();
  r.init();
  r.start();
  r.h.row(0, 255);
  r.steps(13);
  EXPECT_EQ(r.h.low, 0xfe);
  r.init();
  r.steps(13);
  EXPECT_EQ(r.h.low, 0xff);
  r.start();
  EXPECT_EQ(r.h.requests, std::vector<int>({0, 0}));
}

TEST(Controller, ConsecutiveJobs) {
  Rig r;
  r.init();
  r.start();
  r.h.row(0, 255, false, true);
  r.steps(36);
  r.run(2);
  r.init();
  r.start();
  EXPECT_EQ(r.h.requests, std::vector<int>({0, 0}));
}

TEST(Controller, InfoTestAndQuit) {
  Rig r;
  uint8_t p = 3;
  r.h.receive(&p, 1);
  EXPECT_EQ(r.h.lastError, 0);
  p = 4;
  r.h.receive(&p, 1);
  EXPECT_EQ(r.h.response, 0xc4);
  uint8_t single[] = {0x28, 0, 0};
  r.h.receive(single, 3);
  EXPECT_EQ(r.h.low, 0xfe);
  p = 0x2a;
  r.h.receive(&p, 1);
  EXPECT_EQ(r.h.response, 0xee);
  p = 0x2f;
  r.h.receive(&p, 1);
  r.run();
  EXPECT_EQ(r.h.low, 0xff);
}

TEST(Controller, MissingExpandersRejectInit) {
  Mock h;
  h.present = false;
  Knitter k(&h);
  k.schedule();
  h.cmd({5, 1});
  EXPECT_EQ(h.lastConfirm, 0x24);
  EXPECT_EQ(h.writes, 0);
}

TEST(Controller, DeviceCachesOnlySuccessfulWrites) {
  Mock h;
  Mcp23008 m(&h, 32);
  Pcf8574 p(&h, 33);
  for (GpioExpander *device : std::vector<GpioExpander *>{&m, &p}) {
    h.writes = 0;
    h.ack = false;
    device->update(0);
    h.ack = true;
    device->update(0);
    device->update(0);
    EXPECT_EQ(h.writes, 2);
  }
}

TEST(Controller, FlashAndBeepCanOverlap) {
  Mock h;
  Led led(&h, 5);
  led.flash(200);
  h.clock += 10;
  led.flash(200);
  led.schedule();
  EXPECT_EQ(h.ledValue, 1);
  Beeper b(&h, 9);
  b.beep(1);
  b.schedule();
  b.beep(1);
  for (int i = 0; i < 250; ++i) {
    ++h.clock;
    b.schedule();
  }
  EXPECT_TRUE(b.busy());
  for (int i = 0; i < 250; ++i) {
    ++h.clock;
    b.schedule();
  }
  EXPECT_FALSE(b.busy());
}
}  // namespace
