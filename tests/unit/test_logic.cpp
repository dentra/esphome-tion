// Common TionApiBase logic: presets, boost, auto mode. Uses 4S over UART as a carrier.
#include <algorithm>
#include <cstdarg>
#include <cstring>

#include "harness.h"

#include "tion-api-3s.h"
#include "tion-api-4s.h"
#include "tion-api-lt.h"
#include "tion-api-o2.h"
#include "tion-api-uart-4s.h"

using dentra::tion::AutoPIProfile;
using dentra::tion::Tion3sApi;
using dentra::tion::Tion4sUartProtocol;
using dentra::tion::TionApiBase;
using dentra::tion::TionGatePosition;
using dentra::tion::TionLtApi;
using dentra::tion::TionStateCall;
using dentra::tion_4s::tion4s_raw_frame_t;
using dentra::tion_4s::tion4s_state_set_t;
using dentra::tion_4s::tion4s_state_t;
using dentra::tion_4s::Tion4sApi;
using dentra::tion_o2::TionO2Api;

using namespace dentra::tion_4s;

namespace {

/// Simulates 4S breezer: answers polls and applies state set requests.
class Breezer4s {
 public:
  test::UartHarness<Tion4sApi, Tion4sUartProtocol> h;
  tion4s_state_t st{};

  Breezer4s() {
    test::FakeClock::set(1000);
    st.power_state = true;
    st.heater_mode = tion4s_state_t::HEATER_MODE_FANONLY;
    st.gate_position = tion4s_state_t::GATE_POSITION_OUTDOOR;
    st.target_temperature = 16;
    st.fan_speed = 2;
    st.max_fan_speed = 6;
    st.counters.work_time = 1000;
    this->respond(1);
  }

  Tion4sApi &api() { return this->h.api; }
  // enable_boost(bool) is hidden in Tion4sApi
  TionApiBase &base() { return this->h.api; }

  /// Sends current breezer state as a response with request_id.
  void respond(uint32_t request_id) {
    this->h.receive(test::encode_uart<Tion4sUartProtocol>(FRAME_TYPE_STATE_RSP,
                                                           tion4s_raw_frame_t<tion4s_state_t>{request_id, this->st}));
  }

  /// Takes pending state set request from api, does not apply it.
  test::Frame take_set() {
    const auto frames = test::decode_uart<Tion4sUartProtocol>(this->h.tx);
    this->h.tx.clear();
    for (auto &&f : frames) {
      if (f.type == FRAME_TYPE_STATE_SET) {
        return f;
      }
    }
    FAIL("no state set request");
    return {};
  }

  /// Applies state set request and answers it.
  void apply(const tion4s_raw_frame_t<tion4s_state_set_t> &req) {
    this->st.power_state = req.data.power_state;
    this->st.heater_mode = req.data.heater_mode;
    this->st.gate_position = req.data.gate_position;
    this->st.target_temperature = req.data.target_temperature;
    this->st.fan_speed = req.data.fan_speed;
    // 4s reports auto state as ma_connected
    this->st.ma_connected = req.data.ma_connected;
    this->respond(req.request_id);
  }

  /// Applies all pending requests.
  void process() {
    while (!this->h.tx.empty()) {
      const auto frames = test::decode_uart<Tion4sUartProtocol>(this->h.tx);
      this->h.tx.clear();
      for (auto &&f : frames) {
        if (f.type == FRAME_TYPE_STATE_SET) {
          this->apply(f.as<tion4s_raw_frame_t<tion4s_state_set_t>>());
        } else if (f.type == FRAME_TYPE_STATE_REQ) {
          this->respond(1);
        }
      }
    }
  }

  void work(uint32_t seconds) { this->st.counters.work_time += seconds; }

  void call(std::function<void(TionStateCall &)> &&fn) {
    TionStateCall call(&this->api());
    fn(call);
    call.perform();
  }
};

/// Настраивает программный авто-режим и включает его.
void enable_auto(Breezer4s &b) {
  b.api().set_auto_setpoint(700);
  b.api().set_auto_min_fan_speed(1);
  b.api().set_auto_max_fan_speed(4);
  REQUIRE(b.api().auto_is_valid());
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();
  REQUIRE(b.api().get_state().auto_state);
}

/// Выключает бризер вручную из авто-режима.
void manual_power_off(Breezer4s &b) {
  b.call([](auto &c) { c.set_power_state(false); });
  b.process();
  REQUIRE_FALSE(b.api().get_state().auto_state);
}

}  // namespace

TEST_CASE("presets: activate and modify") {
  Breezer4s b;
  b.api().add_preset("home", TionApiBase::PresetData{.target_temperature = 20,
                                                     .heater_state = 1,
                                                     .power_state = 1,
                                                     .fan_speed = 3,
                                                     .gate_position = TionGatePosition::NONE});

  b.call([&](auto &c) { b.api().enable_preset("home", &c); });
  b.process();

  CHECK(b.st.fan_speed == 3);
  CHECK(b.st.target_temperature == 20);
  CHECK(static_cast<int>(b.st.heater_mode) == tion4s_state_t::HEATER_MODE_HEATING);
  CHECK(strcasecmp(b.api().get_active_preset_name(), "home") == 0);

  // manual change resets active preset
  b.call([](auto &c) { c.set_fan_speed(4); });
  b.process();
  CHECK(strcasecmp(b.api().get_active_preset_name(), "none") == 0);
}

TEST_CASE("boost: runs for configured time and restores state") {
  Breezer4s b;
  b.api().set_boost_time(60);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 6);

  b.work(30);
  b.respond(1);
  CHECK(b.api().is_boost_running());
  CHECK(b.api().get_boost_time_left() == 30);

  b.work(31);
  b.respond(1);
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 2);
}

TEST_CASE("boost: user speed change cancels boost") {
  Breezer4s b;
  b.api().set_boost_time(60);
  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  REQUIRE(b.api().is_boost_running());

  b.call([](auto &c) { c.set_fan_speed(3); });
  b.process();

  CHECK_FALSE(b.api().is_boost_running());
}

// bugs.txt: boost sometimes does not start, fan stays at 6 forever (manual) or auto max speed (auto).
// A poll response sent by the breezer before it applied boost arrives after boost was enabled.
TEST_CASE("boost: stale poll response does not cancel boost") {
  Breezer4s b;
  b.api().set_boost_time(60);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  const auto boost_frame = b.take_set();
  const auto &boost_req = boost_frame.as<tion4s_raw_frame_t<tion4s_state_set_t>>();
  REQUIRE(boost_req.data.fan_speed == 6);

  // poll response with old speed arrives before the boost request is applied
  b.respond(1);
  b.process();
  // breezer applies boost request
  b.apply(boost_req);
  b.process();

  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 6);
}

TEST_CASE("boost: stale poll response in auto mode does not cancel boost") {
  Breezer4s b;
  b.api().set_auto_setpoint(700);
  b.api().set_auto_min_fan_speed(1);
  b.api().set_auto_max_fan_speed(4);
  b.api().set_boost_time(60);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();
  REQUIRE(b.api().get_state().auto_state);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  const auto boost_frame = b.take_set();
  const auto &boost_req = boost_frame.as<tion4s_raw_frame_t<tion4s_state_set_t>>();

  b.respond(1);
  b.process();
  b.apply(boost_req);
  b.process();
  // co2 is high, auto mode must not interfere with boost
  b.call([&](auto &c) { b.api().auto_update(1400, &c); });
  b.process();

  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 6);
}

TEST_CASE("boost: unconfirmed boost falls back to user action after confirm timeout") {
  Breezer4s b;
  b.api().set_boost_time(60);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  // breezer ignores boost request
  b.take_set();
  b.respond(1);
  CHECK(b.api().is_boost_running());

  test::FakeClock::advance(TION_BOOST_CONFIRM_TIMEOUT);
  b.respond(1);
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 2);
}

TEST_CASE("boost: power off by remote before confirmation is kept") {
  Breezer4s b;
  b.api().set_boost_time(60);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.take_set();
  // user turns breezer off with remote before boost was applied
  b.st.power_state = false;
  b.respond(1);
  CHECK(b.api().is_boost_running());

  test::FakeClock::advance(TION_BOOST_CONFIRM_TIMEOUT);
  b.respond(1);
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  CHECK_FALSE(static_cast<bool>(b.st.power_state));
}

TEST_CASE("boost: preset with custom fan speed") {
  Breezer4s b;
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = 4,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  b.api().set_boost_time(60);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  CHECK(b.st.fan_speed == 4);
  CHECK(b.api().is_boost_running());

  test::FakeClock::advance(TION_BOOST_CONFIRM_TIMEOUT);
  b.work(30);
  b.respond(1);
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 4);

  b.work(31);
  b.respond(1);
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 2);
}

TEST_CASE("boost: fan speed setter") {
  Breezer4s b;
  CHECK(b.api().get_boost_fan_speed() == 6);

  b.api().set_boost_fan_speed(3);
  CHECK(b.api().get_boost_fan_speed() == 3);

  // out of range values are ignored
  b.api().set_boost_fan_speed(0);
  b.api().set_boost_fan_speed(7);
  CHECK(b.api().get_boost_fan_speed() == 3);

  b.api().set_boost_time(60);
  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 3);
}

TEST_CASE("boost: fan speed is limited by breezer max fan speed") {
  Breezer4s b;
  b.st.max_fan_speed = 5;
  b.respond(1);
  b.api().set_boost_fan_speed(6);
  b.api().set_boost_time(60);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  CHECK(b.st.fan_speed == 5);

  // boost is confirmed by the breezer and keeps running
  test::FakeClock::advance(TION_BOOST_CONFIRM_TIMEOUT);
  b.work(30);
  b.respond(1);
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 5);
}

TEST_CASE("boost: fan speed from preset is the initial value") {
  Breezer4s b;
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = 4,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  CHECK(b.api().get_boost_fan_speed() == 4);
}

TEST_CASE("boost: fan speed change while running applies next time") {
  Breezer4s b;
  b.api().set_boost_time(60);
  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  REQUIRE(b.api().is_boost_running());
  REQUIRE(b.st.fan_speed == 6);

  b.api().set_boost_fan_speed(4);
  test::FakeClock::advance(TION_BOOST_CONFIRM_TIMEOUT);
  b.work(30);
  b.respond(1);
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 6);

  b.work(31);
  b.respond(1);
  b.process();
  REQUIRE_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 2);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 4);
}

TEST_CASE("boost: canceled boost preset does not become active later") {
  Breezer4s b;
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});

  b.call([&](auto &c) { b.api().enable_preset("boost", &c); });
  // breezer ignores boost request
  b.take_set();
  test::FakeClock::advance(TION_BOOST_CONFIRM_TIMEOUT);
  b.respond(1);
  b.process();
  REQUIRE_FALSE(b.api().is_boost_running());

  // user sets max speed manually
  b.call([](auto &c) { c.set_fan_speed(6); });
  b.process();
  CHECK(strcasecmp(b.api().get_active_preset_name(), "none") == 0);
}

TEST_CASE("presets: boost preset is defined by name") {
  Breezer4s b;
  b.api().add_preset("Boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  b.api().set_boost_time(60);

  // climate passes standard preset name in upper case
  b.call([&](auto &c) { b.api().enable_preset("BOOST", &c); });
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 6);

  b.call([&](auto &c) { b.api().enable_preset("none", &c); });
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 2);
}

TEST_CASE("presets: deprecated work_time still makes boost preset") {
  Breezer4s b;
  b.api().add_preset("turbo", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = 5,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 600});

  b.call([&](auto &c) { b.api().enable_preset("turbo", &c); });
  b.process();
  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 5);
  // duration is not taken from work_time
  CHECK(b.api().get_boost_time() == TION_BOOST_TIME);
  CHECK(b.api().get_boost_time_left() == TION_BOOST_TIME);
}

TEST_CASE("presets: only boost preset makes presets available") {
  Breezer4s b;
  CHECK_FALSE(b.api().has_presets());
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  CHECK(b.api().has_presets());
  const auto presets = b.api().get_presets();
  REQUIRE(presets.size() == 2);
  CHECK(strcasecmp(presets[1], "boost") == 0);
}

TEST_CASE("presets: second boost preset fully overrides first") {
  Breezer4s b;
  b.api().add_preset("turbo", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = 4,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 600});
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = 20,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});

  b.call([&](auto &c) { b.api().enable_preset("boost", &c); });
  b.process();
  CHECK(b.api().is_boost_running());
  // fan speed is not inherited from "turbo"
  CHECK(b.st.fan_speed == 6);
  CHECK(b.st.target_temperature == 20);
}

TEST_CASE("presets: log shows only defined parameters") {
  std::vector<std::string> logs;
  dentra::tion::set_logger([&logs](int, const char *, int, const char *format, va_list args) {
    char buf[256];
    vsnprintf(buf, sizeof(buf), format, args);
    logs.emplace_back(buf);
  });
  Breezer4s b;
  logs.clear();
  b.api().add_preset("mixed", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::MIXED,
                                                      .auto_state = 0,
                                                      .work_time = 0});
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = 20,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  b.api().add_preset("full", TionApiBase::PresetData{.target_temperature = 25,
                                                     .heater_state = 0,
                                                     .power_state = 0,
                                                     .fan_speed = 6,
                                                     .gate_position = TionGatePosition::OUTDOOR,
                                                     .auto_state = 0,
                                                     .work_time = 0});
  dentra::tion::set_logger(nullptr);
  CHECK(std::count(logs.begin(), logs.end(), "Setup preset 'mixed': power=on, gate=mixed, auto=off") == 1);
  CHECK(std::count(logs.begin(), logs.end(), "Update boost preset 'boost': temp=20") == 1);
  CHECK(std::count(logs.begin(), logs.end(),
                   "Setup preset 'full': power=off, heat=off, fan=6, temp=25, gate=outdoor, auto=off") == 1);
}

TEST_CASE("presets: boost log ignores power, gate and auto") {
  std::vector<std::string> logs;
  dentra::tion::set_logger([&logs](int, const char *, int, const char *format, va_list args) {
    char buf[256];
    vsnprintf(buf, sizeof(buf), format, args);
    logs.emplace_back(buf);
  });
  Breezer4s b;
  logs.clear();
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = 25,
                                                      .heater_state = 1,
                                                      .power_state = 1,
                                                      .fan_speed = 6,
                                                      .gate_position = TionGatePosition::OUTDOOR,
                                                      .auto_state = 0,
                                                      .work_time = 0});
  dentra::tion::set_logger(nullptr);
  CHECK(std::count(logs.begin(), logs.end(), "Update boost preset 'boost': heat=on, fan=6, temp=25") == 1);
}

TEST_CASE("presets: other presets are not boost") {
  Breezer4s b;
  b.api().add_preset("max", TionApiBase::PresetData{.target_temperature = -1,
                                                    .heater_state = -1,
                                                    .power_state = 1,
                                                    .fan_speed = 6,
                                                    .gate_position = TionGatePosition::NONE,
                                                    .auto_state = -1,
                                                    .work_time = 0});

  b.call([&](auto &c) { b.api().enable_preset("max", &c); });
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 6);
}

TEST_CASE("auto: settings change does not notify state before it is received") {
  test::UartHarness<Tion4sApi, Tion4sUartProtocol> h;
  int notified = 0;
  h.api.set_on_state([&](const dentra::tion::TionState &, uint32_t) { notified++; });

  h.api.set_auto_setpoint(700);
  h.api.set_auto_min_fan_speed(1);
  h.api.set_auto_max_fan_speed(4);
  CHECK(notified == 0);
}

TEST_CASE("auto: settings change notifies state after it is received") {
  Breezer4s b;
  int notified = 0;
  b.api().set_on_state([&](const dentra::tion::TionState &, uint32_t) { notified++; });

  b.api().set_auto_setpoint(700);
  CHECK(notified == 1);
}

TEST_CASE("presets: none cancels boost preset waiting for confirmation") {
  Breezer4s b;
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  b.api().set_boost_time(60);

  b.call([&](auto &c) { b.api().enable_preset("boost", &c); });
  // breezer did not apply boost yet
  b.take_set();
  REQUIRE(b.api().is_boost_running());

  b.call([&](auto &c) { b.api().enable_preset("none", &c); });
  b.process();

  CHECK_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 2);
}

TEST_CASE("presets: regular preset cancels running boost") {
  Breezer4s b;
  b.api().set_boost_time(60);
  b.api().add_preset("eco", TionApiBase::PresetData{.target_temperature = 15,
                                                    .heater_state = 0,
                                                    .power_state = 1,
                                                    .fan_speed = -1,
                                                    .gate_position = TionGatePosition::NONE,
                                                    .auto_state = -1,
                                                    .work_time = 0});
  // heater on before boost
  b.call([](auto &c) {
    c.set_heater_state(true);
    c.set_target_temperature(20);
  });
  b.process();
  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  REQUIRE(b.api().is_boost_running());

  b.call([&](auto &c) { b.api().enable_preset("eco", &c); });
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  // speed is restored from before boost, preset params are applied
  CHECK(b.st.fan_speed == 2);
  CHECK(b.st.target_temperature == 15);
  CHECK(static_cast<int>(b.st.heater_mode) == tion4s_state_t::HEATER_MODE_FANONLY);

  // boost time is over, nothing is restored over the preset
  b.work(61);
  b.respond(1);
  b.process();
  CHECK(b.st.target_temperature == 15);
  CHECK(strcasecmp(b.api().get_active_preset_name(), "eco") == 0);
}

TEST_CASE("boost: preset with lower speed starts at max speed") {
  Breezer4s b;
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = 4,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  b.api().set_boost_time(60);
  b.call([](auto &c) { c.set_fan_speed(6); });
  b.process();

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();

  CHECK(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 4);
}

TEST_CASE("boost: not started when already at boost speed") {
  Breezer4s b;
  b.api().set_boost_time(60);
  b.call([](auto &c) { c.set_fan_speed(6); });
  b.process();

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();

  CHECK_FALSE(b.api().is_boost_running());
}

TEST_CASE("presets: boost preset is not active when boost did not start") {
  Breezer4s b;
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  b.api().set_boost_time(60);
  b.call([](auto &c) { c.set_fan_speed(6); });
  b.process();

  b.call([&](auto &c) { b.api().enable_preset("boost", &c); });
  b.process();
  REQUIRE_FALSE(b.api().is_boost_running());
  CHECK(strcasecmp(b.api().get_active_preset_name(), "none") == 0);

  b.respond(1);
  b.process();
  CHECK(strcasecmp(b.api().get_active_preset_name(), "none") == 0);
}

TEST_CASE("presets: boost preset is active while boost is running") {
  Breezer4s b;
  b.api().add_preset("boost", TionApiBase::PresetData{.target_temperature = -1,
                                                      .heater_state = -1,
                                                      .power_state = 1,
                                                      .fan_speed = -1,
                                                      .gate_position = TionGatePosition::NONE,
                                                      .auto_state = -1,
                                                      .work_time = 0});
  b.api().set_boost_time(60);

  // boost started not by preset
  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  REQUIRE(b.api().is_boost_running());
  CHECK(strcasecmp(b.api().get_active_preset_name(), "boost") == 0);

  b.work(61);
  b.respond(1);
  b.process();
  REQUIRE_FALSE(b.api().is_boost_running());
  CHECK(strcasecmp(b.api().get_active_preset_name(), "none") == 0);
}

TEST_CASE("boost: confirm timeout is configurable") {
  Breezer4s b;
  b.api().set_boost_time(60);
  b.api().set_boost_confirm_timeout(3000);

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  // breezer ignores boost request
  b.take_set();
  test::FakeClock::advance(2999);
  b.respond(1);
  CHECK(b.api().is_boost_running());

  test::FakeClock::advance(1);
  b.respond(1);
  b.process();
  CHECK_FALSE(b.api().is_boost_running());
  CHECK(b.st.fan_speed == 2);
}

TEST_CASE("auto: fan speed follows co2 within limits") {
  Breezer4s b;
  b.api().set_auto_setpoint(700);
  b.api().set_auto_min_fan_speed(1);
  b.api().set_auto_max_fan_speed(4);
  REQUIRE(b.api().auto_is_valid());

  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();
  REQUIRE(b.api().get_state().auto_state);

  for (int i = 0; i < 20; i++) {
    b.call([&](auto &c) { b.api().auto_update(1400, &c); });
    b.process();
  }
  CHECK(b.st.fan_speed == 4);

  for (int i = 0; i < 50; i++) {
    b.call([&](auto &c) { b.api().auto_update(450, &c); });
    b.process();
  }
  CHECK(b.st.fan_speed == 1);
}

TEST_CASE("auto: boost has priority") {
  Breezer4s b;
  b.api().set_auto_setpoint(700);
  b.api().set_auto_min_fan_speed(1);
  b.api().set_auto_max_fan_speed(4);
  b.api().set_boost_time(60);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();

  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  REQUIRE(b.api().is_boost_running());

  b.call([&](auto &c) { CHECK_FALSE(b.api().auto_update(1400, &c)); });
  b.process();
  CHECK(b.st.fan_speed == 6);
  // auto mode stays enabled during boost
  CHECK(b.api().get_state().auto_state);
}

TEST_CASE("preset: from_state initializes all bytes") {
  dentra::tion::TionState st{};
  st.power_state = true;
  st.heater_state = false;
  st.fan_speed = 3;
  st.target_temperature = 20;
  st.gate_position = dentra::tion::TionGatePosition::OUTDOOR;
  st.auto_state = true;
  st.work_time = 12345;

  dentra::tion::TionApiBase::PresetData a;
  dentra::tion::TionApiBase::PresetData b;
  std::memset(&a, 0xAA, sizeof(a));
  std::memset(&b, 0x55, sizeof(b));

  a.from_state(st);
  b.from_state(st);

  CHECK(a.work_time == 0);
  CHECK(std::memcmp(&a, &b, sizeof(a)) == 0);
}

TEST_CASE("auto: restored after manual power off and on") {
  Breezer4s b;
  enable_auto(b);
  manual_power_off(b);
  CHECK_FALSE(!!b.st.power_state);
  CHECK_FALSE(!!b.st.ma_connected);

  b.call([](auto &c) { c.set_power_state(true); });
  b.process();
  CHECK(!!b.st.power_state);
  CHECK(b.api().get_state().auto_state);
  CHECK(!!b.st.ma_connected);
}

TEST_CASE("auto: not restored when power on has explicit fan speed") {
  Breezer4s b;
  enable_auto(b);
  manual_power_off(b);

  b.call([](auto &c) {
    c.set_power_state(true);
    c.set_fan_speed(3);
  });
  b.process();
  CHECK(!!b.st.power_state);
  CHECK(b.st.fan_speed == 3);
  CHECK_FALSE(b.api().get_state().auto_state);
  CHECK_FALSE(!!b.st.ma_connected);
}

TEST_CASE("auto: not restored after explicit auto off while power is off") {
  Breezer4s b;
  enable_auto(b);
  manual_power_off(b);
  b.call([](auto &c) { c.set_auto_state(false); });
  b.process();

  b.call([](auto &c) { c.set_power_state(true); });
  b.process();
  CHECK(!!b.st.power_state);
  CHECK_FALSE(b.api().get_state().auto_state);
  CHECK_FALSE(!!b.st.ma_connected);
}

TEST_CASE("auto: restored after other commands while power is off") {
  Breezer4s b;
  enable_auto(b);
  manual_power_off(b);
  b.call([](auto &c) { c.set_target_temperature(20); });
  b.process();

  b.call([](auto &c) { c.set_power_state(true); });
  b.process();
  CHECK(!!b.st.power_state);
  CHECK(b.st.target_temperature == 20);
  CHECK(b.api().get_state().auto_state);
  CHECK(!!b.st.ma_connected);
}

TEST_CASE("auto: not restored after auto was disabled before power off") {
  Breezer4s b;
  enable_auto(b);
  b.call([](auto &c) { c.set_auto_state(false); });
  b.process();
  manual_power_off(b);

  b.call([](auto &c) { c.set_power_state(true); });
  b.process();
  CHECK(!!b.st.power_state);
  CHECK_FALSE(b.api().get_state().auto_state);
  CHECK_FALSE(!!b.st.ma_connected);
}

TEST_CASE("auto: not restored after power on not from firmware") {
  Breezer4s b;
  enable_auto(b);
  manual_power_off(b);

  // внешнее включение на числовой скорости
  b.st.power_state = true;
  b.st.ma_connected = false;
  b.st.fan_speed = 3;
  b.respond(1);
  b.process();

  b.call([](auto &c) { c.set_power_state(false); });
  b.process();
  b.call([](auto &c) { c.set_power_state(true); });
  b.process();
  CHECK(!!b.st.power_state);
  CHECK_FALSE(b.api().get_state().auto_state);
  CHECK_FALSE(!!b.st.ma_connected);
}

TEST_CASE("auto: restored when another command arrives before power off response") {
  Breezer4s b;
  enable_auto(b);

  b.call([](auto &c) { c.set_power_state(false); });
  const auto off = b.take_set();
  // еще одна команда до ответа бризера
  b.call([](auto &c) { c.set_target_temperature(20); });
  b.take_set();

  b.apply(off.as<tion4s_raw_frame_t<tion4s_state_set_t>>());
  b.call([](auto &c) { c.set_power_state(true); });
  b.process();
  CHECK(!!b.st.power_state);
  CHECK(b.api().get_state().auto_state);
  CHECK(!!b.st.ma_connected);
}

TEST_CASE("auto: deadband linear bleed keeps speed 1 above setpoint and drops to 0 at setpoint") {
  Breezer4s b;
  b.api().set_auto_pi_data(0.22f, 7.0f, 20);
  b.api().set_auto_setpoint(800);
  b.api().set_auto_min_fan_speed(0);
  b.api().set_auto_max_fan_speed(5);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();

  // Staying off at 0: 810 ppm does not turn on prematurely below 7.0 m3/h threshold
  b.call([](auto &c) {
    c.set_fan_speed(0);
    c.set_auto_state(true);
  });
  b.process();
  REQUIRE(b.api().get_state().auto_state);
  REQUIRE(b.api().get_state().get_fan_speed() == 0);
  test::FakeClock::advance(15000);
  b.call([&](auto &c) { b.api().auto_update(810, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 0);

  for (int i = 0; i < 20; i++) {
    test::FakeClock::advance(15000);
    b.call([&](auto &c) { b.api().auto_update(950, &c); });
    b.process();
  }
  REQUIRE(b.api().get_state().get_fan_speed() >= 2);

  // Inside deadband above setpoint (810 > 800): drops to speed 1, must not shut off to 0
  for (int i = 0; i < 100; i++) {
    test::FakeClock::advance(15000);
    b.call([&](auto &c) { b.api().auto_update(810, &c); });
    b.process();
  }
  CHECK(b.api().get_state().get_fan_speed() == 1);

  // Reaching setpoint (800 <= 800): shuts off cleanly to 0
  test::FakeClock::advance(15000);
  b.call([&](auto &c) { b.api().auto_update(800, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 0);
}

TEST_CASE("auto: PI state resets after auto off/on, boost, and CO2 sensor gap > 600s") {
  Breezer4s b;
  b.api().set_auto_pi_data(0.22f, 7.0f, 20);
  b.api().set_auto_setpoint(800);
  b.api().set_auto_min_fan_speed(0);
  b.api().set_auto_max_fan_speed(5);
  b.api().set_boost_time(60);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();

  auto accumulate_high = [&]() {
    for (int i = 0; i < 20; i++) {
      test::FakeClock::advance(15000);
      b.call([&](auto &c) { b.api().auto_update(950, &c); });
      b.process();
    }
    REQUIRE(b.api().get_state().get_fan_speed() >= 2);
  };

  // 1) Pause via auto off -> on
  accumulate_high();
  b.call([](auto &c) { c.set_auto_state(false); });
  b.process();
  test::FakeClock::advance(3600000);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();
  test::FakeClock::advance(15000);
  b.call([&](auto &c) { b.api().auto_update(810, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 1);
  test::FakeClock::advance(15000);
  b.call([&](auto &c) { b.api().auto_update(800, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 0);

  // 2) Pause via boost
  accumulate_high();
  b.call([&](auto &c) { b.base().enable_boost(true, &c); });
  b.process();
  REQUIRE(b.api().is_boost_running());
  b.work(61);
  b.respond(1);
  b.process();
  REQUIRE_FALSE(b.api().is_boost_running());
  test::FakeClock::advance(15000);
  b.call([&](auto &c) { b.api().auto_update(810, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 1);
  test::FakeClock::advance(15000);
  b.call([&](auto &c) { b.api().auto_update(800, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 0);

  // 3) Sensor gap > 600s resets stale integral while preserving subsequent dt
  accumulate_high();
  test::FakeClock::advance(601000);
  b.call([&](auto &c) { b.api().auto_update(810, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 1);
  test::FakeClock::advance(15000);
  b.call([&](auto &c) { b.api().auto_update(800, &c); });
  b.process();
  CHECK(b.api().get_state().get_fan_speed() == 0);

  // Ensure next steps after gap reset still integrate normally (150s at 950 -> >33.75 m3/h on 4S)
  for (int i = 0; i < 10; i++) {
    test::FakeClock::advance(15000);
    b.call([&](auto &c) { b.api().auto_update(950, &c); });
    b.process();
  }
  CHECK(b.api().get_state().get_fan_speed() >= 2);
}

TEST_CASE("auto: invalid PI samples interrupt integration without hiding a long gap") {
  test::FakeClock::set(1000);
  dentra::tion::auto_co2::PIController pi(0.22f, 12.0f, 15, 0.0f, 100.0f);
  pi.update(800, 915);
  test::FakeClock::advance(60000);
  pi.update(800, 915);
  REQUIRE(pi.get_ib() == doctest::Approx(-100.0f));
  pi.set_max(NAN);
  test::FakeClock::advance(170000);
  CHECK(pi.update(800, 915) == 0.0f);
  CHECK(pi.get_ib() == doctest::Approx(-100.0f));
  SUBCASE("short interruption preserves integral and resumes on the next interval") {
    pi.set_max(100.0f);
    test::FakeClock::advance(10000);
    pi.update(800, 915);
    CHECK(pi.get_ib() == doctest::Approx(-100.0f));
    test::FakeClock::advance(10000);
    pi.update(800, 915);
    CHECK(pi.get_ib() == doctest::Approx(-100.0f - 100.0f / 6.0f));
  }
  SUBCASE("over 600 seconds since last valid sample resets stale integral") {
    test::FakeClock::advance(440000);
    CHECK(pi.update(800, 915) == 0.0f);
    pi.set_max(100.0f);
    test::FakeClock::advance(10000);
    CHECK(pi.update(800, 915) == doctest::Approx(22.0f));
    CHECK(pi.get_ib() == 0.0f);
  }
}

TEST_CASE("auto: PI returns to the minimum airflow baseline after negative demand") {
  test::FakeClock::set(1000);
  dentra::tion::auto_co2::PIController pi(0.25f, 12.0f, 15, 20.0f, 100.0f);
  pi.update(800, 915);
  test::FakeClock::advance(60000);
  pi.update(800, 915);
  REQUIRE(pi.get_ib() < 0.0f);
  test::FakeClock::advance(10000);
  CHECK(pi.update(800, 685) == doctest::Approx(20.0f));
  CHECK(pi.get_ib() == doctest::Approx(-960.0f));
}

TEST_CASE("auto: negative db is clamped to 0") {
  dentra::tion::auto_co2::PIController pi(0.22f, 7.0f, -20, 0.0f, 90.0f);
  CHECK(pi.update(800, 800) == doctest::Approx(0.0f));
  CHECK(pi.update(800, 815) > 0.0f);
  pi.reset(0.22f, 7.0f, -15);
  CHECK(pi.update(800, 800) == doctest::Approx(0.0f));
  CHECK(pi.update(800, 810) > 0.0f);
}

TEST_CASE("auto v1.5.0: Model v2.2 exact params across 3S, Lite, 4S, O2 and volumes") {
  // 3S nursery: 43 m3, sp=760, min=1 -> 0.172 / 16.0 / 5
  Tion3sApi api3s;
  api3s.set_auto_setpoint(760);
  api3s.set_auto_min_fan_speed(1);
  api3s.set_auto_max_fan_speed(5);
  api3s.set_auto_room_volume(43);
  CHECK(api3s.get_auto_pi_profile() == AutoPIProfile::AUTO);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.172f).epsilon(0.001f));
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(16.0f).epsilon(0.05f));
  CHECK(api3s.get_auto_pi_db() == 5);

  // Small (15 m3) and large (120 m3) rooms on 3S at sp=780
  api3s.set_auto_setpoint(780);
  api3s.set_auto_room_volume(15);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.118f).epsilon(0.001f));
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(16.0f).epsilon(0.05f));
  api3s.set_auto_room_volume(120);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.243f).epsilon(0.001f));
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(16.0f).epsilon(0.05f));

  // Room volume clamping [10..150]
  api3s.set_auto_room_volume(3);
  CHECK(api3s.get_auto_room_volume() == 10);
  api3s.set_auto_room_volume(500);
  CHECK(api3s.get_auto_room_volume() == 150);

  // min_fan_speed = 0 boosts kp via f_min0 and reduces ti by 0.80
  api3s.set_auto_room_volume(43);
  api3s.set_auto_min_fan_speed(0);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.216f).epsilon(0.001f));
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(12.8f).epsilon(0.05f));
  CHECK(api3s.get_auto_pi_db() == 5);

  // Lite master bedroom: 40 m3, sp=750, min=1 -> 0.155 / 20.9 / 5
  TionLtApi apilt;
  apilt.set_auto_setpoint(750);
  apilt.set_auto_min_fan_speed(1);
  apilt.set_auto_max_fan_speed(5);
  apilt.set_auto_room_volume(40);
  CHECK(apilt.get_auto_pi_kp() == doctest::Approx(0.155f).epsilon(0.001f));
  CHECK(apilt.get_auto_pi_ti() == doctest::Approx(20.9f).epsilon(0.05f));
  CHECK(apilt.get_auto_pi_db() == 5);

  // 4S: 43 m3, sp=780, min=1 -> 0.158 / 17.0 / 5
  Tion4sApi api4s;
  api4s.set_auto_setpoint(780);
  api4s.set_auto_min_fan_speed(1);
  api4s.set_auto_max_fan_speed(6);
  api4s.set_auto_room_volume(43);
  CHECK(api4s.get_auto_pi_kp() == doctest::Approx(0.158f).epsilon(0.001f));
  CHECK(api4s.get_auto_pi_ti() == doctest::Approx(17.0f).epsilon(0.05f));
  CHECK(api4s.get_auto_pi_db() == 5);

  // O2: 43 m3, sp=780, min=1 -> 0.124 / 12.9 / 5
  TionO2Api apio2;
  apio2.set_auto_setpoint(780);
  apio2.set_auto_min_fan_speed(1);
  apio2.set_auto_max_fan_speed(4);
  apio2.set_auto_room_volume(43);
  CHECK(apio2.get_auto_pi_kp() == doctest::Approx(0.124f).epsilon(0.001f));
  CHECK(apio2.get_auto_pi_ti() == doctest::Approx(12.9f).epsilon(0.05f));
  CHECK(apio2.get_auto_pi_db() == 5);
}

TEST_CASE("auto v1.5.0: Invariant #1 - max_fan_speed change never alters kp/ti/db or wipes warm integral") {
  Breezer4s b;
  b.api().set_auto_room_volume(43);
  b.api().set_auto_setpoint(780);
  b.api().set_auto_min_fan_speed(1);
  b.api().set_auto_max_fan_speed(5);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();

  const float kp_day = b.api().get_auto_pi_kp();
  const float ti_day = b.api().get_auto_pi_ti();
  const int db_day = b.api().get_auto_pi_db();

  // Warm up integral to ~52 m3/h (between Q[2]=45 and Q[4]=75)
  for (int i = 0; i < 60; i++) {
    test::FakeClock::advance(15000);
    b.call([&](auto &c) { b.api().auto_update(950, &c); });
    b.process();
  }
  const float ib_before = b.api().get_auto_pi_ib();
  const float vi_before = -kp_day * (ib_before / ti_day);
  REQUIRE(vi_before > 48.0f);
  REQUIRE(vi_before < 75.0f);

  // Night schedule lowers max_fan_speed 5 -> 4: kp/ti/db and ib_ stay unchanged
  b.api().set_auto_max_fan_speed(4);
  CHECK(b.api().get_auto_pi_kp() == doctest::Approx(kp_day));
  CHECK(b.api().get_auto_pi_ti() == doctest::Approx(ti_day));
  CHECK(b.api().get_auto_pi_db() == db_day);
  CHECK(b.api().get_auto_pi_ib() == doctest::Approx(ib_before));

  // Lowering max_fan_speed to 2 (Q[2]=45): kp/ti/db still unchanged, v_I softly clamped to <= 45 (not wiped to 30)
  b.api().set_auto_max_fan_speed(2);
  CHECK(b.api().get_auto_pi_kp() == doctest::Approx(kp_day));
  CHECK(b.api().get_auto_pi_ti() == doctest::Approx(ti_day));
  CHECK(b.api().get_auto_pi_db() == db_day);
  const float vi_clamped = -kp_day * (b.api().get_auto_pi_ib() / ti_day);
  CHECK(vi_clamped == doctest::Approx(std::min(vi_before, 45.0f)).epsilon(0.01f));
}

TEST_CASE("auto v1.5.0: Invariant #2 - Bumpless Transfer preserves v_I and dt across volume, profile, setpoint") {
  Breezer4s b;
  b.api().set_auto_room_volume(43);
  b.api().set_auto_setpoint(760);
  b.api().set_auto_min_fan_speed(1);
  b.api().set_auto_max_fan_speed(5);
  b.api().set_auto_pi_custom_data(0.22f, 22.0f, 7);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();

  // Warm up integral
  for (int i = 0; i < 40; i++) {
    test::FakeClock::advance(15000);
    b.call([&](auto &c) { b.api().auto_update(920, &c); });
    b.process();
  }
  auto calc_vi = [&]() {
    return -b.api().get_auto_pi_kp() * (b.api().get_auto_pi_ib() / b.api().get_auto_pi_ti());
  };
  const float vi_0 = calc_vi();
  REQUIRE(vi_0 > 40.0f);

  // 1) Change Auto Room Volume: 43 -> 25 -> 90
  const float kp_0 = b.api().get_auto_pi_kp();
  const float ib_0 = b.api().get_auto_pi_ib();
  b.api().set_auto_room_volume(25);
  CHECK(b.api().get_auto_pi_kp() < kp_0);
  CHECK(calc_vi() == doctest::Approx(vi_0).epsilon(0.001f));
  CHECK(b.api().get_auto_pi_ib() == doctest::Approx(ib_0 * (kp_0 / b.api().get_auto_pi_kp())).epsilon(0.001f));

  b.api().set_auto_room_volume(90);
  CHECK(b.api().get_auto_pi_kp() > kp_0);
  CHECK(calc_vi() == doctest::Approx(vi_0).epsilon(0.001f));

  // 2) Switch Auto -> Custom -> Auto (both kp and ti change)
  b.api().set_auto_pi_profile(AutoPIProfile::CUSTOM);
  CHECK(b.api().get_auto_pi_kp() == doctest::Approx(0.22f));
  CHECK(b.api().get_auto_pi_ti() == doctest::Approx(22.0f));
  CHECK(b.api().get_auto_pi_db() == 7);
  CHECK(calc_vi() == doctest::Approx(vi_0).epsilon(0.001f));

  b.api().set_auto_pi_profile(AutoPIProfile::AUTO);
  CHECK(calc_vi() == doctest::Approx(vi_0).epsilon(0.001f));

  // 3) Change setpoint online: 760 -> 820
  b.api().set_auto_setpoint(820);
  CHECK(calc_vi() == doctest::Approx(vi_0).epsilon(0.001f));

  // 4) Next tick integrates normally (last_time_ was NOT reset to 0)
  const float ib_before_tick = b.api().get_auto_pi_ib();
  test::FakeClock::advance(30000);
  b.call([&](auto &c) { b.api().auto_update(880, &c); });
  b.process();
  CHECK(b.api().get_auto_pi_ib() < ib_before_tick);
}

TEST_CASE("auto v1.5.0: custom productivity validation, ultra-narrow cap, and 0.58*Qmax s_cap boundary") {
  Tion3sApi api3s;
  api3s.set_auto_setpoint(780);
  api3s.set_auto_min_fan_speed(1);
  api3s.set_auto_max_fan_speed(5);
  api3s.set_auto_room_volume(43);

  // Reject invalid tables (wrong length, zero first, non-increasing, step < 2 m3/h)
  const uint8_t wrong_len[] = {20, 30, 45, 60};
  const uint8_t zero_first[] = {0, 30, 45, 60, 75, 100};
  const uint8_t non_mono[] = {20, 30, 30, 60, 75, 100};
  const uint8_t step_one[] = {28, 29, 45, 62, 71, 109};
  CHECK_FALSE(api3s.set_auto_prod(nullptr, 6));
  CHECK_FALSE(api3s.set_auto_prod(wrong_len, 4));
  CHECK_FALSE(api3s.set_auto_prod(zero_first, 6));
  CHECK_FALSE(api3s.set_auto_prod(non_mono, 6));
  CHECK_FALSE(api3s.set_auto_prod(step_one, 6));

  // Boundary test for s_cap threshold (0.58 * Qmax = 63.22 for Qmax = 109):
  // Q[3]=62 (< 63.22) -> s_cap=4 (v_up=64.25, dv=36.25 -> kp=0.170 at sp=780)
  const uint8_t prod_below[] = {28, 45, 62, 71, 89, 109};
  REQUIRE(api3s.set_auto_prod(prod_below, 6));
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.170f).epsilon(0.001f));

  // Q[3]=64 (>= 63.22) -> s_cap=3 (v_up=45 + 0.25*19 = 49.75, dv=21.75 -> kp=0.102 at sp=780)
  const uint8_t prod_above[] = {28, 45, 64, 71, 89, 109};
  REQUIRE(api3s.set_auto_prod(prod_above, 6));
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.102f).epsilon(0.001f));

  // Ultra-narrow step (dQ_12 = 2): kp capped by max(0.06*2, 0.10) = 0.12, ti clamped at 24.0 (no div-by-zero)
  const uint8_t prod_narrow[] = {18, 20, 40, 60, 80, 100};
  REQUIRE(api3s.set_auto_prod(prod_narrow, 6));
  CHECK(api3s.get_auto_pi_kp() <= 0.1201f);
  CHECK(api3s.get_auto_pi_kp() >= 0.08f);
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(24.0f));

  // O2 expects exactly 4 values
  TionO2Api apio2;
  apio2.set_auto_min_fan_speed(1);
  apio2.set_auto_max_fan_speed(4);
  const uint8_t o2_bad[] = {30, 50, 70, 90, 110, 130};
  const uint8_t o2_ok[] = {35, 60, 78, 130};
  CHECK_FALSE(apio2.set_auto_prod(o2_bad, 6));
  REQUIRE(apio2.set_auto_prod(o2_ok, 4));
  CHECK(apio2.get_auto_pi_kp() >= 0.08f);
  CHECK(apio2.get_auto_pi_ti() == doctest::Approx(13.2f).epsilon(0.05f));
}

TEST_CASE("auto v1.5.0: set_auto_pi_custom_data preserves Auto profile; set_auto_pi_data forces Custom") {
  Tion3sApi api3s;
  api3s.set_auto_setpoint(760);
  api3s.set_auto_min_fan_speed(1);
  api3s.set_auto_max_fan_speed(5);
  api3s.set_auto_room_volume(43);

  api3s.set_auto_pi_custom_data(0.20f, 25.0f, 7);
  CHECK(api3s.get_auto_pi_profile() == AutoPIProfile::AUTO);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.172f).epsilon(0.001f));

  api3s.set_auto_pi_profile(AutoPIProfile::CUSTOM);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.20f));
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(25.0f));
  CHECK(api3s.get_auto_pi_db() == 7);

  // Switching back to Auto restores Model v2.2
  api3s.set_auto_pi_profile(AutoPIProfile::AUTO);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.172f).epsilon(0.001f));

  // Legacy set_auto_pi_data forces Custom and stays Custom across volume/setpoint changes
  api3s.set_auto_pi_data(0.18f, 16.0f, 8);
  CHECK(api3s.get_auto_pi_profile() == AutoPIProfile::CUSTOM);
  api3s.set_auto_room_volume(20);
  api3s.set_auto_setpoint(850);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(0.18f));
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(16.0f));
  CHECK(api3s.get_auto_pi_db() == 8);
}

TEST_CASE("auto v1.5.0: repeated max_fan_speed write is a no-op and min_fan_speed 1->0 discharges cleanly") {
  Breezer4s b;
  b.api().set_auto_room_volume(43);
  b.api().set_auto_setpoint(780);
  b.api().set_auto_min_fan_speed(1);
  b.api().set_auto_max_fan_speed(5);
  b.call([](auto &c) { c.set_auto_state(true); });
  b.process();

  // Warm up integral into speed 2..3
  for (int i = 0; i < 30; i++) {
    test::FakeClock::advance(15000);
    b.call([&](auto &c) { b.api().auto_update(880, &c); });
    b.process();
  }
  const float ib_warm = b.api().get_auto_pi_ib();
  const uint8_t spd_warm = b.api().get_state().get_fan_speed();
  REQUIRE(spd_warm >= 2);

  // Repeated max_fan_speed 5 -> 5 must not reset ib_ or change fan speed
  b.api().set_auto_max_fan_speed(5);
  CHECK(b.api().get_auto_pi_ib() == doctest::Approx(ib_warm));
  CHECK(b.api().get_state().get_fan_speed() == spd_warm);

  // Transition min_fan_speed 1 -> 0 while warm: preserves v_I bumplessly and discharges cleanly to 0 at setpoint
  const float vi_before = -b.api().get_auto_pi_kp() * (ib_warm / b.api().get_auto_pi_ti());
  b.api().set_auto_min_fan_speed(0);
  const float vi_after = -b.api().get_auto_pi_kp() * (b.api().get_auto_pi_ib() / b.api().get_auto_pi_ti());
  CHECK(vi_after == doctest::Approx(vi_before).epsilon(0.01f));

  // Inside deadband at setpoint (780 ppm): linear bleed + exponential decay brings speed down to 0
  for (int i = 0; i < 200; i++) {
    test::FakeClock::advance(15000);
    b.call([&](auto &c) { b.api().auto_update(780, &c); });
    b.process();
  }
  CHECK(b.api().get_state().get_fan_speed() == 0);
}

TEST_CASE("auto v1.5.0: Tion3sApi Invariants #1 and #2 (max_fan_speed and Bumpless Transfer)") {
  Tion3sApi api3s;
  api3s.set_auto_room_volume(43);
  api3s.set_auto_setpoint(760);
  api3s.set_auto_min_fan_speed(1);
  api3s.set_auto_max_fan_speed(5);
  const float kp_init = api3s.get_auto_pi_kp();
  const float ti_init = api3s.get_auto_pi_ti();
  CHECK(kp_init == doctest::Approx(0.172f).epsilon(0.001f));
  CHECK(ti_init == doctest::Approx(16.0f).epsilon(0.05f));

  // Invariant #1: night ceiling 5 -> 4 -> 2 never changes kp/ti/db
  api3s.set_auto_max_fan_speed(4);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(kp_init));
  CHECK(api3s.get_auto_pi_ti() == doctest::Approx(ti_init));
  CHECK(api3s.get_auto_pi_db() == 5);
  api3s.set_auto_max_fan_speed(2);
  CHECK(api3s.get_auto_pi_kp() == doctest::Approx(kp_init));

  // Invariant #2: changing room volume preserves v_I = -kp * ib / ti
  auto vi = [&]() { return -api3s.get_auto_pi_kp() * (api3s.get_auto_pi_ib() / api3s.get_auto_pi_ti()); };
  const float vi_0 = vi();
  CHECK(vi_0 == doctest::Approx(28.0f).epsilon(0.01f));
  api3s.set_auto_room_volume(20);
  CHECK(api3s.get_auto_pi_kp() < kp_init);
  CHECK(vi() == doctest::Approx(vi_0).epsilon(0.01f));
  api3s.set_auto_room_volume(80);
  CHECK(api3s.get_auto_pi_kp() > kp_init);
  CHECK(vi() == doctest::Approx(vi_0).epsilon(0.01f));
}

TEST_CASE("3S PI: low CO2 samples drive the configured minimum and preserve Auto") {
  struct Auto3s : Tion3sApi {
    explicit Auto3s(uint8_t minimum) {
      this->set_auto_setpoint(750);
      this->set_auto_min_fan_speed(minimum);
      this->set_auto_max_fan_speed(5);
      this->set_auto_room_volume(43);
      this->state_.auto_state = true;
      this->state_.power_state = true;
      this->state_.fan_speed = minimum == 2 ? 3 : 2;
    }
    void sample(uint16_t ppm) {
      TionStateCall call(this);
      if (this->auto_update(ppm, &call)) {
        this->state_ = this->make_write_state_(&call);
      }
    }
  };

  for (uint8_t minimum : {0, 1, 2}) {
    CAPTURE(minimum);
    test::FakeClock::set(1000);
    Auto3s api(minimum);
    api.sample(0);
    api.sample(5001);
    REQUIRE(api.get_state().get_fan_speed() > minimum);
    for (int i = 0; i < 65; ++i) {
      test::FakeClock::advance(10000);
      api.sample(i % 2 ? 399 : 200);
    }
    CHECK(api.get_state().get_fan_speed() == minimum);
    CHECK(api.get_state().auto_state);
    test::FakeClock::advance(10000);
    api.sample(1000);
    CHECK(api.get_state().get_fan_speed() > minimum);
    CHECK(api.get_state().power_state);
  }

  Auto3s low(0), reference(0);
  for (auto *api : {&low, &reference}) {
    api->set_auto_setpoint(410);
    api->set_auto_pi_data(0.2f, 10.0f, 5);
    api->sample(510);
  }
  test::FakeClock::advance(60000);
  low.sample(510);
  reference.sample(510);
  const float before = low.get_auto_pi_ib();
  test::FakeClock::advance(60000);
  low.sample(200);
  reference.sample(400);
  CHECK(low.get_auto_pi_ib() == doctest::Approx(before + 5.0f));
  CHECK(low.get_auto_pi_ib() == doctest::Approx(reference.get_auto_pi_ib()));

  Auto3s custom(1);
  int calls = 0;
  custom.set_auto_update_func([&](uint16_t) { ++calls; return 1; });
  custom.sample(200);
  CHECK(calls == 0);
  custom.sample(400);
  CHECK(calls == 1);
}
