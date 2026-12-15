#include <cmath>
#include <cstring>
#include <functional>
#include <new>
#include <type_traits>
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
// manual, fan 3, evening light (2), sound, lock, cmd_id 1620072190 (8-byte payload, unknown0_7 copied)
const char *const TX_SET1 = "18 00 3a ad 30 32 01 00 00 00 fe 56 90 60 9b 00 03 00 00 00 00 00 c1 93";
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
const char *const TX_SET3_PAYLOAD = "85 00 01 00 00 00 00 00";
const char *const RX_SET3_ACK = "2f 00 3a af 31 32 01 00 00 00 02 57 90 60 8f 0d 06 06 02 4d 01 00 00 5e 40 04 04 1b"
                                "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 de 64";
const char *const RX_SET3_CONFIRM =
    "2f 00 3a d3 31 32 01 00 00 00 02 57 90 60 85 09 06 01 02 4d 01 00 00 5f 40 04 04 1c"
    "f3 3e 03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 af 60";
// power off from night mode
const char *const TX_STANDBY_PAYLOAD = "84 00 01 00 00 00 00 00";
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
        CHECK(req.data.unused0_5_6 == 0);
        CHECK_FALSE(req.data.factory_reset);
        CHECK_FALSE(req.data.error_reset);
        CHECK(req.data.unused1_6_7 == 0);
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
    this->st.unknown0_7 = req.unknown0_7;
    this->st.ma_connected = req.ma_connected;
    this->st.ma_auto = req.ma_auto;
    if (req.filter_reset) {
      this->st.filter_time = 180 * 24 * 3600;
      this->st.filter_time_2 = 180 * 24 * 3600;
      this->st.filter_state = false;
      this->st.biosafety = true;
    }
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
  CHECK(traits.supports_reset_filter);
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
  const auto device_type = info.device_type;
  const auto device_subtype = info.device_subtype;
  CHECK(device_type == tion_dev_info_t::IQ200_FW0001);
  CHECK(device_subtype == tion_dev_info_t::NONE);

  // device type is not validated
  SUBCASE("live FW 0001 device type") {}
  SUBCASE("IQ 200 type and subtype") {
    info.device_type = tion_dev_info_t::IQ;
    info.device_subtype = tion_dev_info_t::IQ200;
    const auto bytes = test::to_bytes(info);
    CHECK(bytes[1] == 0x04);
    CHECK(bytes[2] == 0x80);
    CHECK(bytes[3] == 0x00);
    CHECK(bytes[4] == 0x02);
  }
  SUBCASE("IQ 400 type and subtype") {
    info.device_type = tion_dev_info_t::IQ;
    info.device_subtype = tion_dev_info_t::IQ400;
    const auto bytes = test::to_bytes(info);
    CHECK(bytes[1] == 0x04);
    CHECK(bytes[2] == 0x80);
    CHECK(bytes[3] == 0x00);
    CHECK(bytes[4] == 0x04);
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
  CHECK_FALSE(h.api.get_biosafety());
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

    st.power_state = false;
    h.receive(state_response(st, 2));
    CHECK(h.api.get_voc() == 123.0f);

    st.voc_value = 0;
    h.receive(state_response(st, 3));
    CHECK(h.api.get_voc() == 0.0f);
  }
  SUBCASE("periodic 0x8000 holds last valid value while powered on and resets in standby") {
    st.power_state = true;
    st.pm_value = 0x8000;
    h.receive(state_response(st, 1));
    CHECK(std::isnan(h.api.get_pm25()));
    CHECK(std::string(h.api.get_air_quality()).empty());

    st.pm_value = 14;
    h.receive(state_response(st, 2));
    CHECK(h.api.get_pm25() == 14.0f);
    CHECK(std::string(h.api.get_air_quality()) == "good");

    st.pm_value = 0x8000;
    h.receive(state_response(st, 3));
    CHECK(h.api.get_pm25() == 14.0f);
    CHECK(std::string(h.api.get_air_quality()) == "good");

    st.power_state = false;
    st.pm_value = 14;
    h.receive(state_response(st, 4));
    CHECK(std::isnan(h.api.get_pm25()));
    CHECK(std::string(h.api.get_air_quality()).empty());

    st.power_state = true;
    st.pm_value = 0x8000;
    h.receive(state_response(st, 5));
    CHECK(std::isnan(h.api.get_pm25()));
    CHECK(std::string(h.api.get_air_quality()).empty());

    st.pm_value = 40;
    h.receive(state_response(st, 6));
    CHECK(h.api.get_pm25() == 40.0f);
    CHECK(std::string(h.api.get_air_quality()) == "medium");
  }
}

TEST_CASE("iq ble: hardware filter_state, biosafety, max_fan_speed and errors") {
  IqHarness h;
  auto st = state_payload(RX_STATE);

  // RX_STATE has filter_state=1 (b1.0), biosafety=0 (b1.4), max_fan_speed=6, errors=0
  h.receive(state_response(st, 1));
  CHECK(h.api.get_state().filter_state);
  CHECK_FALSE(h.api.get_biosafety());
  CHECK(h.api.get_state().max_fan_speed == 6);
  CHECK(h.api.get_state().errors == 0);

  // filter_state comes directly from hardware flag b1.0 regardless of filter_time
  st.filter_state = false;
  st.biosafety = true;
  st.filter_time = 10 * 24 * 3600;
  st.errors = 0x00000005;
  st.max_fan_speed = 0;
  h.receive(state_response(st, 2));
  CHECK_FALSE(h.api.get_state().filter_state);
  CHECK(h.api.get_biosafety());
  CHECK(h.api.get_state().filter_time_left == 10 * 24 * 3600);
  CHECK(h.api.get_state().errors == 5);
  // max_fan_speed 0 falls back to traits_.max_fan_speed
  CHECK(h.api.get_state().max_fan_speed == 6);

  // live post-reset state payload from Tion IQ 200 (FW 0001)
  const auto live_post_reset = test::from_hex(
      "8f 14 06 01 00 00 80 00 00 e4 94 08 04 a9 1d 43 03 ff 4d ed 00 ff 4d ed 00 50 1e 00 00 00 00");
  REQUIRE(live_post_reset.size() == sizeof(tioniq_state_t));
  tioniq_state_t reset_st;
  std::memcpy(&reset_st, live_post_reset.data(), sizeof(reset_st));
  h.receive(state_response(reset_st, 75));
  CHECK_FALSE(h.api.get_state().filter_state);
  CHECK(h.api.get_biosafety());
  CHECK(h.api.get_state().max_fan_speed == 6);
  CHECK(h.api.get_state().filter_time_left == 15551999);
  const uint32_t filter_time_2 = reset_st.filter_time_2;
  const uint16_t unknown25_26 = reset_st.unknown25_26;
  CHECK(filter_time_2 == 15551999);
  CHECK(unknown25_26 == 7760);
  CHECK(h.api.get_state().errors == 0);
  // live_post_reset has power_state=true and pm_value=0x8000, so previous valid pm25 from RX_STATE is held
  CHECK(h.api.get_pm25() == 334.0f);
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
  const auto night_id = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id;
  CHECK(night_id == 1620072193);
  CHECK(test::to_bytes(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data) ==
        test::from_hex(TX_SET3_PAYLOAD));

  // The capture skips command IDs between writes. Replay its payloads with the IDs sent by this API.
  h.receive(state_response(state_payload(RX_SET3_ACK), night_id));
  CHECK(h.notified == 3);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive(state_response(state_payload(RX_SET3_CONFIRM), night_id));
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
  const auto standby_id = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id;
  CHECK(standby_id == night_id + 1);
  CHECK(test::to_bytes(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data) ==
        test::from_hex(TX_STANDBY_PAYLOAD));

  h.receive(state_response(state_payload(RX_STANDBY_ACK), standby_id));
  CHECK(h.api.get_state().power_state);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive(state_response(state_payload(RX_STANDBY_CONFIRM), standby_id));
  CHECK(h.notified == 5);
  CHECK_FALSE(h.api.get_state().power_state);
  CHECK(h.api.get_state().get_fan_speed() == 0);
  // standby reports fan speed 0, the last known speed is kept
  CHECK(h.api.get_state().fan_speed == 1);
  CHECK(std::isnan(h.api.get_pm25()));
  CHECK(h.api.get_voc() == 0.0f);
  CHECK_FALSE(h.api.is_busy());
}

TEST_CASE("iq ble: state set ctor initializes reserved bits") {
  static_assert(!std::is_default_constructible_v<tioniq_state_set_t>);
  static_assert(std::is_standard_layout_v<tioniq_state_set_t>);
  static_assert(std::is_trivially_copyable_v<tioniq_state_set_t>);
  static_assert(sizeof(tioniq_state_set_t) == 8);

  alignas(tioniq_state_set_t) uint8_t buf[sizeof(tioniq_state_set_t)];
  std::memset(buf, 0xFF, sizeof(buf));

  TionState state{};
  state.power_state = true;
  state.sound_state = false;
  state.auto_state = true;
  state.fan_speed = 0;

  const auto *st = new (buf) tioniq_state_set_t(state, 2, true, true, true);
  CHECK(st->power_state);
  CHECK_FALSE(st->sound_state);
  CHECK(st->led_state == 2);
  CHECK(st->lock_state);
  CHECK(st->unused0_5_6 == 0);
  CHECK(st->unknown0_7);
  CHECK_FALSE(st->factory_reset);
  CHECK_FALSE(st->error_reset);
  CHECK_FALSE(st->filter_reset);
  CHECK(st->ma_connected);
  CHECK(st->ma_auto);
  CHECK_FALSE(st->set_timer);
  CHECK(st->unused1_6_7 == 0);
  CHECK(st->fan_speed == 1);
  CHECK(st->timer == 0);
  for (auto r : st->reserved) {
    CHECK(r == 0);
  }
  CHECK(buf[0] == 0x99);
  CHECK(buf[1] == 0x18);
  CHECK(buf[2] == 0x01);
  for (size_t i = 3; i < sizeof(buf); i++) {
    CHECK(buf[i] == 0x00);
  }
}

TEST_CASE("iq ble: copies unknown0_7 and ma_connected") {
  IqHarness h;
  auto st = state_payload(RX_STATE);

  for (bool u07 : {false, true}) {
    for (bool ma : {false, true}) {
      st.unknown0_7 = u07;
      st.ma_connected = ma;
      h.receive(state_response(st, 10));
      TionStateCall call(&h.api);
      call.set_fan_speed(3);
      call.perform();
      const auto frames = h.take_frames();
      REQUIRE(frames.size() == 1);
      const auto &req = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>();
      CHECK(req.data.unknown0_7 == u07);
      CHECK(req.data.ma_connected == ma);
      CHECK_FALSE(req.data.filter_reset);
      CHECK_FALSE(req.data.factory_reset);
      CHECK_FALSE(req.data.error_reset);
      // return to idle
      h.receive(state_response(st, req.cmd_id));
      h.run_deferred();
      h.take_packets();
      h.receive(state_response(st, req.cmd_id));
      REQUIRE_FALSE(h.api.is_busy());
    }
  }
}

TEST_CASE("iq ble: reset filter") {
  SUBCASE("ignored before initialization") {
    IqHarness h;
    h.api.reset_filter();
    CHECK(h.take_frames().empty());
    CHECK_FALSE(h.api.is_busy());
  }

  SUBCASE("sends filter_reset and confirms") {
    IqBench b;
    auto &h = b.h;
    REQUIRE(h.api.get_state().filter_state);
    REQUIRE_FALSE(h.api.get_biosafety());

    b.dev.st.ma_connected = true;
    h.api.request_state();
    b.dev.complete(h);

    h.api.reset_filter();
    const auto frames = h.frames();
    REQUIRE(frames.size() == 1);
    const auto &req = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>();
    CHECK(req.data.filter_reset);
    CHECK_FALSE(req.data.factory_reset);
    CHECK_FALSE(req.data.error_reset);
    CHECK(req.data.unknown0_7);
    CHECK(req.data.ma_connected);
    CHECK(h.api.is_busy());

    b.dev.complete(h);
    CHECK_FALSE(h.api.get_state().filter_state);
    CHECK(h.api.get_biosafety());
    CHECK(h.api.get_state().filter_time_left == 180 * 24 * 3600);
  }

  SUBCASE("postponed while busy and flushed before pending changes") {
    IqBench b;
    auto &h = b.h;
    const auto applied = b.dev.applied;

    {
      TionStateCall call(&h.api);
      call.set_fan_speed(2);
      call.perform();
    }
    REQUIRE(h.api.is_busy());

    h.api.reset_filter();
    {
      TionStateCall call(&h.api);
      call.set_fan_speed(4);
      call.perform();
    }

    // first command: fan 2
    REQUIRE(b.dev.process(h) == 1);
    REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
    REQUIRE(b.dev.process(h) == 1);
    CHECK(h.api.get_state().fan_speed == 2);

    // second command: postponed reset_filter
    auto frames = h.frames();
    REQUIRE(frames.size() == 1);
    CHECK(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data.filter_reset);
    b.dev.complete(h);

    // third command: pending fan 4
    CHECK(b.dev.applied == applied + 3);
    CHECK_FALSE(h.api.get_state().filter_state);
    CHECK(h.api.get_biosafety());
    CHECK(h.api.get_state().fan_speed == 4);
  }

  SUBCASE("dropped on command timeout") {
    IqHarness h;
    IqHarness::Deferred timer{};
    bool has_timer = false;
    h.api.set_command_timeout(3000);
    h.api.set_defer([&](uint32_t timeout, std::function<void()> &&fn) {
      timer = {timeout, std::move(fn)};
      has_timer = true;
    });

    h.receive_frame(RX_STATE);
    TionStateCall call(&h.api);
    call.set_fan_speed(3);
    call.perform();
    h.take_packets();
    h.api.reset_filter();

    REQUIRE(has_timer);
    has_timer = false;
    timer.fn();
    CHECK_FALSE(h.api.is_busy());

    // subsequent state update must not flush dropped filter reset
    h.receive_frame(RX_STATE);
    CHECK(h.take_frames().empty());
  }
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

TEST_CASE("iq ble: only a matching cmd_id can replace a lost ACK or confirm a write") {
  IqHarness h;
  h.receive_frame(RX_STATE);
  TionStateCall call(&h.api);
  call.set_fan_speed(3);
  call.perform();
  h.take_packets();

  // A stale poll cannot acknowledge the new command.
  h.receive_frame(RX_STATE);
  CHECK(h.notified == 1);
  CHECK(h.deferred.empty());
  CHECK(h.api.is_busy());

  // A later poll with the new cmd_id can replace the missing ACK.
  h.receive_frame(RX_SET1_CONFIRM);
  CHECK(h.notified == 1);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  // Neither an old response nor a different client's command can finish the pending write.
  h.receive_frame(RX_STATE);
  h.receive_frame(RX_STATE2);
  CHECK(h.notified == 1);
  CHECK(h.api.is_busy());
  h.receive_frame(RX_SET1_CONFIRM);
  CHECK(h.notified == 2);
  CHECK_FALSE(h.api.is_busy());
  CHECK(h.api.get_state().fan_speed == 3);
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

TEST_CASE("iq ble: power-only cycle restores native auto on FW 0001") {
  // Live IQ 200 frames. Both SET packets carry ma_auto=0. Only the confirmed ON state restores it.
  IqHarness h;
  h.receive_frame("2f 00 3a 5e 31 32 01 00 00 00 01 00 00 00 8f 14 06 01 00 00 80 00 00 26 f5 0b 04 58 5b "
                  "46 03 52 10 ea 00 52 10 ea 00 fe 1a 00 00 00 00 d2 62");
  REQUIRE(h.api.get_state().power_state);
  REQUIRE(h.api.get_state().auto_state);

  TionStateCall off(&h.api);
  off.set_power_state(false);
  off.perform();
  const char *const tx_off = "18 00 3a ad 30 32 01 00 00 00 02 00 00 00 8e 00 01 00 00 00 00 00 6f 2f";
  CHECK(h.take_packets() == packets_hex(ble_packets(tx_off)));
  h.receive_frame("2f 00 3a 9a 31 32 01 00 00 00 02 00 00 00 8f 14 06 01 00 00 80 00 00 26 f5 0b 04 58 5b "
                  "46 03 52 10 ea 00 52 10 ea 00 fe 1a 00 00 00 00 f7 e5");
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive_frame("2f 00 3a 29 31 32 01 00 00 00 02 00 00 00 82 10 06 00 00 00 80 00 00 26 f5 0b 04 58 5b "
                  "46 03 52 10 ea 00 52 10 ea 00 fe 1a 00 00 00 00 db fa");
  REQUIRE_FALSE(h.api.get_state().power_state);
  REQUIRE_FALSE(h.api.get_state().auto_state);

  TionStateCall on(&h.api);
  on.set_power_state(true);
  on.perform();
  const char *const tx_on = "18 00 3a ad 30 32 01 00 00 00 03 00 00 00 83 00 01 00 00 00 00 00 3a 3e";
  CHECK(h.take_packets() == packets_hex(ble_packets(tx_on)));
  h.receive_frame("2f 00 3a 65 31 32 01 00 00 00 03 00 00 00 82 10 06 00 00 00 80 00 00 26 f5 0b 04 58 5b "
                  "46 03 52 10 ea 00 52 10 ea 00 fe 1a 00 00 00 00 53 0c");
  CHECK_FALSE(h.api.get_state().auto_state);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::CONFIRM_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive_frame("2f 00 3a f4 31 32 01 00 00 00 03 00 00 00 8f 14 06 01 00 00 80 00 00 27 f5 0b 04 58 5b "
                  "46 03 52 10 ea 00 52 10 ea 00 fe 1a 00 00 00 00 c6 15");
  CHECK(h.api.get_state().power_state);
  CHECK(h.api.get_state().auto_state);
  CHECK_FALSE(h.api.is_busy());
  CHECK(h.notified == 3);
  CHECK(h.take_packets().empty());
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

TEST_CASE("iq ble: failed wake does not loop") {
  IqHarness h;
  h.receive_frame(RX_STANDBY_CONFIRM);
  REQUIRE_FALSE(h.api.get_state().power_state);

  {
    TionStateCall call(&h.api);
    call.set_power_state(true);
    call.set_fan_speed(3);
    call.perform();
  }
  auto frames = h.take_frames();
  REQUIRE(frames.size() == 1);
  CHECK(frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().data.power_state);
  CHECK(h.api.is_busy());

  // A stale response must not start the second step of the wake sequence.
  h.receive_frame(RX_STANDBY_CONFIRM);
  CHECK(h.deferred.empty());
  CHECK(h.api.is_busy());

  // ACK arrives, then a matching confirmation shows the device remained powered off.
  const auto wake_id = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id;
  const auto still_off = state_response(state_payload(RX_STANDBY_CONFIRM), wake_id);
  h.receive(still_off);
  REQUIRE(h.run_deferred() == std::vector<uint32_t>{TionIqApi::WAKE_DELAY});
  CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
  h.receive(still_off);

  CHECK_FALSE(h.api.is_busy());
  CHECK(h.take_frames().empty());
  CHECK(h.deferred.empty());

  // subsequent calls work normally
  {
    TionStateCall call(&h.api);
    call.set_power_state(true);
    call.perform();
  }
  CHECK(h.take_frames().size() == 1);
}

TEST_CASE("iq ble: command timeout resets busy state") {
  IqHarness h;
  IqHarness::Deferred timer{};
  bool has_timer = false;
  h.api.set_command_timeout(3000);
  h.api.set_defer([&](uint32_t timeout, std::function<void()> &&fn) {
    timer = {timeout, std::move(fn)};
    has_timer = true;
  });
  auto fire_timer = [&]() {
    REQUIRE(has_timer);
    has_timer = false;
    auto fn = std::move(timer.fn);
    fn();
  };

  SUBCASE("lost ACK in WAIT_ACK") {
    h.receive_frame(RX_STATE);
    TionStateCall call(&h.api);
    call.set_fan_speed(3);
    call.perform();
    REQUIRE(h.api.is_busy());
    CHECK(has_timer);
    CHECK(timer.timeout == 3000);
    const auto frames = h.take_frames();
    REQUIRE(frames.size() == 1);
    const auto id = frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id;
    // An unrelated cmd_id must not change the timeout or the ID of the next write.
    h.receive_frame(RX_STATE2);
    REQUIRE(timer.timeout == 3000);

    fire_timer();
    CHECK_FALSE(h.api.is_busy());
    CHECK_FALSE(has_timer);

    TionStateCall next(&h.api);
    next.set_fan_speed(4);
    next.perform();
    const auto next_frames = h.take_frames();
    REQUIRE(next_frames.size() == 1);
    CHECK(next_frames[0].as<tioniq_raw_frame_t<tioniq_state_set_t>>().cmd_id == id + 1);
  }

  SUBCASE("lost ACK in WAKE drops pending") {
    h.receive_frame(RX_STANDBY_CONFIRM);
    TionStateCall call(&h.api);
    call.set_power_state(true);
    call.set_fan_speed(3);
    call.perform();
    REQUIRE(h.api.is_busy());
    CHECK(has_timer);
    CHECK(timer.timeout == 3000);
    h.take_packets();

    fire_timer();
    CHECK_FALSE(h.api.is_busy());

    // an unrelated state update must not flush dropped pending changes
    h.receive_frame(RX_STATE);
    CHECK(h.take_frames().empty());

    TionStateCall next(&h.api);
    next.set_fan_speed(4);
    next.perform();
    CHECK(h.take_frames().size() == 1);
  }

  SUBCASE("lost confirm in WAIT_CONFIRM") {
    h.receive_frame(RX_STATE);
    TionStateCall call(&h.api);
    call.set_fan_speed(3);
    call.perform();
    h.take_packets();

    h.receive_frame(RX_SET1_ACK);
    CHECK(has_timer);
    CHECK(timer.timeout == TionIqApi::CONFIRM_DELAY);

    fire_timer();
    CHECK(h.take_packets() == test::hex(TX_STATE_REQ));
    CHECK(has_timer);
    CHECK(timer.timeout == 3000);

    fire_timer();
    CHECK_FALSE(h.api.is_busy());

    TionStateCall next(&h.api);
    next.set_fan_speed(4);
    next.perform();
    CHECK(h.take_frames().size() == 1);
  }

  SUBCASE("stale timeout does not cancel next command") {
    h.receive_frame(RX_STATE);
    TionStateCall call1(&h.api);
    call1.set_fan_speed(3);
    call1.perform();
    h.take_packets();
    REQUIRE(has_timer);
    auto stale_fn = timer.fn;

    h.receive_frame(RX_SET1_ACK);
    fire_timer();
    h.take_packets();
    h.receive_frame(RX_SET1_CONFIRM);
    REQUIRE_FALSE(h.api.is_busy());

    TionStateCall call2(&h.api);
    call2.set_fan_speed(4);
    call2.perform();
    REQUIRE(h.api.is_busy());

    stale_fn();
    CHECK(h.api.is_busy());
  }
}
