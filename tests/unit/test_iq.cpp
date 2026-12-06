#include <cmath>
#include <cstring>
#include <functional>
#include <utility>

#include "harness.h"

#include "tion-api-4s.h"
#include "tion-api-iq.h"
#include "tion-api-ble-lt.h"

using dentra::tion::tion_dev_info_t;
using dentra::tion::TionLtBleProtocol;
using dentra::tion::TionState;
using dentra::tion::TionStateCall;
using dentra::tion_4s::Tion4sApi;
using dentra::tion_iq::tioniq_raw_frame_t;
using dentra::tion_iq::tioniq_state_set_t;
using dentra::tion_iq::tioniq_state_t;
using dentra::tion_iq::TionIqApi;

using namespace dentra::tion_iq;

namespace {

// Live frames from Tion IQ 200 (FW 0001, HW 1), without BLE packet header.

// state: power, sound, day light (3), auto, fan 6, timer 18 h, pm2.5 334, cmd_id 1620072189
const char *const RX_STATE = "2f 00 3a b3 31 32 01 00 00 00 fd 56 90 60 8f 0d 06 06 12 4e 01 00 00 5d 40 04 04 19"
                             "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 bd 57";
// manual, fan 3, evening light (2), sound, lock, cmd_id 1620072190
const char *const TX_SET1 = "1a 00 3a ad 30 32 01 00 00 00 fe 56 90 60 1b 00 03 00 00 00 00 00 00 00 1c 8d";
// immediate response to TX_SET1: new cmd_id, but state before applying
const char *const RX_SET1_ACK = "2f 00 3a ef 31 32 01 00 00 00 fe 56 90 60 8f 0d 06 06 12 4e 01 00 00 5d 40 04 04 19"
                                "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 57 77";
// state after applying TX_SET1, timer 18 h is not changed
const char *const RX_SET1_CONFIRM =
    "2f 00 3a 13 31 32 01 00 00 00 fe 56 90 60 9b 09 06 03 12 4e 01 00 00 5d 40 04 04 1a"
    "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 81 a0";
// state: auto, fan 6, day light, unlocked, timer 2 h, cmd_id 1620072192
const char *const RX_STATE2 = "2f 00 3a 73 31 32 01 00 00 00 00 57 90 60 8f 0d 06 06 02 4d 01 00 00 5e 40 04 04 1b"
                              "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 66 34";
// night: manual, fan 1, night light (1), no sound
const char *const TX_SET3_PAYLOAD = "05 00 01 00 00 00 00 00 00 00";
const char *const RX_SET3_ACK = "2f 00 3a af 31 32 01 00 00 00 02 57 90 60 8f 0d 06 06 02 4d 01 00 00 5e 40 04 04 1b"
                                "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 de 64";
const char *const RX_SET3_CONFIRM =
    "2f 00 3a d3 31 32 01 00 00 00 02 57 90 60 85 09 06 01 02 4d 01 00 00 5f 40 04 04 1c"
    "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 af 60";
// power off from night mode
const char *const TX_STANDBY_PAYLOAD = "04 00 01 00 00 00 00 00 00 00";
const char *const RX_STANDBY_ACK = "2f 00 3a 0f 31 32 01 00 00 00 04 57 90 60 85 09 06 01 02 4d 01 00 00 5f 40 04 04 1c"
                                   "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 9b c5";
// standby: fan 0, timer off
const char *const RX_STANDBY_CONFIRM =
    "2f 00 3a 33 31 32 01 00 00 00 04 57 90 60 82 01 06 00 00 4d 01 00 00 60 40 04 04 1c"
    "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 47 2c";
// device info payload: work mode 1, device type 0x8012, firmware 0001, hardware 0001
const char *const RX_DEV_INFO_PAYLOAD = "01 12 80 00 00 01 00 01 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00";

const char *const TX_DEV_INFO_REQ = "80 0c 00 3a ad 32 33 01 00 00 00 ce a6";
const char *const TX_STATE_REQ = "80 0c 00 3a ad 32 32 01 00 00 00 64 f7";

/// Splits frame to BLE packets same as the device does.
std::vector<test::bytes_t> ble_packets(const test::bytes_t &frame) {
  constexpr size_t mtu = 19;
  // packet types, same as in tion-api-ble-lt.cpp
  constexpr uint8_t first = 0 << 6, middle = 1 << 6, single = 2 << 6, last = 3 << 6;
  std::vector<test::bytes_t> res;
  if (frame.size() <= mtu) {
    test::bytes_t pkt{single};
    pkt.insert(pkt.end(), frame.begin(), frame.end());
    res.push_back(pkt);
    return res;
  }
  for (size_t pos = 0; pos < frame.size(); pos += mtu) {
    const auto len = std::min(mtu, frame.size() - pos);
    const uint8_t type = pos == 0 ? first : pos + len == frame.size() ? last : middle;
    test::bytes_t pkt{type};
    pkt.insert(pkt.end(), frame.begin() + pos, frame.begin() + pos + len);
    res.push_back(pkt);
  }
  return res;
}

std::vector<test::bytes_t> ble_packets(const std::string &frame_hex) { return ble_packets(test::from_hex(frame_hex)); }

std::string packets_hex(const std::vector<test::bytes_t> &packets) {
  std::string res;
  for (auto &&p : packets) {
    if (!res.empty()) {
      res += ' ';
    }
    res += test::to_hex(p);
  }
  return res;
}

tioniq_state_t state_payload(const std::string &frame_hex) {
  const auto frame = test::from_hex(frame_hex);
  REQUIRE(frame.size() == 47);
  tioniq_state_t st;
  std::memcpy(&st, frame.data() + 14, sizeof(st));
  return st;
}

tioniq_state_set_t set_payload(const std::string &payload_hex) {
  const auto data = test::from_hex(payload_hex);
  REQUIRE(data.size() == sizeof(tioniq_state_set_t));
  tioniq_state_set_t st;
  std::memcpy(&st, data.data(), sizeof(st));
  return st;
}

uint32_t frame_cmd_id(const std::string &frame_hex) {
  const auto frame = test::from_hex(frame_hex);
  REQUIRE(frame.size() > 14);
  uint32_t cmd_id;
  std::memcpy(&cmd_id, frame.data() + 10, sizeof(cmd_id));
  return cmd_id;
}

std::vector<test::bytes_t> state_response(const tioniq_state_t &st, uint32_t cmd_id) {
  return test::encode_ble<TionLtBleProtocol>(FRAME_TYPE_STATE_RSP, tioniq_raw_frame_t<tioniq_state_t>{cmd_id, st});
}

class IqHarness : public test::BleHarness<TionIqApi, TionLtBleProtocol> {
 public:
  struct Deferred {
    uint32_t timeout;
    std::function<void()> fn;
  };

  /// BLE packets written to the device.
  std::vector<test::bytes_t> packets;
  /// Deferred calls.
  std::vector<Deferred> deferred;
  /// Number of state notifications.
  int notified{};

  IqHarness() {
    this->protocol.set_protocol_writer([this](const uint8_t *data, size_t size) {
      this->tx.insert(this->tx.end(), data, data + size);
      this->packets.emplace_back(data, data + size);
      return true;
    });
    this->api.set_defer([this](uint32_t timeout, std::function<void()> &&fn) {
      this->deferred.push_back({timeout, std::move(fn)});
    });
    this->api.set_on_state([this](const TionState &, uint32_t) { this->notified++; });
  }

  using test::BleHarness<TionIqApi, TionLtBleProtocol>::receive;
  void receive_frame(const std::string &frame_hex) { this->receive(ble_packets(frame_hex)); }

  /// Returns written packets as hex and clears them.
  std::string take_packets() {
    auto res = packets_hex(this->packets);
    this->packets.clear();
    this->tx.clear();
    return res;
  }

  /// Decodes written frames.
  std::vector<test::Frame> frames() const {
    std::vector<test::Frame> frames;
    TionLtBleProtocol decoder;
    decoder.set_protocol_reader([&frames](const dentra::tion::tion_any_ble_frame_t &frame, size_t size) {
      const auto *data = frame.data;
      frames.push_back({frame.type, test::bytes_t(data, data + size - frame.head_size())});
    });
    for (auto &&p : this->packets) {
      decoder.read_data(p.data(), p.size());
    }
    return frames;
  }

  /// Decodes written frames and clears them.
  std::vector<test::Frame> take_frames() {
    auto frames = this->frames();
    this->packets.clear();
    this->tx.clear();
    return frames;
  }

  /// Runs deferred calls and returns their timeouts.
  std::vector<uint32_t> run_deferred() {
    std::vector<uint32_t> timeouts;
    auto calls = std::move(this->deferred);
    this->deferred.clear();
    for (auto &&d : calls) {
      timeouts.push_back(d.timeout);
      d.fn();
    }
    return timeouts;
  }
};

/// Fake Tion IQ 200 with FW 0001 behavior.
class Iq200Fake {
 public:
  tioniq_state_t st;
  uint32_t last_cmd_id;
  int applied{};
  int ignored{};

  explicit Iq200Fake(const std::string &frame_hex = RX_STATE)
      : st(state_payload(frame_hex)), last_cmd_id(frame_cmd_id(frame_hex)) {}

  /// Handles frames written by api, returns number of handled frames.
  size_t process(IqHarness &h) {
    const auto frames = h.take_frames();
    for (auto &&f : frames) {
      if (f.type == FRAME_TYPE_STATE_REQ) {
        h.receive(state_response(this->st, this->last_cmd_id));
      } else if (f.type == FRAME_TYPE_DEV_INFO_REQ) {
        tion_dev_info_t info;
        const auto data = test::from_hex(RX_DEV_INFO_PAYLOAD);
        std::memcpy(&info, data.data(), sizeof(info));
        h.receive(test::encode_ble<TionLtBleProtocol>(FRAME_TYPE_DEV_INFO_RSP, info));
      } else if (f.type == FRAME_TYPE_STATE_SET) {
        const auto &req = f.as<tioniq_raw_frame_t<tioniq_state_set_t>>();
        // the timer must be never touched
        CHECK_FALSE(req.data.set_timer);
        CHECK(req.data.timer == 0);
        CHECK(req.data.reserved0_5_7 == 0);
        CHECK(req.data.reserved1_0_3 == 0);
        CHECK(req.data.reserved1_6_7 == 0);
        for (auto &&r : req.data.reserved) {
          CHECK(r == 0);
        }
        if (req.cmd_id == 0 || req.cmd_id == this->last_cmd_id) {
          this->ignored++;
          h.receive(state_response(this->st, this->last_cmd_id));
          continue;
        }
        this->last_cmd_id = req.cmd_id;
        // the immediate response contains the state before applying
        h.receive(state_response(this->st, this->last_cmd_id));
        this->apply_(req.data);
      } else {
        FAIL("unexpected frame type ", f.type);
      }
    }
    return frames.size();
  }

  /// Runs api deferred calls and handles all requests until api becomes idle.
  void complete(IqHarness &h) {
    for (int i = 0; i < 10 && (this->process(h) > 0 || !h.deferred.empty()); i++) {
      h.run_deferred();
    }
    REQUIRE_FALSE(h.api.is_busy());
  }

 protected:
  tioniq_state_t saved_{};

  void apply_(const tioniq_state_set_t &req) {
    this->applied++;
    if (!this->st.power_state && req.power_state) {
      // wake up restores previous settings and ignores others
      this->st = this->saved_;
      this->st.power_state = true;
      return;
    }
    if (!req.power_state) {
      if (this->st.power_state) {
        this->saved_ = this->st;
        this->st.power_state = false;
        this->st.sound_state = true;
        this->st.led_state = 0;
        this->st.lock_state = false;
        this->st.ma_auto = false;
        this->st.timer_state = false;
        this->st.timer = 0;
        this->st.fan_speed = 0;
      }
      return;
    }
    this->st.sound_state = req.sound_state;
    this->st.led_state = req.led_state;
    this->st.lock_state = req.lock_state;
    this->st.ma_auto = req.ma_auto;
    if (!req.ma_auto) {
      this->st.fan_speed = req.fan_speed;
    }
  }
};

/// Api with initial state received from the fake device.
struct IqBench {
  IqHarness h;
  Iq200Fake dev;

  explicit IqBench(const std::string &frame_hex = RX_STATE) : dev(frame_hex) {
    this->h.api.request_state();
    this->dev.complete(this->h);
    REQUIRE(this->h.api.get_state().is_initialized());
  }

  void perform(TionStateCall &call) {
    call.perform();
    this->dev.complete(this->h);
  }
};

}  // namespace

TEST_CASE("iq ble: traits") {
  TionIqApi api;
  const auto &traits = api.get_traits();
  CHECK(traits.is_iq);
  CHECK(traits.supports_native_auto);
  CHECK(traits.supports_sound_state);
  CHECK_FALSE(traits.supports_led_state);
  CHECK(traits.supports_work_time);
  CHECK(traits.supports_fan_time);
  CHECK_FALSE(traits.supports_boost);
  CHECK_FALSE(traits.supports_reset_filter);
  CHECK_FALSE(traits.supports_kiv);
  CHECK_FALSE(traits.supports_gate_position_change);
  CHECK(traits.max_fan_speed == 6);
  CHECK(traits.errors_decode == nullptr);

  // breezers are not affected
  Tion4sApi api4s;
  CHECK_FALSE(api4s.get_traits().is_iq);
  CHECK_FALSE(api4s.get_traits().supports_native_auto);
}

TEST_CASE("iq ble: requests encoding") {
  IqHarness h;

  // first request_state also requests device info, state is requested without cmd_id
  h.api.request_state();
  CHECK(h.take_packets() == test::hex(TX_DEV_INFO_REQ) + " " + test::hex(TX_STATE_REQ));
}

TEST_CASE("iq ble: device info response") {
  IqHarness h;

  tion_dev_info_t info;
  const auto data = test::from_hex(RX_DEV_INFO_PAYLOAD);
  REQUIRE(data.size() == sizeof(info));
  std::memcpy(&info, data.data(), sizeof(info));
  const uint32_t device_type = info.device_type;
  CHECK(device_type == tion_dev_info_t::IQ200);

  // device type is not validated
  SUBCASE("live device type") {}
  SUBCASE("advertising family code") { info.device_type = static_cast<tion_dev_info_t::device_type_t>(0x8004); }
  SUBCASE("advertising family and subtype") {
    info.device_type = static_cast<tion_dev_info_t::device_type_t>(0x02008004);
  }

  h.receive(test::encode_ble<TionLtBleProtocol>(FRAME_TYPE_DEV_INFO_RSP, info));
  REQUIRE(h.rx_frames == 1);
  CHECK(h.api.get_state().firmware_version == 0x0001);
  CHECK(h.api.get_state().hardware_version == 0x0001);

  // device info is known, only state is requested
  h.api.request_state();
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
}

TEST_CASE("iq ble: real multi-packet state response") {
  IqHarness h;
  const auto packets = ble_packets(RX_STATE);
  REQUIRE(packets.size() == 3);
  h.receive(packets[0]);
  h.receive(packets[1]);
  // frame is passed to api only after the last packet
  CHECK(h.rx_frames == 0);
  h.receive(packets[2]);
  REQUIRE(h.rx_frames == 1);
  CHECK(h.notified == 1);

  const auto &st = h.api.get_state();
  CHECK(st.is_initialized());
  CHECK(st.power_state);
  CHECK(st.sound_state);
  CHECK(st.auto_state);
  CHECK(st.comm_source == dentra::tion::CommSource::AUTO);
  CHECK(st.fan_speed == 6);
  CHECK(st.max_fan_speed == 6);
  CHECK(st.work_time == 67387485);
  CHECK(st.fan_time == 54457113);
  CHECK(st.filter_time_left == 0);
  CHECK(st.filter_state);
  CHECK_FALSE(st.heater_state);
  CHECK(st.errors == 0);
  CHECK(h.api.get_led_mode() == 3);
  CHECK_FALSE(h.api.get_lock_state());
  CHECK(h.api.get_pm25() == 334.0f);
  CHECK(h.api.get_voc() == 0.0f);
  CHECK(std::string(h.api.get_air_quality()) == "bad");
  CHECK_FALSE(h.api.is_busy());
}

TEST_CASE("iq ble: corrupted state is ignored") {
  IqHarness h;
  auto frame = test::from_hex(RX_STATE);
  frame[20] ^= 0x01;
  h.receive(ble_packets(frame));
  CHECK(h.rx_frames == 0);
  CHECK(h.notified == 0);
  CHECK_FALSE(h.api.get_state().is_initialized());
}

TEST_CASE("iq ble: pm2.5 and air quality") {
  IqHarness h;
  auto st = state_payload(RX_STATE);

  SUBCASE("sensor warm-up") {
    st.pm_value = 0x8000;
    h.receive(state_response(st, 1));
    CHECK(std::isnan(h.api.get_pm25()));
    CHECK(std::string(h.api.get_air_quality()).empty());
  }
  SUBCASE("good") {
    st.pm_value = 25;
    h.receive(state_response(st, 1));
    CHECK(h.api.get_pm25() == 25.0f);
    CHECK(std::string(h.api.get_air_quality()) == "good");
  }
  SUBCASE("medium low") {
    st.pm_value = 26;
    h.receive(state_response(st, 1));
    CHECK(std::string(h.api.get_air_quality()) == "medium");
  }
  SUBCASE("medium high") {
    st.pm_value = 55;
    h.receive(state_response(st, 1));
    CHECK(std::string(h.api.get_air_quality()) == "medium");
  }
  SUBCASE("bad") {
    st.pm_value = 56;
    h.receive(state_response(st, 1));
    CHECK(std::string(h.api.get_air_quality()) == "bad");
  }
  SUBCASE("voc") {
    st.voc_value = 123;
    h.receive(state_response(st, 1));
    CHECK(h.api.get_voc() == 123.0f);
  }
}

TEST_CASE("iq ble: filter warning") {
  IqHarness h;
  auto st = state_payload(RX_STATE);

  st.filter_time = 31 * 24 * 3600;
  h.receive(state_response(st, 1));
  CHECK(h.api.get_state().filter_time_left == 31 * 24 * 3600);
  CHECK_FALSE(h.api.get_state().filter_state);

  st.filter_time = 31 * 24 * 3600 - 1;
  h.receive(state_response(st, 1));
  CHECK(h.api.get_state().filter_state);

  st.filter_time = 180 * 24 * 3600;
  h.receive(state_response(st, 1));
  CHECK_FALSE(h.api.get_state().filter_state);
}

TEST_CASE("iq ble: live command sequence") {
  IqHarness h;
  h.receive_frame(RX_STATE);
  REQUIRE(h.notified == 1);

  // manual fan 3, evening light, lock
  {
    TionStateCall call(&h.api);
    call.set_fan_speed(3);
    call.set_led_mode(2);
    call.set_lock_state(true);
    call.perform();
  }
  // same bytes as in the live capture, cmd_id is the last device cmd_id + 1
  CHECK(h.take_packets() == packets_hex(ble_packets(TX_SET1)));
  CHECK(h.api.is_busy());
  CHECK(h.deferred.empty());

  // immediate response contains the state before applying, it must not be published
  h.receive_frame(RX_SET1_ACK);
  CHECK(h.notified == 1);
  CHECK(h.api.get_state().fan_speed == 6);
  CHECK(h.api.get_state().auto_state);
  CHECK(h.api.get_led_mode() == 3);
  CHECK(h.take_packets().empty());

  // state received before the confirmation request is outdated
  h.receive_frame(RX_SET1_ACK);
  CHECK(h.notified == 1);
  CHECK(h.api.get_state().fan_speed == 6);

  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));

  h.receive_frame(RX_SET1_CONFIRM);
  CHECK(h.notified == 2);
  CHECK_FALSE(h.api.is_busy());
  CHECK(h.api.get_state().fan_speed == 3);
  CHECK_FALSE(h.api.get_state().auto_state);
  CHECK(h.api.get_state().sound_state);
  CHECK(h.api.get_led_mode() == 2);
  CHECK(h.api.get_lock_state());

  // the state changed by other client
  h.receive_frame(RX_STATE2);
  CHECK(h.notified == 3);
  CHECK(h.api.get_state().auto_state);
  CHECK(h.api.get_state().fan_speed == 6);
  CHECK_FALSE(h.api.get_lock_state());

  // night: manual fan 1, night light, no sound
  {
    TionStateCall call(&h.api);
    call.set_fan_speed(1);
    call.set_led_mode(1);
    call.set_sound_state(false);
    call.perform();
  }
  auto frames = h.take_frames();
  REQUIRE(frames.size() == 1);
  CHECK(frames[0].type == FRAME_TYPE_STATE_SET);
  CHECK(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id == 1620072193);
  CHECK(test::to_bytes(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data) ==
        test::to_bytes(set_payload(TX_SET3_PAYLOAD)));

  h.receive_frame(RX_SET3_ACK);
  CHECK(h.notified == 3);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive_frame(RX_SET3_CONFIRM);
  CHECK(h.notified == 4);
  CHECK(h.api.get_state().fan_speed == 1);
  CHECK_FALSE(h.api.get_state().auto_state);
  CHECK_FALSE(h.api.get_state().sound_state);
  CHECK(h.api.get_led_mode() == 1);

  // standby
  {
    TionStateCall call(&h.api);
    call.set_power_state(false);
    call.perform();
  }
  frames = h.take_frames();
  REQUIRE(frames.size() == 1);
  CHECK(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id == 1620072195);
  CHECK(test::to_bytes(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data) ==
        test::to_bytes(set_payload(TX_STANDBY_PAYLOAD)));

  h.receive_frame(RX_STANDBY_ACK);
  CHECK(h.api.get_state().power_state);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive_frame(RX_STANDBY_CONFIRM);
  CHECK(h.notified == 5);
  CHECK_FALSE(h.api.get_state().power_state);
  CHECK(h.api.get_state().get_fan_speed() == 0);
  // standby reports fan speed 0, the last known speed is kept
  CHECK(h.api.get_state().fan_speed == 1);
  CHECK_FALSE(h.api.is_busy());
}

TEST_CASE("iq ble: timer is never changed") {
  const auto set1 = test::from_hex(TX_SET1);
  // p[1] bit 5 is set_timer, p[3] is timer
  CHECK((set1[14 + 1] & 0x20) == 0);
  CHECK(set1[14 + 3] == 0);
  // the device kept its 18 h timer after the command
  CHECK(state_payload(RX_SET1_ACK).timer_state);
  CHECK(state_payload(RX_SET1_ACK).timer == 18);
  CHECK(state_payload(RX_SET1_CONFIRM).timer_state);
  CHECK(state_payload(RX_SET1_CONFIRM).timer == 18);
}

TEST_CASE("iq ble: cmd_id") {
  IqHarness h;
  auto st = state_payload(RX_STATE);

  auto write_fan = [&h](uint8_t fan_speed) -> uint32_t {
    TionStateCall call(&h.api);
    call.set_fan_speed(fan_speed);
    call.perform();
    const auto frames = h.take_frames();
    REQUIRE(frames.size() == 1);
    return frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id;
  };
  auto confirm = [&h, &st](uint32_t cmd_id) {
    h.receive(state_response(st, cmd_id));
    h.run_deferred();
    h.take_packets();
    h.receive(state_response(st, cmd_id));
    REQUIRE_FALSE(h.api.is_busy());
  };

  SUBCASE("next after device cmd_id") {
    h.receive(state_response(st, 100));
    CHECK(write_fan(1) == 101);
    confirm(101);
    CHECK(write_fan(2) == 102);
  }
  SUBCASE("never goes back") {
    h.receive(state_response(st, 100));
    CHECK(write_fan(1) == 101);
    confirm(101);
    // e.g. after device restart
    h.receive(state_response(st, 5));
    CHECK(write_fan(2) == 102);
  }
  SUBCASE("skips zero") {
    h.receive(state_response(st, 0xFFFFFFFF));
    CHECK(write_fan(1) == 1);
  }
}

TEST_CASE("iq ble: lost immediate response") {
  IqHarness h;
  h.receive_frame(RX_STATE);
  TionStateCall call(&h.api);
  call.set_fan_speed(3);
  call.perform();
  h.take_packets();

  // periodic state request answered with the previous cmd_id is handled as the immediate response
  h.receive_frame(RX_STATE);
  CHECK(h.notified == 1);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive_frame(RX_SET1_CONFIRM);
  CHECK(h.notified == 2);
  CHECK_FALSE(h.api.is_busy());
}

TEST_CASE("iq ble: changes during command are merged") {
  IqBench b;
  auto &h = b.h;

  {
    TionStateCall call(&h.api);
    call.set_fan_speed(2);
    call.perform();
  }
  REQUIRE(h.api.is_busy());
  {
    TionStateCall call(&h.api);
    call.set_fan_speed(4);
    call.perform();
  }
  {
    TionStateCall call(&h.api);
    call.set_lock_state(true);
    call.perform();
  }

  // only the first command is written
  const auto applied = b.dev.applied;
  auto frames = h.frames();
  REQUIRE(frames.size() == 1);
  CHECK(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data.fan_speed == 2);
  CHECK_FALSE(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data.lock_state);
  REQUIRE(b.dev.process(h) == 1);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  REQUIRE(b.dev.process(h) == 1);
  CHECK(h.api.get_state().fan_speed == 2);

  // merged changes are written as one command after the confirmation
  frames = h.frames();
  REQUIRE(frames.size() == 1);
  const auto &req = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>();
  CHECK(req.cmd_id == b.dev.last_cmd_id + 1);
  CHECK(req.data.fan_speed == 4);
  CHECK(req.data.lock_state);
  CHECK_FALSE(req.data.ma_auto);
  CHECK(h.api.is_busy());

  b.dev.complete(h);
  CHECK(b.dev.applied == applied + 2);
  CHECK(h.api.get_state().fan_speed == 4);
  CHECK(h.api.get_lock_state());
}

TEST_CASE("iq ble: wake up from standby") {
  IqBench b;
  auto &h = b.h;

  {
    TionStateCall call(&h.api);
    call.set_power_state(false);
    b.perform(call);
  }
  REQUIRE_FALSE(h.api.get_state().power_state);
  const auto applied = b.dev.applied;

  SUBCASE("with other changes in two steps") {
    TionStateCall call(&h.api);
    call.set_power_state(true);
    call.set_fan_speed(2);
    call.set_led_mode(1);
    call.set_lock_state(true);
    call.perform();

    // only power on
    auto frames = h.frames();
    REQUIRE(frames.size() == 1);
    CHECK(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data.power_state);
    REQUIRE(b.dev.process(h) == 1);
    REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::WAKE_DELAY});
    REQUIRE(b.dev.process(h) == 1);
    // the device restored previous settings
    CHECK(h.api.get_state().power_state);
    CHECK(h.api.get_state().auto_state);
    CHECK(h.api.get_state().fan_speed == 6);
    CHECK(h.api.get_led_mode() == 3);

    // other changes are written after the wake up
    frames = h.frames();
    REQUIRE(frames.size() == 1);
    const auto &req = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>();
    CHECK(req.data.power_state);
    CHECK(req.data.fan_speed == 2);
    CHECK_FALSE(req.data.ma_auto);
    CHECK(req.data.led_state == 1);
    CHECK(req.data.lock_state);
    REQUIRE(b.dev.process(h) == 1);
    REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
    b.dev.complete(h);

    CHECK(b.dev.applied == applied + 2);
    CHECK(h.api.get_state().power_state);
    CHECK_FALSE(h.api.get_state().auto_state);
    CHECK(h.api.get_state().fan_speed == 2);
    CHECK(h.api.get_led_mode() == 1);
    CHECK(h.api.get_lock_state());
  }

  SUBCASE("power only in one step") {
    TionStateCall call(&h.api);
    call.set_power_state(true);
    call.perform();
    REQUIRE(b.dev.process(h) == 1);
    REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
    b.dev.complete(h);

    CHECK(b.dev.applied == applied + 1);
    CHECK(h.api.get_state().power_state);
    CHECK(h.api.get_state().auto_state);
    CHECK(h.api.get_state().fan_speed == 6);
  }
}

TEST_CASE("iq ble: power on after start in standby") {
  // the first state is received in standby with fan speed 0
  IqBench b(RX_STANDBY_CONFIRM);
  auto &h = b.h;
  REQUIRE_FALSE(h.api.get_state().power_state);
  REQUIRE(h.api.get_state().fan_speed == 0);

  TionStateCall call(&h.api);
  call.set_power_state(true);
  call.perform();

  const auto frames = h.frames();
  REQUIRE(frames.size() == 1);
  const auto &req = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>();
  CHECK(req.data.power_state);
  // speed 0 is not valid for the device
  CHECK(req.data.fan_speed == 1);
}

TEST_CASE("iq ble: native auto") {
  IqBench b;
  auto &h = b.h;
  REQUIRE(h.api.get_state().auto_state);
  REQUIRE(h.api.get_state().fan_speed == 6);

  SUBCASE("manual speed equal to the current speed disables auto") {
    TionStateCall call(&h.api);
    call.set_fan_speed(6);
    b.perform(call);
    CHECK_FALSE(h.api.get_state().auto_state);
    CHECK(h.api.get_state().fan_speed == 6);
  }

  SUBCASE("enable auto without auto co2 configuration") {
    {
      TionStateCall call(&h.api);
      call.set_fan_speed(2);
      b.perform(call);
    }
    REQUIRE_FALSE(h.api.get_state().auto_state);
    REQUIRE_FALSE(h.api.auto_is_valid());
    TionStateCall call(&h.api);
    call.set_auto_state(true);
    b.perform(call);
    CHECK(h.api.get_state().auto_state);
  }

  SUBCASE("software auto update is not used") {
    TionStateCall call(&h.api);
    h.api.set_auto_update_func([](uint16_t) -> uint8_t { return 1; });
    CHECK_FALSE(h.api.auto_update(1000, &call));
    CHECK_FALSE(call.has_changes());
  }
}

TEST_CASE("iq ble: software boost with native auto") {
  IqBench b;
  auto &h = b.h;
  REQUIRE(h.api.get_state().auto_state);
  REQUIRE(h.api.get_state().fan_speed == 6);

  {
    TionStateCall call(&h.api);
    h.api.enable_boost(true, &call);
    call.perform();
  }
  const auto frames = h.frames();
  REQUIRE(frames.size() == 1);
  // auto is disabled to keep the boost speed
  CHECK_FALSE(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data.ma_auto);
  CHECK(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data.fan_speed == 6);
  b.dev.complete(h);
  REQUIRE(h.api.is_boost_running());
  CHECK_FALSE(h.api.get_state().auto_state);

  SUBCASE("enabling auto cancels boost") {
    TionStateCall call(&h.api);
    call.set_auto_state(true);
    b.perform(call);
    CHECK_FALSE(h.api.is_boost_running());
    CHECK(h.api.get_state().auto_state);
  }

  SUBCASE("auto is restored after boost") {
    b.dev.st.work_time += h.api.get_boost_time();
    h.api.request_state();
    b.dev.complete(h);
    CHECK_FALSE(h.api.is_boost_running());
    CHECK(h.api.get_state().auto_state);
  }
}

TEST_CASE("iq ble: software boost from standby with saved auto") {
  // saved pre-standby state has auto_mode=true and fan_speed=6
  IqBench b;
  auto &h = b.h;
  REQUIRE(h.api.get_state().auto_state);
  REQUIRE(h.api.get_state().fan_speed == 6);

  {
    TionStateCall call(&h.api);
    call.set_power_state(false);
    b.perform(call);
  }
  REQUIRE_FALSE(h.api.get_state().power_state);

  {
    TionStateCall call(&h.api);
    h.api.enable_boost(true, &call);
    call.perform();
  }
  // step 1: wake up; step 2: fan 6 + auto off
  b.dev.complete(h);
  CHECK(h.api.is_boost_running());
  CHECK(h.api.get_state().power_state);
  CHECK_FALSE(h.api.get_state().auto_state);
  CHECK(h.api.get_state().fan_speed == 6);

  {
    TionStateCall call(&h.api);
    h.api.enable_boost(false, &call);
    b.perform(call);
  }
  CHECK_FALSE(h.api.is_boost_running());
  CHECK_FALSE(h.api.get_state().power_state);
}
