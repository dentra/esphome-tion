#pragma once

#include <cmath>
#include <type_traits>

#include "esphome/core/version.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "../tion-api/tion-api.h"
#ifdef TION_ENABLE_IQ
#include "../tion-api/tion-api-iq.h"
#endif
#include "tion_component.h"

namespace esphome {
namespace tion {
namespace property_controller {

using dentra::tion::TionState;
using dentra::tion::TionTraits;
using dentra::tion::TionGatePosition;
using dentra::tion::TionStateCall;

#ifdef TION_ENABLE_IQ
namespace iq {
// Вызывается только для компонента с traits().is_iq, проверяется в is_supported сущностей.
inline dentra::tion_iq::TionIqApi *api(TionApiComponent *c) {
  return static_cast<dentra::tion_iq::TionIqApi *>(c->api());
}
inline bool is_supported(TionApiComponent *c) { return c->traits().is_iq; }
}  // namespace iq
#endif

template<typename C> class Controller {
  constexpr static const auto *TAG = "tion_properties";

  class Checker {
    constexpr static auto TAC = static_cast<TionApiComponent *>(nullptr);
    constexpr static auto TSC = static_cast<TionStateCall *>(nullptr);

    template<typename T>
    auto test_is_supported(TionApiComponent *c)
        -> std::enable_if_t<sizeof(decltype(T::is_supported(c)) *) != 0, std::true_type>;
    template<typename T> std::false_type test_is_supported(...);

    template<typename T>
    auto test_api_only_set(TionApiComponent *c)
        -> std::enable_if_t<sizeof(decltype(T::set(c, std::declval<const std::string &>())) *) != 0, std::true_type>;
    template<typename T> std::false_type test_api_only_set(...);

    template<typename T, typename V>
    auto test_api_state_set(TionApiComponent *c, TionStateCall *call, V v)
        -> std::enable_if_t<sizeof(decltype(T::set(c, call, v)) *) != 0, std::true_type>;
    template<typename T> std::false_type test_api_state_set(...);

    template<typename T>
    auto test_state_set(TionStateCall *call)
        -> std::enable_if_t<sizeof(decltype(T::set(call, 0)) *) != 0, std::true_type>;
    template<typename T> std::false_type test_state_set(...);

    template<typename T>
    auto test_api_get(TionApiComponent *c) -> std::enable_if_t<sizeof(decltype(T::get(c)) *) != 0, std::true_type>;
    template<typename T> std::false_type test_api_get(...);

    template<typename T>
    auto test_api_state_get(TionApiComponent *c)
        -> std::enable_if_t<sizeof(decltype(T::get(c, {})) *) != 0, std::true_type>;
    template<typename T> std::false_type test_api_state_get(...);

    template<typename T>
    auto test_icon_get(TionApiComponent *c)
        -> std::enable_if_t<sizeof(decltype(T::get_icon(c)) *) != 0, std::true_type>;
    template<typename T> std::false_type test_icon_get(...);

   public:
    constexpr bool has_is_supported() { return decltype(test_is_supported<C>(TAC))::value; }

    constexpr bool has_api_state_get() { return decltype(test_api_state_get<C>(TAC))::value; }
    constexpr bool has_api_get() { return decltype(test_api_get<C>(TAC))::value; }

    constexpr bool has_api_only_set() { return decltype(test_api_only_set<C>(TAC))::value; }
    template<typename V> constexpr bool has_api_state_set(V v) {
      return decltype(test_api_state_set<C>(TAC, TSC, v))::value;
    }
    constexpr bool has_api_state_set() { return has_api_state_set(0); }
    constexpr bool has_state_set() { return decltype(test_state_set<C>(TSC))::value; }
    constexpr bool has_api_set() { return !has_state_set() && !has_api_state_set(); }

    constexpr bool has_icon_get() { return decltype(test_icon_get<C>(TAC))::value; }
  };

 public:
  static constexpr Checker checker() { return Checker{}; }

  template<typename T> static bool is_supported(T *component [[maybe_unused]]) {
    if constexpr (checker().has_is_supported()) {
      if (!C::is_supported(component->get_parent())) {
        mark_unsupported(component);
        return false;
      }
    }
    return true;
  }

  template<typename T> static void mark_unsupported_entity(T *entity) {
    report_unsupported(entity);
    // esphome 2026.3.0 and up does not support directly set icons
    // entity->set_icon("mdi:help");
    entity->ext_set_internal(true);
  }

  template<typename T> static void mark_unsupported(T *component) {
    mark_unsupported_entity(component);
    // не mark_failed(): ограничение модели не ошибка, не нужен [E] и STATUS_LED_ERROR.
    // loop() у сущностей нет, LOOP_DONE ставится только здесь.
    component->disable_loop();
  }

  template<typename T> static bool is_unsupported(const T *component) { return component->is_idle(); }

  template<typename T> static void report_unsupported(T *component) {
    ESP_LOGW(TAG, "Unsupported %s", component->get_name().c_str());
  }

  template<typename T> static bool publish_state(T *component, const TionState *state) {
    // на данный момент (EH-2024.5/HA-2024.6), данные об изменении иконки не обновляются в рантайме
    // if constexpr (checker().has_icon_get()) {
    //   component->set_icon(C::get_icon(component->get_parent()));
    // }

    if constexpr (checker().has_api_get()) {
      // здесь обработчик не зависит от статуса
      auto st = C::get(component->get_parent());
      if (component->get_parent()->get_force_update() || !component->has_state() ||
          !is_same_state_(st, component->state)) {
        component->publish_state(st);
      }
      return true;
    } else {
      if (state == nullptr) {
        // пустой state означает, ошибку получения состояния
        return false;
      }
      if constexpr (checker().has_api_state_get()) {
        auto st = C::get(component->get_parent(), *state);
        if (component->get_parent()->get_force_update() || !component->has_state() ||
            !is_same_state_(st, component->state)) {
          component->publish_state(st);
        }
      } else {
        auto st = C::get(*state);
        if (component->get_parent()->get_force_update() || !component->has_state() ||
            !is_same_state_(st, component->state)) {
          component->publish_state(st);
        }
      }
      return true;
    }
  }

 protected:
  // NAN != NAN, поэтому без этой проверки NAN публиковался бы при каждом обновлении состояния
  template<typename V, typename S> static bool is_same_state_(const V &value, const S &state) {
    if constexpr (std::is_floating_point_v<V> && std::is_floating_point_v<S>) {
      if (std::isnan(value) && std::isnan(state)) {
        return true;
      }
    }
    return !(value != state);
  }

 public:
  template<typename T, typename V> static void control(T *component, V state) {
    if (is_unsupported(component)) {
      report_unsupported(component);
      return;
    }
    if constexpr (checker().has_state_set() || checker().has_api_state_set()) {
      auto *call = component->parent_->make_call();
      if constexpr (checker().has_api_state_set()) {
        C::set(component->parent_, call, state);
      } else {
        C::set(call, state);
      }
      call->perform();
    } else {
      C::set(component->parent_, state);
    }
  }
};

namespace binary_sensor {
struct Power {
  static const char *get_icon(TionApiComponent *c) { return c->state().power_state ? "mdi:power" : "mdi:power-off"; }

  static bool get(const TionState &state) { return state.power_state; }
};

struct Heater {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static const char *get_icon(TionApiComponent *c) {
    return c->state().heater_state ? "mdi:radiator" : "mdi:radiator-off";
  }

  static bool get(const TionState &state) { return state.heater_state; }
};

struct Sound {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_sound_state; }

  static const char *get_icon(TionApiComponent *c) {
    return c->state().sound_state ? "mdi:volume-high" : "mdi:volume-mute";
  }

  static bool get(const TionState &state) { return state.sound_state; }
};

struct Led {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_led_state; }

  static const char *get_icon(TionApiComponent *c) { return c->state().led_state ? "mdi:led-on" : "mdi:led-off"; }

  static bool get(const TionState &state) { return state.led_state; }
};

struct Auto {
  static bool get(const TionState &state) { return state.auto_state; }
};

struct Filter {
  static bool get(const TionState &state) { return state.filter_state; }
};

struct GateError {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static bool get(const TionState &state) { return state.gate_error_state; }
};

struct Gate {
  // O2 and Lite report gate state via gate_position without supports_gate_position_change
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static const char *get_icon(TionApiComponent *c) {
    if (c->traits().supports_gate_position_change_mixed && c->state().gate_position == TionGatePosition::MIXED) {
      return "mdi:valve";
    }
    return c->state().is_gate_open() ? "mdi:valve-open" : "mdi:valve-closed";
  }

  static bool get(const TionState &state) { return state.is_gate_open(); }
};

struct Heating {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static const char *get_icon(TionApiComponent *c) { return Heater::get_icon(c); }

  static bool get(TionApiComponent *c, const TionState &state) { return state.is_heating(c->traits()); }
};

struct Error {
  static bool get(const TionState &state) { return state.errors != 0; }
};

struct Boost {
  static bool get(TionApiComponent *c) { return c->api()->is_boost_running(); }
};

struct State {
  static bool get(TionApiComponent *c) { return !c->has_state(); }
};

#ifdef TION_ENABLE_IQ
struct Biosafety {
  static bool is_supported(TionApiComponent *c) { return iq::is_supported(c); }

  static bool get(TionApiComponent *c, const TionState & /*state*/) { return iq::api(c)->get_biosafety(); }
};
#endif

}  // namespace binary_sensor

namespace switch_ {
struct Power : public binary_sensor::Power {
  static void set(TionApiComponent *c, TionStateCall *call, bool state) { call->set_power_state(state); }
};

struct Heater : public binary_sensor::Heater {
  static void set(TionStateCall *call, bool state) { call->set_heater_state(state); }
};

struct Sound : public binary_sensor::Sound {
  static void set(TionStateCall *call, bool state) { call->set_sound_state(state); }
};

struct Led : public binary_sensor::Led {
  static void set(TionStateCall *call, bool state) { call->set_led_state(state); }
};

struct Auto : public binary_sensor::Auto {
  static void set(TionStateCall *call, bool state) { call->set_auto_state(state); }
};

struct Recirculation {
  static bool is_supported(TionApiComponent *c) {
    return c->traits().supports_gate_position_change || c->traits().supports_gate_position_change_mixed;
  }

  static const char *get_icon(TionApiComponent *c) { return binary_sensor::Gate::get_icon(c); }

  static bool get(const TionState &state) { return !binary_sensor::Gate::get(state); }
  static void set(TionStateCall *call, bool state) { call->set_gate_state(!state); }
};

struct Boost : public binary_sensor::Boost {
  static void set(TionApiComponent *c, bool state) { c->boost_enable(state); }
};

#ifdef TION_ENABLE_IQ
struct Lock {
  static bool is_supported(TionApiComponent *c) { return iq::is_supported(c); }

  static bool get(TionApiComponent *c, const TionState & /*state*/) { return iq::api(c)->get_lock_state(); }
  static void set(TionApiComponent *c, TionStateCall *call, bool state) { call->set_lock_state(state); }
};
#endif

}  // namespace switch_

namespace sensor {
struct FanSpeed {
  static const char *get_icon(TionApiComponent *c) {
    if (c->api()->is_boost_running()) {
      return "mdi:fan-clock";
    }
    if (c->state().auto_state) {
      return "mdi:fan-auto";
    }
    if (!c->state().power_state) {
      return "mdi:fan-off";
    }
    if (c->state().fan_speed == 1) {
      return "mdi:fan-speed-1";
    }
    if (c->state().fan_speed == 2) {
      return "mdi:fan-speed-2";
    }
    if (c->state().fan_speed == 3) {
      return "mdi:fan-speed-3";
    }
    return "mdi:fan";
  }

  static uint8_t get(const TionState &state) { return state.get_fan_speed(); }
};

struct MaxFanSpeed {
  static uint8_t get(const TionState &state) { return state.max_fan_speed; }
};

struct OutdoorTemperature {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static int8_t get(const TionState &state) { return state.outdoor_temperature; }
};

struct CurrentTemperature {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static int8_t get(const TionState &state) { return state.current_temperature; }
};

struct TargetTemperature {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static constexpr int8_t get(const TionState &state) { return state.target_temperature; }
};

struct Productivity {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static uint8_t get(const TionState &state) { return state.productivity; }
};

struct HeaterVar {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_heater_var; }

  static uint8_t get(const TionState &state) { return state.heater_var; }
};

struct HeaterPower {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static float get(TionApiComponent *c, const TionState &state) { return state.get_heater_power(c->traits()); }
};

struct WorkTime {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_work_time; }

  static uint32_t get(const TionState &state) { return state.work_time; }
};

struct WorkTimeDays {
  static bool is_supported(TionApiComponent *c) { return WorkTime::is_supported(c); }

  static uint32_t get(const TionState &state) { return WorkTime::get(state) / (24 * 3600); }
};

struct FilterTimeLeft {
  static const char *get_icon(TionApiComponent *c) {
    return binary_sensor::Filter::get(c->state()) ? "mdi:filter-remove" : "mdi:filter-check";
  }
  static uint32_t get(const TionState &state) { return state.filter_time_left; }
};

struct FilterTimeLeftDays {
  static const char *get_icon(TionApiComponent *c) { return FilterTimeLeft::get_icon(c); }
  static uint32_t get(const TionState &state) { return FilterTimeLeft::get(state) / (24 * 3600); }
};

struct FanTime {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_fan_time; }

  static uint32_t get(const TionState &state) { return state.fan_time; }
};

struct FanTimeDays {
  static bool is_supported(TionApiComponent *c) { return FanTime::is_supported(c); }

  static uint32_t get(const TionState &state) { return FanTime::get(state) / (24 * 3600); }
};

struct Airflow {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_airflow_counter; }

  static float get(const TionState &state) { return state.airflow_m3; }
};

struct AirflowCounter {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_airflow_counter; }

  static uint32_t get(const TionState &state) { return state.airflow_counter; }
};

struct PcbCtlTemperature {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_pcb_ctl_temperature; }

  static int8_t get(const TionState &state) { return state.pcb_ctl_temperature; }
};

struct PcbPwrTemperature {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_pcb_pwr_temperature; }

  static int8_t get(const TionState &state) { return state.pcb_pwr_temperature; }
};

struct BoostTimeLeft {
  static float get(TionApiComponent *c) { return c->api()->get_boost_time_left(); }
};

struct FanPower {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static float get(TionApiComponent *c, const TionState &state) {
    return c->traits().get_max_fan_power(state.power_state ? state.fan_speed : 0);
  }
};

struct Power {
  static bool is_supported(TionApiComponent *c) { return !c->traits().is_iq; }

  static float get(TionApiComponent *c, const TionState &state) {
    return (FanPower::get(c, state) + HeaterPower::get(c, state)) * 0.001;
  }
};

#ifdef TION_ENABLE_IQ
struct Pm25 {
  static bool is_supported(TionApiComponent *c) { return iq::is_supported(c); }

  static float get(TionApiComponent *c, const TionState & /*state*/) { return iq::api(c)->get_pm25(); }
};

struct Voc {
  static bool is_supported(TionApiComponent *c) { return iq::is_supported(c); }

  static float get(TionApiComponent *c, const TionState & /*state*/) { return iq::api(c)->get_voc(); }
};
#endif

}  // namespace sensor

namespace number {

struct FanSpeed : public sensor::FanSpeed {
  static void set(TionApiComponent *c, TionStateCall *call, uint8_t state) {
    if (c->traits().supports_kiv) {
      call->set_fan_speed(state);
      return;
    }

    if (state) {
      // get_fan_speed() возвращает 0 при выключенном питании; при нативном авто-режиме
      // выбор текущей скорости также должен отправить команду для выхода в ручной режим.
      if (state != c->state().get_fan_speed() || (c->traits().supports_native_auto && c->state().auto_state)) {
        call->set_power_state(true);
        call->set_fan_speed(state);
      }
      return;
    }

    // state == 0
    if (c->state().power_state) {
      call->set_power_state(false);
    }
  }

  static constexpr uint8_t get_min(TionApiComponent *c) { return 0; }
  static uint8_t get_max(TionApiComponent *c) { return c->traits().max_fan_speed; }
};

struct AutoMinFanSpeed {
  static bool is_supported(TionApiComponent *c) { return !c->traits().supports_native_auto; }
  static uint8_t get(TionApiComponent *c) { return c->api()->get_auto_min_fan_speed(); }
  static void set(TionApiComponent *c, uint8_t state) { c->api()->set_auto_min_fan_speed(state); }
  static constexpr uint8_t get_min(TionApiComponent *c) { return 0; }
  static uint8_t get_max(TionApiComponent *c) { return c->traits().max_fan_speed - 1; }
};

struct AutoMaxFanSpeed {
  static bool is_supported(TionApiComponent *c) { return !c->traits().supports_native_auto; }
  static uint8_t get(TionApiComponent *c) { return c->api()->get_auto_max_fan_speed(); }
  static void set(TionApiComponent *c, uint8_t state) { c->api()->set_auto_max_fan_speed(state); }
  static constexpr uint8_t get_min(TionApiComponent *c) { return 1; }
  static uint8_t get_max(TionApiComponent *c) { return c->traits().max_fan_speed; }
};

struct AutoSetpoint {
  static bool is_supported(TionApiComponent *c) { return !c->traits().supports_native_auto; }
  static uint16_t get(TionApiComponent *c) { return c->api()->get_auto_setpoint(); }
  static void set(TionApiComponent *c, uint16_t state) { c->api()->set_auto_setpoint(state); }
  static constexpr uint16_t get_min(TionApiComponent *c) { return TION_AUTO_MIN_SETPOINT; }
  static constexpr uint16_t get_max(TionApiComponent *c) { return TION_AUTO_MAX_SETPOINT; }
};

struct AutoRoomVolume {
  static bool is_supported(TionApiComponent * c) {
#ifdef TION_ENABLE_PI_CONTROLLER
    return !c->traits().supports_native_auto;
#else
    (void) c;
    return false;
#endif
  }
  static uint16_t get(TionApiComponent *c) {
#ifdef TION_ENABLE_PI_CONTROLLER
    return c->api()->get_auto_room_volume();
#else
    (void) c;
    return TION_AUTO_DEFAULT_ROOM_VOLUME;
#endif
  }
  static void set(TionApiComponent *c, uint16_t state) {
#ifdef TION_ENABLE_PI_CONTROLLER
    c->api()->set_auto_room_volume(state);
#else
    (void) c;
    (void) state;
#endif
  }
  static constexpr uint16_t get_min(TionApiComponent * /*c*/) { return TION_AUTO_MIN_ROOM_VOLUME; }
  static constexpr uint16_t get_max(TionApiComponent * /*c*/) { return TION_AUTO_MAX_ROOM_VOLUME; }
};

struct TargetTemperature : public sensor::TargetTemperature {
  static void set(TionStateCall *call, int8_t state) { call->set_target_temperature(state); }

  static int8_t get_min(TionApiComponent *c) { return c->traits().min_target_temperature; }
  static int8_t get_max(TionApiComponent *c) { return c->traits().max_target_temperature; }
};

struct BoostTime {
  static uint8_t get(TionApiComponent *c) { return c->api()->get_boost_time() / 60; }
  static void set(TionApiComponent *c, uint8_t state) { c->api()->set_boost_time(state * 60); }

  static constexpr uint8_t get_min(TionApiComponent *c) { return 1; }
  static constexpr uint8_t get_max(TionApiComponent *c) { return 60; }
};

struct BoostFanSpeed {
  static uint8_t get(TionApiComponent *c) { return c->api()->get_boost_fan_speed(); }
  static void set(TionApiComponent *c, uint8_t state) { c->api()->set_boost_fan_speed(state); }

  // встроенный турбо-режим бризера (4S BLE) скорость не использует
  static bool is_supported(TionApiComponent *c) { return !c->traits().supports_boost; }

  static constexpr uint8_t get_min(TionApiComponent *c) { return 1; }
  static uint8_t get_max(TionApiComponent *c) { return c->traits().max_fan_speed; }
};

}  // namespace number

namespace text_sensor {

struct Errors {
  static bool is_supported(TionApiComponent *c) { return c->traits().errors_decode != nullptr; }

  static std::string get(TionApiComponent *c, const TionState &state) {
    if (c->traits().errors_decode == nullptr) {
      return {};
    }
    return c->traits().errors_decode(state.errors);
  };
};

struct FirmwareVersion {
  static std::string get(const TionState &state) {
    if (!state.firmware_version) {
      return {};
    }
    return str_snprintf("%04X", 4, state.firmware_version);
  }
};

struct HardwareVersion {
  static std::string get(const TionState &state) {
    if (!state.hardware_version) {
      return {};
    }
    return str_snprintf("%04X", 4, state.hardware_version);
  }
};

#ifdef TION_ENABLE_IQ
struct AirQuality {
  static bool is_supported(TionApiComponent *c) { return iq::is_supported(c); }

  static std::string get(TionApiComponent *c, const TionState & /*state*/) { return iq::api(c)->get_air_quality(); }
};
#endif
struct AutoPiParameters {
  static bool is_supported(TionApiComponent * c) {
#ifdef TION_ENABLE_PI_CONTROLLER
    return !c->traits().supports_native_auto;
#else
    (void) c;
    return false;
#endif
  }
  static std::string get(TionApiComponent *c) {
#ifdef TION_ENABLE_PI_CONTROLLER
    constexpr size_t AUTO_PI_PARAMS_BUF_SIZE = 24;
    return str_snprintf("%.3f / %.1f / %d", AUTO_PI_PARAMS_BUF_SIZE, c->api()->get_auto_pi_kp(),
                        c->api()->get_auto_pi_ti(), c->api()->get_auto_pi_db());
#else
    (void) c;
    return {};
#endif
  }
};

}  // namespace text_sensor

namespace select {

struct AirIntake {
  static FixedVector<const char *> get_options(TionApiComponent *c) {
    if (c->traits().supports_gate_position_change_mixed) {
      return {"outdoor", "indoor", "mixed"};
    }
    if (c->traits().supports_gate_position_change) {
      return {"inflow", "recirculation"};
    }
    return {};
  };
  template<typename O> static const char *get(const TionState &state, const O &options) {
    const auto value = static_cast<uint8_t>(state.gate_position);
    if (value < options.size()) {
      return options[value];
    }
    return {};
  }
  template<typename O> static void set(TionStateCall *call, const std::string &state, const O &options) {
    for (size_t i = 0; i < options.size(); i++) {
      if (options[i] == state) {
        call->set_gate_position(static_cast<TionGatePosition>(i));
        break;
      }
    }
  }
};

struct Presets {
  static FixedVector<const char *> get_options(TionApiComponent *c) {
    if (c->api()->has_presets()) {
      const auto presets = c->api()->get_presets();
      FixedVector<const char *> result;
      result.init(presets.size());
      // после init() элементы добавляются только через push_back()
      for (auto &&preset : presets) {
        result.push_back(preset);
      }
      return result;
    }
    return {};
  };
  static const char *get(TionApiComponent *c) { return c->api()->get_active_preset_name(); }
  static void set(TionApiComponent *c, TionStateCall *call, const std::string &preset) {
    c->api()->enable_preset(preset.c_str(), call);
  }
};

struct FanSpeed {
  constexpr static const auto FAN_MODE_LABELS = {"0", "1", "2", "3", "4", "5", "6"};

  static FixedVector<const char *> get_options(TionApiComponent *c) {
    auto max_fan_speed = std::min(static_cast<uint8_t>(FAN_MODE_LABELS.size()),
                                  static_cast<uint8_t>(number::FanSpeed::get_max(c) + 1u));  // plus zero speed
    FixedVector<const char *> result;
    result.init(max_fan_speed);
    for (uint8_t i = 0; i < max_fan_speed; i++) {
      result.push_back(get_(i));
    }
    return result;
  };
  static const char *get_(uint8_t fan_speed) { return *(FAN_MODE_LABELS.begin() + fan_speed); }
  static const char *get(TionApiComponent *c) { return get_(number::FanSpeed::get(c->api()->get_state())); }
  static void set(TionApiComponent *c, TionStateCall *call, const std::string &fan_mode) {
    if (!fan_mode.empty()) {
      number::FanSpeed::set(c, call, *fan_mode.c_str() - '0');
    }
  }
};

#ifdef TION_ENABLE_IQ
struct LedMode {
  // индекс соответствует режиму подсветки 0..3
  constexpr static const auto LED_MODE_LABELS = {"Off", "Night", "Evening", "Day"};

  static FixedVector<const char *> get_options(TionApiComponent *c) {
    if (!iq::is_supported(c)) {
      return {};
    }
    FixedVector<const char *> result;
    result.init(LED_MODE_LABELS.size());
    for (auto &&label : LED_MODE_LABELS) {
      result.push_back(label);
    }
    return result;
  }
  static const char *get(TionApiComponent *c) {
    const auto led_mode = iq::api(c)->get_led_mode();
    if (led_mode < LED_MODE_LABELS.size()) {
      return *(LED_MODE_LABELS.begin() + led_mode);
    }
    return {};
  }
  static void set(TionApiComponent *c, TionStateCall *call, const std::string &value) {
    uint8_t led_mode = 0;
    for (auto &&label : LED_MODE_LABELS) {
      if (value == label) {
        call->set_led_mode(led_mode);
        break;
      }
      led_mode++;
    }
  }
};
#endif
struct AutoPiProfile {
  static bool is_supported(TionApiComponent * c) {
#ifdef TION_ENABLE_PI_CONTROLLER
    return !c->traits().supports_native_auto;
#else
    (void) c;
    return false;
#endif
  }
  static FixedVector<const char *> get_options(TionApiComponent * /*c*/) {
#ifdef TION_ENABLE_PI_CONTROLLER
    return {"Auto", "Custom"};
#else
    return {};
#endif
  }
  static const char *get(TionApiComponent *c) {
#ifdef TION_ENABLE_PI_CONTROLLER
    return c->api()->get_auto_pi_profile() == dentra::tion::AutoPIProfile::CUSTOM ? "Custom" : "Auto";
#else
    (void) c;
    return {};
#endif
  }
  static void set(TionApiComponent *c, const std::string &profile) {
#ifdef TION_ENABLE_PI_CONTROLLER
    const auto mode = std::strcmp(profile.c_str(), "Custom") == 0 ? dentra::tion::AutoPIProfile::CUSTOM
                                                                  : dentra::tion::AutoPIProfile::AUTO;
    c->api()->set_auto_pi_profile(mode);
#else
    (void) c;
    (void) profile;
#endif
  }
};

}  // namespace select

namespace button {

struct ResetFilter {
  static bool is_supported(TionApiComponent *c) { return c->traits().supports_reset_filter; }

  static void press_action(TionApiComponent *c) { c->api()->reset_filter(); }
};

}  // namespace button

}  // namespace property_controller
}  // namespace tion
}  // namespace esphome
