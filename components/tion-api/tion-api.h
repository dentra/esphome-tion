#pragma once

#include <cstddef>
#include <initializer_list>
#include <vector>
#include <type_traits>
#include <functional>

#include "tion-api-defines.h"
#include "utils.h"

#ifdef TION_ENABLE_PI_CONTROLLER
#include "pi_controller.h"
#endif

namespace dentra {
namespace tion {

enum class CommSource : uint8_t { AUTO = 0, USER = 1 };

#ifdef TION_ENABLE_PI_CONTROLLER
enum class AutoPIProfile : uint8_t {
  AUTO = 0,
  CUSTOM = 1,
};
#endif

struct TionTraits {
  struct {
    bool supports_led_state : 1;
    bool supports_sound_state : 1;
    // supports set gate position. at least outdoor/indoor
    bool supports_gate_position_change : 1;
    // supports set gate position. outdoor/indoor/mixed
    bool supports_gate_position_change_mixed : 1;
    bool supports_heater_var : 1;
    bool supports_work_time : 1;
    bool supports_fan_time : 1;
    bool supports_airflow_counter : 1;
    bool supports_pcb_ctl_temperature : 1;
    bool supports_pcb_pwr_temperature : 1;
    // true means manual antifreeze support
    bool supports_manual_antifreeze : 1;
    // true means native boost support
    bool supports_boost : 1;
    bool supports_reset_filter : 1;
    // true means native zero speed support
    bool supports_kiv : 1;
    // true means native auto mode, controlled by the device itself
    bool supports_native_auto : 1;
    // true means Tion IQ air purifier
    bool is_iq : 1;
  };

  using ErrorsDecodePtr = std::add_pointer_t<std::string(uint32_t errors)>;
  ErrorsDecodePtr errors_decode{};
  using ErrorsReportPtr = std::add_pointer_t<void(uint32_t errors)>;
  ErrorsReportPtr errors_report{};

  // Максимальная скорость вентиляции.
  uint8_t max_fan_speed;
  // Минимальная целевая температура.
  int8_t min_target_temperature;
  // Максимальная целевая температура.
  int8_t max_target_temperature;

  // Мощность тэна в Вт * 0.1. Например, для 3S, значение будет 145.
  // Может быть 0, если тэн отсутствует, актуально для моделей с индексом ECO.
  // 4s: 1000 и 1400, по паспорту 1000 и 800 (EU)
  // lt: 1000, по паспорту 850
  // 3s: 1450
  // o2: 1450
  uint8_t max_heater_power;
  // Потребление энергии без обогревателя для всех скоростей в Вт * 100,
  // включая 0 - режим ожидания (standby), 1 - первая скорость и т.д.
  uint16_t max_fan_power[7];

  uint16_t get_max_heater_power() const { return TION__HEAT_CONST_TO_POWER(this->max_heater_power); }
  float get_max_fan_power(size_t fan_speed) const { return TION__FAN_CONST_TO_POWER(this->max_fan_power[fan_speed]); }

#ifdef TION_ENABLE_PI_CONTROLLER
  /// Массив производительностей бризера для каждой скорости, включая 0.
  const uint8_t *auto_prod;
#endif
};

enum class TionGatePosition : uint8_t {
  OUTDOOR = 0,
  INDOOR = 1,
  MIXED = 2,
  UNKNOWN = 0xF,
  OPENED = OUTDOOR,
  CLOSED = INDOOR,
  NONE = UNKNOWN,
};

class TionState {
 public:
  struct {
    // Состояние вкл/выкл.
    bool power_state : 1;
    // Состояние обогревателя вкл/выкл.
    bool heater_state : 1;
    // Состояние звуковых оповещений.
    bool sound_state : 1;
    // Состояние световых оповещений.
    bool led_state : 1;
    // Автоматическое управление.
    bool auto_state : 1;
    // Предупреждение о необходимости замены фильтра.
    bool filter_state : 1;
    // Ошибка заслонки.
    bool gate_error_state : 1;
    // Источник изменений.
    CommSource comm_source : 1;
  };

  struct {
    bool initialized : 1;
    // Скорость вентиляции.
    // 4s, 3s, lt: [1-6]
    // o2: [1-4]
    uint8_t fan_speed : 3;
    // Позиция заслонки. 0 - закрыто, 1 - открыто, 2 - открыто частично
    // 4s: 0 - рециркуляция, 1 - забор воздуха
    // lt: 0 - закрыто, 1 - открыто
    // 3s: 0 - рециркуляция, 1 - забор воздуха, 2 - смешанный режим
    // o2: 0 - закрыто, 1 - открыто
    TionGatePosition gate_position : 4;
  };

  // максимальная допустимая в данный момент скорость вентиляции.
  // изменяется в меньшую сторону при отрицательных температурах.
  // поддерживается моделями Lite и 4S.
  uint8_t max_fan_speed;

  // Температура до нагревателя.
  int8_t outdoor_temperature;
  // Температура после нагревателя.
  int8_t current_temperature;
  // Целевая температура.
  int8_t target_temperature;
  // Производительность бризера в m3.
  uint8_t productivity;

  // Текущая потребляемая мощность тэна.
  uint8_t heater_var;

  // Время наработки бризера в секундах.
  uint32_t work_time;
  // Время наработки вентилятора в секундах.
  uint32_t fan_time;
  // Остаточный ресурс фильтра в секундах.
  uint32_t filter_time_left;
  // Счетчик воздуха прошедшего через бризер.
  uint32_t airflow_counter;
  // Счетчик воздуха прошедшего через бризер m3.
  float airflow_m3;

  // Оставшееся время работы режима "турбо" в секундах или 0 если он выключен.
  uint16_t boost_time_left;

  uint16_t firmware_version;
  uint16_t hardware_version;

  // Температура платы управления (4s/lt only).
  int8_t pcb_ctl_temperature;
  // Температура силовой платы (4s only).
  int8_t pcb_pwr_temperature;

  //////////// 4S/LT
  // 4s: EC01,02,03 - ошибка заслонки
  // o2: EC05 - ошибка заслонки
  // 3s: EC05 - ошибка заслонки
  uint32_t errors;

  // Состояние заслонки, открыта или закрыта.
  bool is_gate_open() const { return this->gate_position == TionGatePosition::OPENED; }
  // Реальная текущая скорость вентилятора 0 до максимум, 0 при выключенном питании.
  uint8_t get_fan_speed() const { return this->power_state ? this->fan_speed : 0; }

  // Текущая потребляемая мощность в Вт.
  float get_heater_power(const TionTraits &traits) const;
  // Потребляет ли сейчас обогреватель энергию.
  bool is_heating(const TionTraits &traits) const;

  // backward compatibility methods
  bool is_initialized() const { return this->initialized || this->max_fan_speed > 0; }
  const char *get_gate_position_str(const TionTraits &traits) const;
  void dump(const char *tag, const TionTraits &traits) const;
};

class TionApiBase;
class TionStateCall {
 public:
  TionStateCall(TionApiBase *api) : api_(api) {}
  virtual ~TionStateCall() {}

  void set_fan_speed(uint8_t fan_speed) { this->fan_speed_ = fan_speed; }
  void set_target_temperature(int8_t target_temperature) { this->target_temperature_ = target_temperature; }
  void set_power_state(bool power_state) { this->power_state_ = power_state; }
  void set_heater_state(bool heater_state) { this->heater_state_ = heater_state; }
  void set_led_state(bool led_state) { this->led_state_ = led_state; }
  void set_sound_state(bool sound_state) { this->sound_state_ = sound_state; }
  void set_gate_position(TionGatePosition gate_position) { this->gate_position_ = gate_position; }
  void set_auto_state(bool auto_state) { this->auto_state_ = auto_state; }
#ifdef TION_ENABLE_IQ
  // Tion IQ: режим подсветки 0..3.
  void set_led_mode(uint8_t led_mode) { this->led_mode_ = led_mode; }
  // Tion IQ: блокировка кнопок.
  void set_lock_state(bool lock_state) { this->lock_state_ = lock_state; }
#endif

  const optional<uint8_t> &get_fan_speed() const { return this->fan_speed_; }
  const optional<bool> &get_power_state() const { return this->power_state_; }
  const optional<bool> &get_heater_state() const { return this->heater_state_; }
  const optional<int8_t> &get_target_temperature() const { return this->target_temperature_; }
  const optional<bool> &get_sound_state() const { return this->sound_state_; }
  const optional<bool> &get_led_state() const { return this->led_state_; }
  const optional<TionGatePosition> &get_gate_position() const { return this->gate_position_; }
  const optional<bool> &get_auto_state() const { return this->auto_state_; }
#ifdef TION_ENABLE_IQ
  const optional<uint8_t> &get_led_mode() const { return this->led_mode_; }
  const optional<bool> &get_lock_state() const { return this->lock_state_; }
#endif

  // additional helper.
  void set_gate_state(bool gate_state) {
    this->gate_position_ = gate_state ? TionGatePosition::OPENED : TionGatePosition::CLOSED;
  }

  virtual void perform();

  bool has_changes() const;
  void reset();

  void dump() const;

 protected:
  TionApiBase *api_;
  optional<uint8_t> fan_speed_;
  optional<bool> power_state_;
  optional<bool> heater_state_;
  optional<int8_t> target_temperature_;
  optional<bool> sound_state_;
  optional<bool> led_state_;
  optional<TionGatePosition> gate_position_;
  optional<bool> auto_state_;
#ifdef TION_ENABLE_IQ
  optional<uint8_t> led_mode_;
  optional<bool> lock_state_;
#endif
};

#define TION_REPORT_EC(tag, code, msg) TION_LOGW(tag, "EC%02u: %s", err, msg);
#define TION_REPORT_WS(tag, code, msg) TION_LOGW(tag, "WS%02u: %s", err, msg);
#define TION_REPORT_EC_UNK(tag, code) TION_REPORT_EC(tag, code, "Неизвестная ошибка")
#define TION_REPORT_WS_UNK(tag, code) TION_REPORT_WS(tag, code, "Неизвестное предупреждение")

void enum_errors(uint32_t errors, uint8_t min_bit, uint8_t max_bit, const void *param,
                 const std::function<void(uint8_t, const void *)> &fn);

std::string decode_errors(uint32_t errors, uint8_t error_min_bit, uint8_t error_max_bit, uint8_t warning_min_bit,
                          uint8_t warning_max_bit);

class TionApiBase {
 public:
  TionApiBase();

  constexpr static const char *PRESET_NONE = "None";
  // пресет с этим именем управляет турбо-режимом
  constexpr static const char *PRESET_BOOST = "boost";

  struct PresetData {
    // <0 - без изменений
    int8_t target_temperature;
    // <0 - без изменений, =0 - выкл, >0 - вкл
    int8_t heater_state;
    // <0 - без изменений, =0 - выкл, >0 - вкл
    int8_t power_state;
    // <0 - без изменений, >=0 - вкл
    int8_t fan_speed;
    // =UNKNOWN - без изменений
    TionGatePosition gate_position;
    // <0 - без изменений, =0 - выкл, >0 - вкл
    int8_t auto_state;
    // время работы пресета, 0 - постоянно
    uint16_t work_time;

    void to_call(TionStateCall *call) const;
    void from_state(const TionState &state);
    bool is_filled() const;
    // проверка на is_filled и валидности по traits.
    bool is_valid(const char *name, const TionTraits &traits) const;

    bool has_target_temperature() const { return this->target_temperature >= 0; }
    bool has_heater_state() const { return this->heater_state >= 0; }
    bool has_power_state() const { return this->power_state >= 0; }
    bool has_fan_speed() const { return this->fan_speed >= 0; }
    bool has_gate_position() const { return this->gate_position != TionGatePosition::UNKNOWN; }
    bool has_auto_state() const { return this->auto_state >= 0; }
    bool has_timer() const { return this->work_time > 0; }

    // проверка относительно состояния
    bool is_modified(const TionState &st) const;
  };

  using on_ready_type = std::function<void()>;
  /// Set callback listener for monitoring ready state
  void set_on_ready(on_ready_type &&on_ready) { this->on_ready_ = std::move(on_ready); }

  /// Callback listener for response to request_state command request.
  using on_state_type = std::function<void(const TionState &state, uint32_t request_id)>;
  void set_on_state(on_state_type &&on_state) { this->on_state_ = std::move(on_state); }

#ifdef TION_ENABLE_HEARTBEAT
  /// Callback listener for response to send_heartbeat command request.
  using on_heartbeat_type = std::function<void(uint8_t work_mode)>;
  void set_on_heartbeat(on_heartbeat_type &&on_heartbeat) { this->on_heartbeat_ = std::move(on_heartbeat); }
#endif

  // Returns last received state.
  const TionState &get_state() const { return this->state_; }
  const TionTraits &get_traits() const { return this->traits_; }

  virtual void request_state() = 0;
  virtual void write_state(TionStateCall *call) = 0;
  virtual void reset_filter() = 0;

  // Вызывающая сторона ответственна за вызов perform..
  void enable_boost(bool state, TionStateCall *call);
  virtual void enable_boost(uint16_t boost_time, TionStateCall *call);
  void set_boost_time(uint16_t boost_time);
  uint16_t get_boost_time() const { return this->boost_preset_().data.work_time; }
  /// Задает скорость турбо-режима от 1 до traits.max_fan_speed, другие значения игнорируются.
  /// Применяется при следующем включении турбо-режима, на уже работающий не влияет.
  void set_boost_fan_speed(uint8_t fan_speed);
  /// Скорость турбо-режима, заданная set_boost_fan_speed() или параметром fan_speed пресета boost.
  /// Если скорость не задана ни тем ни другим, возвращает traits.max_fan_speed.
  /// Турбо-режим включается на этой скорости, но не выше state.max_fan_speed (текущей максимальной скорости бризера).
  uint8_t get_boost_fan_speed() const;
  void set_boost_heater_state(bool heater_state);
  void set_boost_target_temperature(int8_t target_temperature);
  /// Работает ли турбо-режим, программный или нативный.
  virtual bool is_boost_running() const { return this->is_soft_boost_running_(); }
  virtual uint16_t get_boost_time_left() const;
  /// Время ожидания подтверждения буста бризером, мс.
  void set_boost_confirm_timeout(uint32_t timeout) { this->boost_confirm_timeout_ = timeout; }

  // Вызывающая сторона ответственна за вызов perform.
  void enable_preset(const char *preset, TionStateCall *call);
  std::vector<const char *> get_presets() const;
  bool has_presets() const { return this->presets_.size() > 1 || this->boost_preset_().name != nullptr; }
  void add_preset(const char *name, const PresetData &data);
  /// Всегда возвращает значение, при отсутствии активного пресета - константу PRESET_NONE
  const char *get_active_preset_name() const;

  /// Вызывающая сторона ответственна за вызов perform.
  /// @return true если были изменения и требуются выполнить perform
  bool auto_update(uint16_t current, TionStateCall *call);
  void auto_reset();
#ifdef TION_ENABLE_PI_CONTROLLER
  void set_auto_pi_data(float kp, float ti, int db);
  void set_auto_pi_custom_data(float kp, float ti, int db);
  void set_auto_pi_profile(AutoPIProfile profile);
  AutoPIProfile get_auto_pi_profile() const { return this->auto_pi_profile_; }
  void set_auto_room_volume(uint16_t volume);
  uint16_t get_auto_room_volume() const { return this->auto_room_volume_; }
  bool set_auto_prod(const uint8_t *prod, size_t count);
  bool set_auto_prod(std::initializer_list<uint8_t> prod) { return this->set_auto_prod(prod.begin(), prod.size()); }
  void auto_pi_init();
  float get_auto_pi_kp() const { return this->auto_pi_.get_kp(); }
  float get_auto_pi_ti() const { return this->auto_pi_.get_ti(); }
  int get_auto_pi_db() const { return this->auto_pi_.get_db(); }
  float get_auto_pi_ib() const { return this->auto_pi_.get_ib(); }
#endif
  void set_auto_setpoint(uint16_t setpoint);
  void set_auto_min_fan_speed(uint8_t auto_min_fan_speed);
  void set_auto_max_fan_speed(uint8_t auto_max_fan_speed);
  uint16_t get_auto_setpoint() const { return this->auto_setpoint_; }
  uint8_t get_auto_min_fan_speed() const { return this->auto_min_fan_speed_; }
  uint8_t get_auto_max_fan_speed() const { return this->auto_max_fan_speed_; }
  void set_auto_update_func(std::function<uint8_t(uint16_t current)> &&func) {
    this->auto_update_func_ = std::move(func);
  }
  bool auto_is_valid() const;

 protected:
  TionTraits traits_{};
  TionState state_{};
  uint32_t request_id_{};

  TionState make_write_state_(TionStateCall *call);

  struct : public PresetData {
    uint32_t start_time;
    // время запроса буста, мс
    uint32_t request_time;
    // запрошенная скорость буста
    uint8_t boost_fan_speed;
    // бризер подтвердил переход на скорость буста
    bool confirmed;
  } boost_save_{};
  uint32_t boost_confirm_timeout_{TION_BOOST_CONFIRM_TIMEOUT};

  struct NamedPreset {
    const char *name;
    PresetData data;
  };

  std::vector<NamedPreset> presets_;
  NamedPreset *active_preset_{}, *activate_preset_{};

#ifdef TION_ENABLE_PI_CONTROLLER
  auto_co2::PIController auto_pi_;
  bool auto_pi_active_{};
  bool auto_pi_dirty_{true};
  AutoPIProfile auto_pi_profile_{AutoPIProfile::AUTO};
  uint16_t auto_room_volume_{TION_AUTO_DEFAULT_ROOM_VOLUME};
  float auto_noise_sigma_{TION_AUTO_DEFAULT_NOISE_SIGMA};
  float custom_kp_{TION_AUTO_KP};
  float custom_ti_{TION_AUTO_TI};
  int custom_db_{TION_AUTO_DB};
  uint8_t custom_auto_prod_[7]{};
#endif
  int16_t auto_setpoint_{};
  uint8_t auto_min_fan_speed_{};
  uint8_t auto_max_fan_speed_{};
  std::function<uint8_t(uint16_t current)> auto_update_func_;
  // авто-режим был включен перед ручным выключением, его нужно восстановить при включении
  bool auto_restore_{};

  on_ready_type on_ready_{};
  on_state_type on_state_{};
#ifdef TION_ENABLE_HEARTBEAT
  on_heartbeat_type on_heartbeat_{};
#endif

  void notify_state_(uint32_t request_id);

  /// Работает ли программный турбо-режим.
  bool is_soft_boost_running_() const { return this->boost_save_.start_time != 0; }
  void boost_enable_(uint16_t boost_time, TionStateCall *call);
  void boost_cancel_(TionStateCall *call);
  void boost_save_state_();

  void auto_update_fan_speed_(bool min_zero_crossed = false);
  void notify_auto_state_();
#ifdef TION_ENABLE_PI_CONTROLLER
  void recompute_auto_pi_(bool notify = true);
  void auto_pause_check_();
  uint8_t auto_pi_update_(uint16_t current);
#endif

  NamedPreset &boost_preset_() { return this->presets_[0]; }
  const NamedPreset &boost_preset_() const { return this->presets_[0]; }
};

}  // namespace tion
}  // namespace dentra
