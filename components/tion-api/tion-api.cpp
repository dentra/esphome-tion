#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cinttypes>

#include "utils.h"
#include "log.h"

#include "tion-api.h"
#include "tion-api-defines.h"

namespace dentra {
namespace tion {

static const char *const TAG = "tion-api";
#define INVALID_STATE_CALL() TION_LOGW(TAG, "Invalid state call")

void report_errors(uint32_t errors, uint8_t error_min_bit, uint8_t error_max_bit, uint8_t warning_min_bit,
                   uint8_t warning_max_bit) {}

void enum_errors(uint32_t errors, uint8_t min_bit, uint8_t max_bit, const void *param,
                 const std::function<void(uint8_t, const void *)> &fn) {
  for (uint8_t i = min_bit; i <= max_bit; i++) {
    uint32_t mask = 1 << i;
    if ((errors & mask) == mask) {
      fn(i - min_bit + 1, param);
    }
  }
}

std::string decode_errors(uint32_t errors, uint8_t error_min_bit, uint8_t error_max_bit, uint8_t warning_min_bit,
                          uint8_t warning_max_bit) {
  std::string messages;

  auto add_message = [&messages](uint8_t err, const void *param) {
    if (!messages.empty()) {
      messages += ", ";
    }
    messages += static_cast<const char *>(param);
    if (err < 10) {
      messages += '0';
    }
    messages += std::to_string(err);
  };

  enum_errors(errors, error_min_bit, error_max_bit, "EC", add_message);

  if (warning_min_bit != warning_max_bit) {
    enum_errors(errors, warning_min_bit, warning_max_bit, "WS", add_message);
  }

  return messages;
}

void TionState::dump(const char *TAG, const TionTraits &traits) const {
  if (this->errors) {
    if (traits.errors_decode) {
      const auto errors = traits.errors_decode(this->errors);
      TION_LOGW(TAG, "Breezer alert[0x%" PRIx32 "]: %s", this->errors, errors.c_str());
    }
    if (traits.errors_report) {
      traits.errors_report(this->errors);
    }
  }

  TION_DUMP(TAG, "power       : %s", ONOFF(this->power_state));
  TION_DUMP(TAG, "heater      : %s", ONOFF(this->heater_state));
  TION_DUMP(TAG, "filter_warn : %s", ONOFF(this->filter_state));
  TION_DUMP(TAG, "fan_speed   : %d", this->fan_speed);
  TION_DUMP(TAG, "target_temp : %d °C", this->target_temperature);
  TION_DUMP(TAG, "outdoor_temp: %d °C", this->outdoor_temperature);
  TION_DUMP(TAG, "current_temp: %d °C", this->current_temperature);
  TION_DUMP(TAG, "gate_pos    : %s", this->get_gate_position_str(traits));

  if (traits.supports_sound_state) {
    TION_DUMP(TAG, "sound       : %s", ONOFF(this->sound_state));
  }
  if (traits.supports_led_state) {
    TION_DUMP(TAG, "led         : %s", ONOFF(this->led_state));
  }

  TION_DUMP(TAG, "auto        : %s", ONOFF(this->auto_state));
  TION_DUMP(TAG, "comm_source : %s", this->comm_source == CommSource::AUTO ? "AUTO" : "USER");

  if (traits.max_heater_power) {
    TION_DUMP(TAG, "heater_max  : %u W", traits.get_max_heater_power());
  }

  if (traits.supports_heater_var) {
    TION_DUMP(TAG, "heater_var  : %u %%", this->heater_var);
  }

  TION_DUMP(TAG, "productivity: %u m³", this->productivity);

  TION_DUMP(TAG, "filter_time : %" PRIu32 " s", this->filter_time_left);
  if (traits.supports_work_time) {
    TION_DUMP(TAG, "work_time   : %" PRIu32 " s", this->work_time);
  }
  if (traits.supports_fan_time) {
    TION_DUMP(TAG, "fan_time    : %" PRIu32 " s", this->fan_time);
  }
  if (traits.supports_airflow_counter) {
    TION_DUMP(TAG, "airflow     : %.3f m³ (%" PRIu32 ")", this->airflow_m3, this->airflow_counter);
  }

  if (traits.supports_pcb_ctl_temperature) {
    TION_DUMP(TAG, "pcb_ctl_temp: %d °C", this->pcb_ctl_temperature);
  }
  if (traits.supports_pcb_pwr_temperature) {
    TION_DUMP(TAG, "pcb_pwr_temp: %d °C", this->pcb_pwr_temperature);
  }

  if (this->firmware_version) {
    TION_DUMP(TAG, "firmware_ver: %04X", this->firmware_version);
  }
  if (this->hardware_version) {
    TION_DUMP(TAG, "hardware_ver: %04X", this->hardware_version);
  }

  TION_DUMP(TAG, "errors      : 0x%08" PRIX32, this->errors);
}

float TionState::get_heater_power(const TionTraits &traits) const {
  if (traits.supports_heater_var) {
    return (traits.max_heater_power * this->heater_var) * 0.1f;
  }
  return this->is_heating(traits) ? traits.get_max_heater_power() : 0.0f;
}

bool TionState::is_heating(const TionTraits &traits) const {
  if (traits.supports_heater_var) {
    return this->heater_var > 0;
  }
  if (!this->heater_state || traits.max_heater_power == 0) {
    return false;
  }
  // heating detection borrowed from:
  // https://github.com/TionAPI/tion_python/blob/master/tion_btle/tion.py#L177
  // self.heater_temp - self.in_temp > 3 and self.out_temp > self.in_temp
  return (this->target_temperature - this->outdoor_temperature) > 3 &&
         (this->current_temperature > this->outdoor_temperature);
}

const char *TionState::get_gate_position_str(const TionTraits &traits) const {
  if (this->gate_error_state) {
    return "error";
  }
  if (traits.supports_gate_position_change_mixed) {
    switch (this->gate_position) {
      case TionGatePosition::OUTDOOR:
        return "outdoor";
      case TionGatePosition::INDOOR:
        return "indoor";
      case TionGatePosition::MIXED:
        return "mixed";
      default:
        return "unknown";
    }

  } else if (traits.supports_gate_position_change) {
    switch (this->gate_position) {
      case TionGatePosition::OUTDOOR:
        return "inflow";
      case TionGatePosition::INDOOR:
        return "recirculation";
      default:
        return "unknown";
    }
  }
  return this->gate_position == TionGatePosition::OPENED ? "opened" : "closed";
}

// Имя позиции заслонки как в конфигурации пресетов.
static const char *gate_position_name(TionGatePosition gate_position) {
  switch (gate_position) {
    case TionGatePosition::OUTDOOR:
      return "outdoor";
    case TionGatePosition::INDOOR:
      return "indoor";
    case TionGatePosition::MIXED:
      return "mixed";
    default:
      return "unknown";
  }
}

namespace {

// Только заданные параметры пресета, например: "power=on, fan=3, gate=mixed".
// Без выделения памяти в куче, временный объект живет до конца выражения логирования.
class PresetDataStr {
 public:
  PresetDataStr(const TionApiBase::PresetData &data, bool boost) {
    // турбо-режим использует только скорость, температуру и обогреватель
    if (!boost && data.has_power_state()) {
      this->add_("power", data.power_state > 0 ? "on" : "off");
    }
    if (data.has_heater_state()) {
      this->add_("heat", data.heater_state > 0 ? "on" : "off");
    }
    if (data.has_fan_speed()) {
      this->add_("fan", data.fan_speed);
    }
    if (data.has_target_temperature()) {
      this->add_("temp", data.target_temperature);
    }
    if (!boost && data.has_gate_position()) {
      this->add_("gate", gate_position_name(data.gate_position));
    }
    if (!boost && data.has_auto_state()) {
      this->add_("auto", data.auto_state > 0 ? "on" : "off");
    }
  }

  const char *c_str() const { return this->pos_ == 0 ? "no changes" : this->buf_; }

 protected:
  // максимум: "power=off, heat=off, fan=127, temp=127, gate=outdoor, auto=off" - 62 символа
  char buf_[80]{};
  size_t pos_{};

  const char *sep_() const { return this->pos_ == 0 ? "" : ", "; }

  void add_(const char *key, const char *val) {
    this->pos_ = buf_append_printf(this->buf_, sizeof(this->buf_), this->pos_, "%s%s=%s", this->sep_(), key, val);
  }
  void add_(const char *key, int val) {
    this->pos_ = buf_append_printf(this->buf_, sizeof(this->buf_), this->pos_, "%s%s=%d", this->sep_(), key, val);
  }
};

}  // namespace

TionState TionApiBase::make_write_state_(TionStateCall *call) {
  // текущее состояние
  const auto &cs = this->state_;
  // новое состояние
  auto ns = this->state_;

  // при включении бризера восстанавливаем запомненный программный авто-режим
  if (this->auto_restore_ && !cs.power_state && call->get_power_state().value_or(false) &&
      !call->get_auto_state().has_value() && !call->get_fan_speed().has_value() &&
      (!call->get_gate_position().has_value() ||
       *call->get_gate_position() == TionGatePosition::OUTDOOR)) {
    this->auto_restore_ = false;
    TION_LOGI(TAG, "Restore auto state after power on");
    // дальше сработает обычная обработка включения авто-режима
    call->set_auto_state(true);
  }

  if (call->get_auto_state().has_value()) {
    // явное управление авто-режимом отменяет его восстановление
    this->auto_restore_ = false;
    const auto auto_state = *call->get_auto_state();
    if (cs.auto_state != auto_state) {
      // нативный авто-режим управляется самим устройством и не требует настройки
      if (auto_state && !this->traits_.supports_native_auto && !this->auto_is_valid()) {
        TION_LOGW(TAG, "Auto is not configured properly");
        ns.auto_state = false;
      } else {
        TION_LOGD(TAG, "New auto state %s -> %s", ONOFF(cs.auto_state), ONOFF(auto_state));
        ns.auto_state = auto_state;
      }
      if (ns.auto_state) {
        // автоматический режим работает только с забором воздуха снаружи
        call->set_gate_position(TionGatePosition::OUTDOOR);
      }
    }
  }

  ns.comm_source = ns.auto_state ? CommSource::AUTO : CommSource::USER;

  if (call->get_fan_speed().has_value()) {
    // ручной выбор скорости отменяет восстановление авто-режима
    this->auto_restore_ = false;
    const auto fan_speed = *call->get_fan_speed();

    // скорость 0 поддерживается не для всех бризеров
    if (fan_speed == 0 && !this->traits_.supports_kiv) {
      // не разрешаем скорость 0, вместо этого выключаем бризер
      if (call->get_power_state().value_or(cs.power_state)) {
        // залоггируем только для не авто-режима
        if (!call->get_auto_state().value_or(false)) {
          TION_LOGW(TAG, "Zero fan speed lead to power off");
        }
        call->set_power_state(false);
      }
    } else if (fan_speed > this->traits_.max_fan_speed) {
      TION_LOGW(TAG, "Disallowed fan speed: %u", fan_speed);
    } else {
      if (cs.fan_speed != fan_speed) {
        TION_LOGD(TAG, "New fan speed %u -> %u", cs.fan_speed, fan_speed);
        ns.fan_speed = fan_speed;
      }
      // если ручное переключение скорости, то выключаем авто-режим,
      // при нативном авто-режиме даже если скорость совпадает с выбранной устройством
      if ((cs.fan_speed != fan_speed || this->traits_.supports_native_auto) &&
          !call->get_auto_state().value_or(false)) {
        ns.auto_state = false;
      }
    }
  }

  if (call->get_power_state().has_value()) {
    const auto power_state = *call->get_power_state();
    if (cs.power_state != power_state) {
      TION_LOGD(TAG, "New power state %s -> %s", ONOFF(cs.power_state), ONOFF(power_state));
      ns.power_state = power_state;
      // если ручное выключение, то выключаем авто-режим
      if (!call->get_auto_state().value_or(false) && !power_state) {
        ns.auto_state = false;
        TION_LOGI(TAG, "Auto is turned off by manual power off");
        // программный авто-режим запоминаем для восстановления при следующем включении
        this->auto_restore_ =
            cs.auto_state && !this->traits_.supports_native_auto && !call->get_auto_state().has_value();
        if (this->auto_restore_) {
          TION_LOGI(TAG, "Auto state will be restored on next power on");
        }
      }
    }
  }

  if (call->get_heater_state().has_value()) {
    const auto heater_state = *call->get_heater_state();
    if (cs.heater_state != heater_state) {
      TION_LOGD(TAG, "New heater state %s -> %s", ONOFF(cs.heater_state), ONOFF(heater_state));
      ns.heater_state = heater_state;
    }
  }

  if (call->get_target_temperature().has_value()) {
    const auto target_temperature = *call->get_target_temperature();
    if (cs.target_temperature != target_temperature) {
      if (target_temperature < this->traits_.min_target_temperature ||
          target_temperature > this->traits_.max_target_temperature) {
        TION_LOGW(TAG, "Target temperature is out of range %d:%d °C", this->traits_.min_target_temperature,
                  this->traits_.max_target_temperature);
      } else {
        TION_LOGD(TAG, "New target temperature %d -> %d", cs.target_temperature, target_temperature);
        ns.target_temperature = target_temperature;
      }
    }
  }

  if (this->traits_.supports_sound_state) {
    if (call->get_sound_state().has_value()) {
      const auto sound_state = *call->get_sound_state();
      if (cs.sound_state != sound_state) {
        TION_LOGD(TAG, "New sound state %s -> %s", ONOFF(cs.sound_state), ONOFF(sound_state));
        ns.sound_state = sound_state;
      }
    }
  }

  if (this->traits_.supports_led_state) {
    if (call->get_led_state().has_value()) {
      const auto led_state = *call->get_led_state();
      if (cs.led_state != led_state) {
        TION_LOGD(TAG, "New led state %s -> %s", ONOFF(cs.led_state), ONOFF(led_state));
        ns.led_state = led_state;
      }
    }
  }

  if (this->traits_.supports_gate_position_change) {
    if (call->get_gate_position().has_value()) {
      auto gate_position = *call->get_gate_position();
      if (gate_position != TionGatePosition::OUTDOOR) {
        // авто-режим работает только с забором воздуха снаружи
        this->auto_restore_ = false;
      }
      switch (gate_position) {
        case TionGatePosition::OUTDOOR: {
          break;
        }
        case TionGatePosition::INDOOR: {
          if (ns.heater_state) {
            TION_LOGW(TAG, "Indoor gate position disallow heater");
            ns.heater_state = false;
          }
          break;
        }
        case TionGatePosition::MIXED: {
          if (!this->traits_.supports_gate_position_change_mixed) {
            gate_position = cs.gate_position;
          }
          break;
        }
        default:
          gate_position = cs.gate_position;
          break;
      };
      if (cs.gate_position != gate_position) {
        TION_LOGD(TAG, "New gate position %u -> %u", static_cast<uint8_t>(cs.gate_position),
                  static_cast<uint8_t>(gate_position));
        ns.gate_position = gate_position;

        // если ручное переключение, то выключаем авто-режим
        if (!call->get_auto_state().value_or(false) && gate_position != TionGatePosition::OUTDOOR) {
          // TODO нужно ли восстановить авто-режим при ручном включении?
          ns.auto_state = false;
          TION_LOGI(TAG, "Auto is turned off by manual gate position change");
        }
      }
    }
  }

  if (this->traits_.supports_manual_antifreeze) {
    if (ns.power_state && !ns.heater_state && ns.outdoor_temperature < 0) {
      TION_LOGW(TAG, "Antifreeze protection has worked, heater now enabled");
      ns.heater_state = true;
    }
  }

  if (this->traits_.supports_kiv && ns.power_state && ns.fan_speed == 0) {
    bool kiv_allowed = true;
    // для предотвращения обморожения не разрешаем работу в режиме kiv если внешняя температура менее 5 °C
    if (this->state_.outdoor_temperature < 5) {
      kiv_allowed = false;
      TION_LOGW(TAG, "KIV mode not supported when outdoor temperature less than 5 °C");
    } else if (ns.heater_state) {
      // не разрешаем работу в режиме kiv если включен обогреватель
      kiv_allowed = false;
      TION_LOGW(TAG, "KIV mode not supported when heater is on");
    }
    if (!kiv_allowed) {
      // вместо kiv выключаем бризер, сохраняя текущую скорость для последующего включения
      ns.power_state = false;
      // если бризер уже был в режиме kiv, то при включении используем первую скорость
      ns.fan_speed = cs.fan_speed > 0 ? cs.fan_speed : 1;
    }
  }

  return ns;
}

void TionStateCall::dump() const {
  TION_DUMP(TAG, "TionStateCall:");
  if (this->fan_speed_.has_value()) {
    TION_DUMP(TAG, "  fan     : %u", *this->fan_speed_);
  }
  if (this->target_temperature_.has_value()) {
    TION_DUMP(TAG, "  target T: %d", *this->target_temperature_);
  }
  if (this->gate_position_.has_value()) {
    TION_DUMP(TAG, "  gate pos: %s", gate_position_name(*this->gate_position_));
  }
  if (this->power_state_.has_value()) {
    TION_DUMP(TAG, "  power   : %s", ONOFF(*this->power_state_));
  }
  if (this->heater_state_.has_value()) {
    TION_DUMP(TAG, "  heater  : %s", ONOFF(*this->heater_state_));
  }
  if (this->auto_state_.has_value()) {
    TION_DUMP(TAG, "  auto    : %s", ONOFF(*this->auto_state_));
  }
  if (this->sound_state_.has_value()) {
    TION_DUMP(TAG, "  sound   : %s", ONOFF(*this->sound_state_));
  }
  if (this->led_state_.has_value()) {
    TION_DUMP(TAG, "  led     : %s", ONOFF(*this->led_state_));
  }
#ifdef TION_ENABLE_IQ
  if (this->led_mode_.has_value()) {
    TION_DUMP(TAG, "  led mode: %u", *this->led_mode_);
  }
  if (this->lock_state_.has_value()) {
    TION_DUMP(TAG, "  lock    : %s", ONOFF(*this->lock_state_));
  }
#endif
}

void TionStateCall::perform() {
  if (this->has_changes()) {
    this->dump();
    this->api_->write_state(this);
    this->reset();
  } else {
    TION_LOGV(TAG, "No changes to perform");
  }
}

bool TionStateCall::has_changes() const {
  return this->fan_speed_.has_value()              //-//
         || this->power_state_.has_value()         //-//
         || this->heater_state_.has_value()        //-//
         || this->target_temperature_.has_value()  //-//
         || this->sound_state_.has_value()         //-//
         || this->led_state_.has_value()           //-//
         || this->gate_position_.has_value()       //-//
         || this->auto_state_.has_value()          //-//
#ifdef TION_ENABLE_IQ
         || this->led_mode_.has_value()    //-//
         || this->lock_state_.has_value()  //-//
#endif
      ;
}

void TionStateCall::reset() {
  this->fan_speed_.reset();
  this->power_state_.reset();
  this->heater_state_.reset();
  this->target_temperature_.reset();
  this->sound_state_.reset();
  this->led_state_.reset();
  this->gate_position_.reset();
  this->auto_state_.reset();
#ifdef TION_ENABLE_IQ
  this->led_mode_.reset();
  this->lock_state_.reset();
#endif
}

TionApiBase::TionApiBase()
#ifdef TION_ENABLE_PI_CONTROLLER
    : auto_pi_(TION_AUTO_KP, TION_AUTO_TI, TION_AUTO_DB)
#endif
{
  this->presets_.push_back({
      nullptr,
      {
          .target_temperature = -1,
          .heater_state = -1,
          .power_state = 1,
          .fan_speed = -1,  // будет инициализировано максимальной скоростью
          .gate_position = TionGatePosition::OUTDOOR,
          .auto_state = -1,
          .work_time = TION_BOOST_TIME,
      },
  });
}

void TionApiBase::notify_state_(uint32_t request_id) {
  // включение бризера без авто-режима инвалидирует запомненный авто-режим
  if (this->state_.power_state && !this->state_.auto_state) {
    this->auto_restore_ = false;
  }

  TionStateCall *call = nullptr;

  if (this->is_soft_boost_running_()) {
    const auto fan_speed = this->state_.get_fan_speed();
    auto &boost = this->boost_save_;
    if (!boost.confirmed) {
      // при нативном авто-режиме скорость буста может совпадать со скоростью авто до его выключения
      const bool boost_active =
          fan_speed == boost.boost_fan_speed && (!this->traits_.supports_native_auto || !this->state_.auto_state);
      if (boost_active) {
        TION_LOGD(TAG, "Boost confirmed");
        boost.confirmed = true;
      } else if (tion::millis() - boost.request_time < this->boost_confirm_timeout_) {
        // состояние могло быть отправлено бризером до применения буста
        TION_LOGV(TAG, "Boost is waiting for confirmation");
      } else {
        // бризер не применил буст или его состояние изменили, далее обработаем как действие пользователя
        TION_LOGW(TAG, "Boost was not confirmed by breezer");
        boost.confirmed = true;
      }
    }

    if (boost.confirmed) {
      // если изменили скорость вентиляции или выключили бризер,
      // а также если включили нативный авто-режим, который сам управляет скоростью
      if (fan_speed != boost.boost_fan_speed || (this->traits_.supports_native_auto && this->state_.auto_state)) {
        TION_LOGD(TAG, "Boost canceled by user action");
        // пересохраняем изменившиеся данные, для восстановления
        this->boost_save_state_();
        call = new TionStateCall(this);
        this->boost_cancel_(call);
      } else {
        auto time_left = this->get_boost_time_left();
        // только если натив буст не поддерживается
        if (!this->traits_.supports_boost && time_left == 0) {
          call = new TionStateCall(this);
          this->boost_cancel_(call);
        }
        TION_DUMP(TAG, "Boost time left %d s", time_left);
      }
    }
  }

  if (this->activate_preset_) {
    if (!this->activate_preset_->data.is_modified(this->state_)) {
      this->active_preset_ = this->activate_preset_;
      this->activate_preset_ = nullptr;
    }
  } else if (this->active_preset_) {
    if (this->active_preset_->data.is_modified(this->state_)) {
      this->active_preset_ = nullptr;
    }
  }

  if (this->traits_.supports_manual_antifreeze) {
    const auto &cs = this->state_;
    if (cs.power_state && !cs.heater_state && cs.outdoor_temperature < 0) {
      TION_LOGW(TAG, "Antifreeze protection has worked, heater now enabled");
      if (call == nullptr) {
        call = new TionStateCall(this);
      }
      call->set_heater_state(true);
    }
  }

  if (call) {
    call->perform();
    delete call;
  }

#ifdef TION_ENABLE_PI_CONTROLLER
  this->auto_pause_check_();
#endif

  if (this->on_state_) {
    this->on_state_(this->state_, request_id);
  }
}

void TionApiBase::set_boost_time(uint16_t boost_time) {
  if (boost_time > 0) {
    TION_LOGD(TAG, "New boost time: %u s", boost_time);
    this->boost_preset_().data.work_time = boost_time;
  }
}

void TionApiBase::set_boost_fan_speed(uint8_t fan_speed) {
  if (fan_speed < 1 || fan_speed > this->traits_.max_fan_speed) {
    TION_LOGW(TAG, "Invalid boost fan speed %u", fan_speed);
    return;
  }
  TION_LOGD(TAG, "New boost fan speed: %u", fan_speed);
  this->boost_preset_().data.fan_speed = fan_speed;
}

uint8_t TionApiBase::get_boost_fan_speed() const {
  const auto fan_speed = this->boost_preset_().data.fan_speed;
  return fan_speed > 0 ? fan_speed : this->traits_.max_fan_speed;
}

uint16_t TionApiBase::get_boost_time_left() const {
  if (this->is_soft_boost_running_()) {
    const auto work_time = this->state_.work_time - this->boost_save_.start_time;
    auto &preset = this->boost_preset_().data;
    if (work_time < preset.work_time) {
      return preset.work_time - work_time;
    }
  }
  return 0;
}

void TionApiBase::set_boost_heater_state(bool heater_state) {
  const int8_t st = heater_state ? 1 : 0;
  TION_LOGD(TAG, "New boost heater state: %s", ONOFF(heater_state));
  this->boost_preset_().data.heater_state = st;
}

void TionApiBase::set_boost_target_temperature(int8_t target_temperature) {
  if (target_temperature < this->traits_.min_target_temperature ||
      target_temperature > this->traits_.max_target_temperature) {
    TION_LOGW(TAG, "Boost target temperature is out of range %d:%d °C", this->traits_.min_target_temperature,
              this->traits_.max_target_temperature);
    return;
  }
  TION_LOGD(TAG, "New boost target temperature: %d °C", target_temperature);
  this->boost_preset_().data.target_temperature = target_temperature;
}

void TionApiBase::enable_boost(bool state, TionStateCall *call) {
  if (call == nullptr) {
    INVALID_STATE_CALL();
    return;
  }

  if (!this->state_.is_initialized()) {
    TION_LOGW(TAG, "State was not initialized");
    return;
  }

  TION_LOGD(TAG, "Switching boost to %s", ONOFF(state));
  const uint16_t new_boost_time = state ? this->boost_preset_().data.work_time : 0U;
  this->enable_boost(new_boost_time, call);
}

void TionApiBase::enable_boost(uint16_t boost_time, TionStateCall *call) {
  if (call == nullptr) {
    INVALID_STATE_CALL();
    return;
  }

  if (!this->state_.is_initialized()) {
    TION_LOGW(TAG, "State was not initialized");
    return;
  }

  if (boost_time > 0) {
    this->boost_enable_(boost_time, call);
  } else {
    this->boost_cancel_(call);
  }
}

void TionApiBase::boost_enable_(uint16_t boost_time, TionStateCall *call) {
  if (this->is_soft_boost_running_()) {
    TION_LOGW(TAG, "Boost is already in progress, time left %u s", this->get_boost_time_left());
    return;
  }

  // скорость может быть переопределена пресетом
  const auto &boost_fan_speed = this->boost_preset_().data.fan_speed;
  uint8_t target_fan_speed = boost_fan_speed > 0 ? boost_fan_speed : this->state_.max_fan_speed;
  // бризер может ограничить максимальную скорость, иначе турбо-режим не будет подтвержден
  if (this->state_.max_fan_speed > 0 && target_fan_speed > this->state_.max_fan_speed) {
    target_fan_speed = this->state_.max_fan_speed;
  }
  // нативный авто-режим может уже работать на скорости буста, но может ее и снизить
  const bool native_auto = this->traits_.supports_native_auto && this->state_.auto_state;
  if (this->state_.get_fan_speed() == target_fan_speed && !native_auto) {
    TION_LOGW(TAG, "Fan is already running at boost speed %u", target_fan_speed);
    return;
  }

  if (boost_time == 0) {
    TION_LOGW(TAG, "Boost time is not configured");
    return;
  }

  TION_LOGD(TAG, "Schedule boost for %d s", boost_time);
  this->boost_save_.start_time = this->state_.work_time;
  this->boost_save_.request_time = tion::millis();
  this->boost_save_.confirmed = false;
  this->boost_save_state_();
  this->boost_preset_().data.to_call(call);
  call->set_fan_speed(target_fan_speed);
  this->boost_save_.boost_fan_speed = target_fan_speed;
  // дополнительно оставим авто-режим в текущем положении,
  // нативный авто-режим выключаем, иначе устройство изменит скорость буста,
  // по окончании буста он восстановится из сохраненного состояния
  call->set_auto_state(this->traits_.supports_native_auto ? false : this->state_.auto_state);
#ifdef TION_ENABLE_PI_CONTROLLER
  this->auto_pause_check_();
#endif
}

void TionApiBase::boost_save_state_() { this->boost_save_.from_state(this->state_); }

void TionApiBase::PresetData::from_state(const TionState &state) {
  this->power_state = state.power_state;
  this->heater_state = state.heater_state;
  this->fan_speed = state.fan_speed;
  this->target_temperature = state.target_temperature;
  this->gate_position = state.gate_position;
  this->auto_state = state.auto_state;
  this->work_time = 0;
}

void TionApiBase::PresetData::to_call(TionStateCall *call) const {
  if (call == nullptr) {
    INVALID_STATE_CALL();
    return;
  }
  if (this->has_power_state()) {
    call->set_power_state(this->power_state > 0);
  }
  if (this->has_heater_state()) {
    call->set_heater_state(this->heater_state > 0);
  }
  if (this->has_fan_speed()) {
    call->set_fan_speed(this->fan_speed);
  }
  if (this->has_target_temperature()) {
    call->set_target_temperature(this->target_temperature);
  }
  if (this->has_gate_position()) {
    call->set_gate_position(this->gate_position);
  }
  if (this->has_auto_state()) {
    call->set_auto_state(this->auto_state > 0);
  }
}

bool TionApiBase::PresetData::is_filled() const {
  return this->has_power_state() ||         //
         this->has_fan_speed() ||           //
         this->has_heater_state() ||        //
         this->has_target_temperature() ||  //
         this->has_auto_state() ||          //
         this->has_gate_position();
}

bool TionApiBase::PresetData::is_valid(const char *name, const TionTraits &traits) const {
  if (!this->is_filled()) {
    TION_LOGW(TAG, "Preset '%s' has no data to change", name);
    return false;
  }
  if (this->has_target_temperature() && this->target_temperature < traits.min_target_temperature) {
    TION_LOGW(TAG, "Preset '%s' has invalid target temperature %d", name, this->target_temperature);
    return false;
  }
  if (this->fan_speed > traits.max_fan_speed) {
    TION_LOGW(TAG, "Preset '%s' has invalid fan speed %u", name, this->fan_speed);
    return false;
  }
  return true;
}

bool TionApiBase::PresetData::is_modified(const TionState &st) const {
  if (this->has_power_state() && this->power_state != st.power_state) {
    TION_LOGV(TAG, "Preset is modified by %s: %d vs %d", "power", st.power_state, this->power_state);
    return true;
  }
  if (this->has_heater_state() && this->heater_state != st.heater_state) {
    TION_LOGV(TAG, "Preset is modified by %s: %d vs %d", "heat", st.heater_state, this->heater_state);
    return true;
  }
  if (this->has_fan_speed() && this->fan_speed != st.fan_speed) {
    TION_LOGV(TAG, "Preset is modified by %s: %u vs %d", "fan", st.fan_speed, this->fan_speed);
    return true;
  }
  if (this->has_target_temperature() && this->target_temperature != st.target_temperature) {
    TION_LOGV(TAG, "Preset is modified by %s: %d vs %d", "temp", st.target_temperature, this->target_temperature);
    return true;
  }
  if (this->has_gate_position() && this->gate_position != st.gate_position) {
    TION_LOGV(TAG, "Preset is modified by %s: %d vs %d", "gate", int(st.gate_position), int(this->gate_position));
    return true;
  }
  if (this->has_auto_state() && this->auto_state != st.auto_state) {
    TION_LOGV(TAG, "Preset is modified by %s: %d vs %d", "auto", st.auto_state, this->auto_state);
    return true;
  }
  TION_LOGV(TAG, "Preset was not modified");
  return false;
}

void TionApiBase::boost_cancel_(TionStateCall *call) {
  if (!this->is_soft_boost_running_()) {
    return;
  }
  TION_LOGD(TAG, "Boost finished");
  this->boost_save_.start_time = 0;
  this->boost_save_.to_call(call);
}

const char *TionApiBase::get_active_preset_name() const {
  // пресет буста активен ровно пока работает турбо-режим, в т.ч. запущенный не через пресет
  if (this->boost_preset_().name != nullptr && this->is_boost_running()) {
    return this->boost_preset_().name;
  }
  return this->active_preset_ ? this->active_preset_->name : PRESET_NONE;
}

void TionApiBase::enable_preset(const char *preset, TionStateCall *call) {
  if (preset == nullptr || *preset == 0 || strcasecmp(preset, PRESET_NONE) == 0) {
    TION_LOGD(TAG, "Activate preset '%s'", PRESET_NONE);
    // буст может быть еще не подтвержден бризером
    if (this->is_boost_running()) {
      this->enable_boost(false, call);
    }
    this->active_preset_ = nullptr;
    this->activate_preset_ = nullptr;
    return;
  }

  TION_LOGD(TAG, "Activate preset '%s'", preset);
  for (auto &&it : this->presets_) {
    if (it.name && strcasecmp(preset, it.name) == 0) {
      if (&it == &this->boost_preset_()) {
        // активность пресета буста определяется работой турбо-режима, а не совпадением состояния
        this->enable_boost(true, call);
      } else {
        // иначе по окончании буст восстановит сохраненное состояние поверх пресета
        if (this->is_boost_running()) {
          this->enable_boost(false, call);
        }
        this->activate_preset_ = &it;
        this->active_preset_ = nullptr;
        it.data.to_call(call);
      }
      return;
    }
  }

  TION_LOGD(TAG, "Preset '%s' not found", preset);
}

std::vector<const char *> TionApiBase::get_presets() const {
  std::vector<const char *> presets;
  presets.push_back(PRESET_NONE);
  for (auto &&preset : this->presets_) {
    if (preset.name) {
      presets.push_back(preset.name);
    }
  }
  return presets;
};

void TionApiBase::add_preset(const char *name, const PresetData &data) {
  if (name == nullptr || *name == 0) {
    TION_LOGW(TAG, "Empty preset name");
    return;
  }
  if (strcasecmp(name, PRESET_NONE) == 0) {
    TION_LOGW(TAG, "Skip reserved preset '%s'", name);
    return;
  }
  if (!data.is_valid(name, this->traits_)) {
    return;
  }
  // work_time оставлен для совместимости, длительность турбо-режима задается отдельно.
  // при изменении правила синхронизировать с _setup_tion_api_presets в components/tion/__init__.py
  if (strcasecmp(name, PRESET_BOOST) == 0 || data.has_timer()) {
    TION_LOGD(TAG, "Update boost preset '%s': %s", name, PresetDataStr(data, true).c_str());
    auto &preset = this->boost_preset_();
    preset.name = name;
    preset.data.target_temperature = data.target_temperature;
    preset.data.heater_state = data.heater_state;
    preset.data.fan_speed = data.fan_speed > 0 ? data.fan_speed : this->traits_.max_fan_speed;
  } else {
    TION_LOGD(TAG, "Setup preset '%s': %s", name, PresetDataStr(data, false).c_str());
    this->presets_.push_back({.name = name, .data = data});
  }
}

#ifdef TION_ENABLE_PI_CONTROLLER
void TionApiBase::set_auto_pi_data(float kp, float ti, int db) {
  if (db < 0) {
    TION_LOGW(TAG, "Invalid db=%d, clamping to 0", db);
    db = 0;
  }
  if (kp > 0.0f && ti > 0.0f) {
    this->custom_kp_ = kp;
    this->custom_ti_ = ti;
    this->custom_db_ = db;
    this->auto_pi_profile_ = AutoPIProfile::CUSTOM;
    this->auto_pi_dirty_ = false;
    this->auto_pi_.reset(kp, ti, db);
    this->auto_pi_active_ = false;
    this->notify_auto_state_();
  } else {
    TION_LOGW(TAG, "Invalid Kp=%.04f or Ti=%.04f", kp, ti);
  }
}

void TionApiBase::set_auto_pi_custom_data(float kp, float ti, int db) {
  if (db < 0) {
    TION_LOGW(TAG, "Invalid db=%d, clamping to 0", db);
    db = 0;
  }
  if (kp > 0.0f && ti > 0.0f) {
    this->custom_kp_ = kp;
    this->custom_ti_ = ti;
    this->custom_db_ = db;
    if (this->auto_pi_profile_ == AutoPIProfile::CUSTOM) {
      this->recompute_auto_pi_(true);
    }
  } else {
    TION_LOGW(TAG, "Invalid custom Kp=%.04f or Ti=%.04f", kp, ti);
  }
}

void TionApiBase::set_auto_pi_profile(AutoPIProfile profile) {
  this->auto_pi_profile_ = profile;
  this->recompute_auto_pi_(true);
}

void TionApiBase::set_auto_room_volume(uint16_t volume) {
  const uint16_t clamped = std::clamp<uint16_t>(volume, TION_AUTO_MIN_ROOM_VOLUME, TION_AUTO_MAX_ROOM_VOLUME);
  if (clamped != volume) {
    TION_LOGW(TAG, "Room volume %u m3 out of range [%u..%u], clamping to %u", volume, TION_AUTO_MIN_ROOM_VOLUME,
              TION_AUTO_MAX_ROOM_VOLUME, clamped);
  }
  this->auto_room_volume_ = clamped;
  if (this->auto_pi_profile_ == AutoPIProfile::AUTO || this->auto_pi_dirty_) {
    this->recompute_auto_pi_(true);
  } else {
    this->notify_auto_state_();
  }
}

bool TionApiBase::set_auto_prod(const uint8_t *prod, size_t count) {
  const uint8_t max_spd = this->traits_.max_fan_speed;
  if (prod == nullptr || count != max_spd || max_spd < 2 || max_spd > 6) {
    TION_LOGW(TAG, "Invalid auto productivity table size %zu (expected %u)", count, max_spd);
    return false;
  }
  if (prod[0] == 0) {
    TION_LOGW(TAG, "Invalid auto productivity[1]=0, must be > 0");
    return false;
  }
  for (size_t i = 1; i < count; i++) {
    if (prod[i] < prod[i - 1] + 2) {
      TION_LOGW(TAG, "Invalid auto productivity: step must be >= 2 m3/h (%u vs %u at speed %zu)", prod[i],
                prod[i - 1], i + 1);
      return false;
    }
  }
  this->custom_auto_prod_[0] = 0;
  for (size_t i = 0; i < count; i++) {
    this->custom_auto_prod_[i + 1] = prod[i];
  }
  this->traits_.auto_prod = this->custom_auto_prod_;
  if (this->auto_max_fan_speed_ > 0) {
    this->auto_pi_.set_min(this->traits_.auto_prod[this->auto_min_fan_speed_]);
    this->auto_pi_.set_max(this->traits_.auto_prod[this->auto_max_fan_speed_]);
  }
  this->recompute_auto_pi_(true);
  return true;
}

void TionApiBase::auto_pi_init() {
  if (this->auto_pi_dirty_) {
    this->recompute_auto_pi_(false);
  }
}

void TionApiBase::recompute_auto_pi_(bool notify) {
  float kp = this->custom_kp_;
  float ti = this->custom_ti_;
  int db = this->custom_db_;

  if (this->auto_pi_profile_ == AutoPIProfile::AUTO) {
    const uint8_t max_spd = this->traits_.max_fan_speed;
    const uint8_t *prod = this->traits_.auto_prod;
    if (prod != nullptr && max_spd >= 2 && prod[max_spd] > 0) {
      // Model v2.2: s_cap is computed strictly from static traits_.auto_prod (never depends on max_fan_speed)
      const float q_max = static_cast<float>(prod[max_spd]);
      uint8_t cap_idx = max_spd;
      for (uint8_t i = 2; i <= max_spd; i++) {
        if (static_cast<float>(prod[i]) >= 0.58f * q_max) {
          cap_idx = i;
          break;
        }
      }
      const float v_up_cap = static_cast<float>(prod[cap_idx - 1]) +
                             0.25f * static_cast<float>(prod[cap_idx] - prod[cap_idx - 1]);
      const float q1 = static_cast<float>(prod[1]);
      const float q2 = static_cast<float>(prod[2]);
      const float dv_active = std::max(v_up_cap - q1, 10.0f);
      const float kp_base = dv_active / 210.0f;

      const float vol = static_cast<float>(
          std::clamp<uint16_t>(this->auto_room_volume_, TION_AUTO_MIN_ROOM_VOLUME, TION_AUTO_MAX_ROOM_VOLUME));
      const float ach2 = std::max(q2, 10.0f) / std::max(vol, 8.0f);
      const float f_vol = std::clamp(std::pow(1.0f / ach2, 0.35f), 0.55f, 1.45f);

      const float sp_eff = (this->auto_setpoint_ >= TION_AUTO_MIN_SETPOINT)
                               ? static_cast<float>(this->auto_setpoint_)
                               : 780.0f;
      const float f_sp = std::clamp(std::pow(360.0f / std::max(sp_eff - 420.0f, 120.0f), 0.25f), 0.80f, 1.25f);

      const float sigma_n = this->auto_noise_sigma_;
      const float f_noise = std::clamp(std::pow(2.1f / std::max(sigma_n, 2.1f), 0.55f), 0.55f, 1.0f);

      const float f_min0 = (this->auto_min_fan_speed_ == 0) ? (1.0f + 0.35f * (q1 / dv_active)) : 1.0f;

      const float kp_raw = kp_base * f_vol * f_sp * f_noise * f_min0;
      const float kp_step_cap = std::max(0.06f * (q2 - q1), 0.10f);
      kp = std::clamp(std::min(kp_raw, kp_step_cap), 0.08f, 0.36f);

      const float dq_active = std::max(q2 - q1, 4.0f);
      const float f_ti_min0 = (this->auto_min_fan_speed_ == 0) ? 0.80f : 1.0f;
      ti = std::clamp((66.0f / std::sqrt(dq_active)) * f_ti_min0, 10.0f, 24.0f);

      db = std::clamp(static_cast<int>(std::lround(2.2f * sigma_n)), 4, 6);

      kp = std::round(kp * 1000.0f) * 0.001f;
      ti = std::round(ti * 10.0f) * 0.1f;
    } else {
      kp = TION_AUTO_KP;
      ti = TION_AUTO_TI;
      db = TION_AUTO_DB;
    }
  }

  this->auto_pi_dirty_ = false;
  const bool changed =
      (kp != this->auto_pi_.get_kp()) || (ti != this->auto_pi_.get_ti()) || (db != this->auto_pi_.get_db());
  this->auto_pi_.reconfigure(kp, ti, db);
  if (changed) {
    TION_LOGI(TAG, "Auto PI [%s]: kp=%.3f, ti=%.1f, db=%d (vol=%u m3, sp=%d, min=%u)",
              this->auto_pi_profile_ == AutoPIProfile::AUTO ? "Auto" : "Custom", kp, ti, db, this->auto_room_volume_,
              this->auto_setpoint_, this->auto_min_fan_speed_);
  }
  if (notify) {
    this->notify_auto_state_();
  }
}
#endif

void TionApiBase::notify_auto_state_() {
  // сначала уведомим все сущности об изменениях, но только если состояние уже получено от бризера
  if (this->on_state_ && this->state_.is_initialized()) {
    this->on_state_(this->state_, 0);
  }
}

void TionApiBase::set_auto_min_fan_speed(uint8_t auto_min_fan_speed) {
  if (auto_min_fan_speed > this->traits_.max_fan_speed - 1) {
    TION_LOGW(TAG, "Invalid min fan speed %u", auto_min_fan_speed);
    return;
  }
  const uint8_t prev_min = this->auto_min_fan_speed_;
  this->auto_min_fan_speed_ = auto_min_fan_speed;
  TION_LOGD(TAG, "New auto min fan speed: %u", this->auto_min_fan_speed_);

  if (auto_min_fan_speed >= this->auto_max_fan_speed_) {
    this->auto_max_fan_speed_ = auto_min_fan_speed + 1;
    TION_LOGD(TAG, "Fix auto max fan speed: %u", this->auto_max_fan_speed_);
  }

  const bool min_zero_crossed = (prev_min == 0) != (this->auto_min_fan_speed_ == 0);
  this->auto_update_fan_speed_(min_zero_crossed);
}

void TionApiBase::set_auto_max_fan_speed(uint8_t auto_max_fan_speed) {
  if (auto_max_fan_speed < 1 || auto_max_fan_speed > this->traits_.max_fan_speed) {
    TION_LOGW(TAG, "Invalid max fan speed %u", auto_max_fan_speed);
    return;
  }

  const uint8_t prev_min = this->auto_min_fan_speed_;
  this->auto_max_fan_speed_ = auto_max_fan_speed;
  TION_LOGD(TAG, "New auto max fan speed: %u", this->auto_max_fan_speed_);

  if (auto_max_fan_speed <= this->auto_min_fan_speed_) {
    this->auto_min_fan_speed_ = auto_max_fan_speed - 1;
    TION_LOGD(TAG, "Fix auto min fan speed: %u", this->auto_min_fan_speed_);
  }

  const bool min_zero_crossed = (prev_min == 0) != (this->auto_min_fan_speed_ == 0);
  this->auto_update_fan_speed_(min_zero_crossed);
}

void TionApiBase::auto_update_fan_speed_(bool min_zero_crossed) {
#ifdef TION_ENABLE_PI_CONTROLLER
  if (this->traits_.auto_prod != nullptr) {
    this->auto_pi_.set_min(this->traits_.auto_prod[this->auto_min_fan_speed_]);
    this->auto_pi_.set_max(this->traits_.auto_prod[this->auto_max_fan_speed_]);
  }
  if (!this->auto_pi_active_) {
    this->auto_pi_.reset();
  }
  if ((min_zero_crossed && this->auto_pi_profile_ == AutoPIProfile::AUTO) || this->auto_pi_dirty_) {
    this->recompute_auto_pi_(false);
  }
#else
  (void) min_zero_crossed;
#endif
  TION_LOGD(TAG, "Auto update settings min: %u, max: %u, setpoint: %u", this->auto_min_fan_speed_,
            this->auto_max_fan_speed_, this->auto_setpoint_);
  this->notify_auto_state_();
  if (this->auto_update_func_) {
    this->auto_update_func_(0);
  }
}

void TionApiBase::set_auto_setpoint(uint16_t setpoint) {
  this->auto_setpoint_ = setpoint;
  if (this->auto_update_func_) {
    this->auto_reset();
    return;
  }
#ifdef TION_ENABLE_PI_CONTROLLER
  if (this->auto_pi_profile_ == AutoPIProfile::AUTO || this->auto_pi_dirty_) {
    this->recompute_auto_pi_(true);
  } else {
    this->notify_auto_state_();
  }
#else
  this->notify_auto_state_();
#endif
}

void TionApiBase::auto_reset() {
  TION_LOGD(TAG, "Auto update settings min: %u, max: %u, setpoint: %u", this->auto_min_fan_speed_,
            this->auto_max_fan_speed_, this->auto_setpoint_);
  this->notify_auto_state_();
  // потом уведомим авто-режим
  // здесь не проверяем auto_state, чтобы когда он включится все уже было готово
  if (this->auto_update_func_) {
    this->auto_update_func_(0);
  } else {
#ifdef TION_ENABLE_PI_CONTROLLER
    this->auto_pi_.reset();
    this->auto_pi_active_ = false;
#endif
  }
}

bool TionApiBase::auto_update(uint16_t current, TionStateCall *call) {
  // нативным авто-режимом управляет само устройство
  if (!this->state_.auto_state || this->traits_.supports_native_auto) {
#ifdef TION_ENABLE_PI_CONTROLLER
    this->auto_pause_check_();
#endif
    return false;
  }

  // режим турбо имеет приоритет
  if (this->is_boost_running()) {
#ifdef TION_ENABLE_PI_CONTROLLER
    this->auto_pause_check_();
#endif
    return false;
  }

  if (call == nullptr) {
    INVALID_STATE_CALL();
    return false;
  }

  if (current == 0 || current > 5000 || (this->auto_update_func_ && current < TION_AUTO_MIN_SETPOINT)) {
    TION_LOGD(TAG, "Invalid co2 level: %u", current);
    return false;
  }

  uint8_t fan_speed = this->state_.get_fan_speed();

  TION_LOGD(TAG, "Auto cur fan speed %u, new co2 %u ppm", fan_speed, current);

  if (this->auto_update_func_) {
    fan_speed = this->auto_update_func_(current);
    if (fan_speed < this->auto_min_fan_speed_) {
      fan_speed = this->auto_min_fan_speed_;
    } else if (fan_speed > this->auto_max_fan_speed_) {
      fan_speed = this->auto_max_fan_speed_;
    }
  } else {
#ifdef TION_ENABLE_PI_CONTROLLER
    // Bound only the PI input. Keep the original reading available for diagnostics.
    fan_speed = this->auto_pi_update_(std::max<uint16_t>(current, TION_AUTO_MIN_SETPOINT));
#endif
  }

  if (fan_speed == this->state_.get_fan_speed()) {
    return false;
  }

  TION_LOGD(TAG, "Auto new fan speed %u", fan_speed);
  // для понимания, что переключение было из авто-режима, всегда выставляем авто
  call->set_auto_state(true);
  call->set_fan_speed(fan_speed);
  if (fan_speed > 0) {
    call->set_power_state(true);
  }
  return true;
}

#ifdef TION_ENABLE_PI_CONTROLLER
void TionApiBase::auto_pause_check_() {
  if ((!this->state_.auto_state || this->is_boost_running()) && this->auto_pi_active_) {
    TION_LOGD(TAG, "Reset PI state on auto pause/boost");
    this->auto_pi_.reset();
    this->auto_pi_active_ = false;
  }
}

uint8_t TionApiBase::auto_pi_update_(uint16_t current) {
  if (this->auto_pi_dirty_) {
    this->recompute_auto_pi_(false);
  }
  this->auto_pi_active_ = true;
  const float rate = this->auto_pi_.update(this->auto_setpoint_, current);
  TION_LOGV(TAG, "Auto PI rate: %.2f", rate);
  if (rate > 0.0f) {
    const uint8_t cur_speed = this->state_.get_fan_speed();
    constexpr float HYSTERESIS_UP_RATIO = 0.25f;    // +25% шага для перехода вверх
    constexpr float HYSTERESIS_DOWN_RATIO = 0.10f;  // -10% шага для удержания текущей ступени

    // приводим m^3/h в скорость вентиляции с асимметричным пропорциональным гистерезисом
    for (auto i = this->traits_.max_fan_speed; i > 0; i--) {
      const float base = this->traits_.auto_prod[i - 1];
      const float step = this->traits_.auto_prod[i] - base;
      float test = base;

      if (i > cur_speed) {
        // переход на более высокую скорость: требуем запас +25% от шага ступени
        test += step * HYSTERESIS_UP_RATIO;
      } else {
        // удержание текущей (или более низкой) скорости: сбрасываем только при падении ниже -10% шага
        test -= step * HYSTERESIS_DOWN_RATIO;
        // не позволяем порогу удержания ступени min_speed+1 упасть ниже минимального расхода min_speed,
        // иначе rate, зажатый снизу v_oa_min, никогда не вернёт вентилятор на min_speed
        if (i == this->auto_min_fan_speed_ + 1) {
          test = std::max(test, static_cast<float>(this->traits_.auto_prod[this->auto_min_fan_speed_]) + 0.5f);
        }
      }

      if (rate > test) {
        // отсечем нижний предел
        if (i < this->auto_min_fan_speed_) {
          return this->auto_min_fan_speed_;
        }
        // отсечем верхний предел
        if (i > this->auto_max_fan_speed_) {
          return this->auto_max_fan_speed_;
        }
        // gotcha
        return i;
      }
    }
  }
  // При min_fan_speed = 0 не выключаем работающий вентилятор, пока CO2 выше уставки
  if (this->auto_min_fan_speed_ == 0 && this->state_.get_fan_speed() > 0 && this->auto_setpoint_ > 0 &&
      current > static_cast<uint16_t>(this->auto_setpoint_)) {
    return 1;
  }
  // не нашли подходящего значения, работаем по-минимуму
  return this->auto_min_fan_speed_;
}
#endif

bool TionApiBase::auto_is_valid() const {
  return !!this->auto_update_func_
#ifdef TION_ENABLE_PI_CONTROLLER
         || (this->auto_setpoint_ > TION_AUTO_MIN_SETPOINT && this->auto_min_fan_speed_ < this->auto_max_fan_speed_);
#endif
  ;
}

}  // namespace tion
}  // namespace dentra
