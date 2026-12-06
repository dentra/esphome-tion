#include <algorithm>
#include <cinttypes>
#include <cmath>

#include "log.h"
#include "utils.h"
#include "tion-api-iq.h"

namespace dentra {
namespace tion_iq {

static const char *const TAG = "tion-api-iq";

using tion::TionState;
using tion::TionStateCall;
using tion::tion_dev_info_t;

// значение PM2.5 во время прогрева датчика.
static constexpr uint16_t PM25_NOT_READY = 0x8000;
// предупреждение о замене фильтра, как у бризеров 3S и Lite.
static constexpr uint32_t FILTER_WARNING_DAYS = 30;

TionIqApi::TionIqApi() {
  this->traits_.supports_sound_state = true;
  this->traits_.supports_led_state = false;
  this->traits_.supports_work_time = true;
  this->traits_.supports_fan_time = true;
  this->traits_.supports_boost = false;
  this->traits_.supports_reset_filter = false;
  this->traits_.supports_native_auto = true;
  this->traits_.is_iq = true;
  this->traits_.max_fan_speed = 6;
  this->traits_.errors_decode = nullptr;
}

uint16_t TionIqApi::get_state_type() const { return FRAME_TYPE_STATE_RSP; }

void TionIqApi::read_frame(uint16_t frame_type, const void *frame_data, size_t frame_data_size) {
  if (frame_type == FRAME_TYPE_STATE_RSP) {
    using RawStateFrame = tioniq_raw_frame_t<tioniq_state_t>;
    if (frame_data_size != sizeof(RawStateFrame)) {
      TION_LOGW(TAG, "Incorrect state response data size: %zu", frame_data_size);
    } else {
      auto *frame = static_cast<const RawStateFrame *>(frame_data);
      TION_LOGD(TAG, "Response[%" PRIu32 "] State", frame->cmd_id);
      this->on_state_(frame->cmd_id, frame->data);
    }
    return;
  }

  if (frame_type == FRAME_TYPE_DEV_INFO_RSP) {
    if (frame_data_size != sizeof(tion_dev_info_t)) {
      TION_LOGW(TAG, "Incorrect device info response data size: %zu", frame_data_size);
    } else {
      TION_LOGD(TAG, "Response Device info");
      this->update_dev_info_(*static_cast<const tion_dev_info_t *>(frame_data));
    }
    return;
  }

  TION_LOGW(TAG, "Unsupported frame %04X: %s", frame_type, tion::hex_cstr(frame_data, frame_data_size));
}

bool TionIqApi::request_dev_info_() const {
  TION_LOGD(TAG, "Request Device info");
  return this->write_frame(FRAME_TYPE_DEV_INFO_REQ);
}

bool TionIqApi::request_state_() const {
  TION_LOGD(TAG, "Request State");
  return this->write_frame(FRAME_TYPE_STATE_REQ);
}

void TionIqApi::request_state() {
  if (this->state_.firmware_version == 0) {
    this->request_dev_info_();
  }
  this->request_state_();
}

void TionIqApi::reset_filter() { TION_LOGW(TAG, "Filter reset is not supported"); }

uint32_t TionIqApi::next_cmd_id_() {
  // устройство игнорирует команду с уже выполненным cmd_id
  uint32_t cmd_id = std::max(this->request_id_, this->last_rx_cmd_id_) + 1;
  if (cmd_id == 0) {
    cmd_id = 1;
  }
  this->request_id_ = cmd_id;
  this->tx_cmd_id_ = cmd_id;
  return cmd_id;
}

void TionIqApi::defer_call_(uint32_t timeout, std::function<void()> &&fn) {
  if (this->defer_) {
    this->defer_(timeout, std::move(fn));
  } else {
    fn();
  }
}

void TionIqApi::merge_pending_(const TionStateCall *call) {
  auto &pending = this->pending_;
  if (call->get_fan_speed().has_value()) {
    pending.set_fan_speed(*call->get_fan_speed());
  }
  if (call->get_power_state().has_value()) {
    pending.set_power_state(*call->get_power_state());
  }
  if (call->get_heater_state().has_value()) {
    pending.set_heater_state(*call->get_heater_state());
  }
  if (call->get_target_temperature().has_value()) {
    pending.set_target_temperature(*call->get_target_temperature());
  }
  if (call->get_sound_state().has_value()) {
    pending.set_sound_state(*call->get_sound_state());
  }
  if (call->get_led_state().has_value()) {
    pending.set_led_state(*call->get_led_state());
  }
  if (call->get_gate_position().has_value()) {
    pending.set_gate_position(*call->get_gate_position());
  }
  if (call->get_auto_state().has_value()) {
    pending.set_auto_state(*call->get_auto_state());
  }
#ifdef TION_ENABLE_IQ
  if (call->get_led_mode().has_value()) {
    pending.set_led_mode(*call->get_led_mode());
  }
  if (call->get_lock_state().has_value()) {
    pending.set_lock_state(*call->get_lock_state());
  }
#endif
}

void TionIqApi::flush_pending_() {
  if (this->phase_ != Phase::IDLE || !this->pending_.has_changes()) {
    return;
  }
  TION_LOGD(TAG, "Write pending changes");
  TionStateCall call = this->pending_;
  this->pending_.reset();
  this->write_state(&call);
}

// Есть ли в запросе изменения кроме включения питания.
static bool has_changes_except_power(const TionStateCall *call) {
  return call->get_fan_speed().has_value()              //-//
         || call->get_heater_state().has_value()        //-//
         || call->get_target_temperature().has_value()  //-//
         || call->get_sound_state().has_value()         //-//
         || call->get_led_state().has_value()           //-//
         || call->get_gate_position().has_value()       //-//
         || call->get_auto_state().has_value()          //-//
#ifdef TION_ENABLE_IQ
         || call->get_led_mode().has_value()    //-//
         || call->get_lock_state().has_value()  //-//
#endif
      ;
}

void TionIqApi::write_state(TionStateCall *call) {
  if (!this->state_.is_initialized()) {
    TION_LOGW(TAG, "State was not initialized");
    return;
  }

  if (this->phase_ != Phase::IDLE) {
    // команда будет отправлена после подтверждения текущей
    TION_LOGD(TAG, "Command is in progress, changes are postponed");
    this->merge_pending_(call);
    return;
  }

  const auto &cs = this->state_;
  const auto ns = this->make_write_state_(call);

  if (!cs.power_state && ns.power_state && has_changes_except_power(call)) {
    // при включении устройство восстанавливает предыдущие настройки,
    // поэтому сначала только включаем, а остальные изменения отправим после подтверждения
    TION_LOGD(TAG, "Wake up from standby");
    this->merge_pending_(call);
    auto ws = cs;
    ws.power_state = true;
    // фазу устанавливаем до отправки, ответ может быть получен до возврата из write_frame
    this->phase_ = Phase::WAKE;
    if (!this->send_state_(ws, nullptr)) {
      this->phase_ = Phase::IDLE;
      this->pending_.reset();
    }
    return;
  }

  this->phase_ = Phase::WAIT_ACK;
  if (!this->send_state_(ns, call)) {
    this->phase_ = Phase::IDLE;
  }
}

bool TionIqApi::send_state_(const TionState &state, [[maybe_unused]] const TionStateCall *call) {
  uint8_t led_mode = this->led_mode_;
  bool lock_state = this->lock_state_;
#ifdef TION_ENABLE_IQ
  if (call != nullptr) {
    if (call->get_led_mode().has_value()) {
      if (*call->get_led_mode() <= 3) {
        led_mode = *call->get_led_mode();
      } else {
        TION_LOGW(TAG, "Invalid led mode: %u", *call->get_led_mode());
      }
    }
    lock_state = call->get_lock_state().value_or(lock_state);
  }
#endif

  tioniq_raw_frame_t<tioniq_state_set_t> req{};
  req.cmd_id = this->next_cmd_id_();
  req.data.power_state = state.power_state;
  req.data.sound_state = state.sound_state;
  req.data.led_state = led_mode;
  req.data.lock_state = lock_state;
  req.data.ma_auto = state.auto_state;
  // таймер устройства не изменяем
  req.data.set_timer = false;
  req.data.timer = 0;
  // скорость 0 недопустима, в режиме ожидания устройство сообщает скорость 0
  req.data.fan_speed = state.fan_speed == 0 ? static_cast<uint8_t>(1) : state.fan_speed;

  TION_LOGD(TAG, "Request[%" PRIu32 "] Write state", req.cmd_id);
  TION_DUMP(TAG, "power: %s", ONOFF(req.data.power_state));
  TION_DUMP(TAG, "sound: %s", ONOFF(req.data.sound_state));
  TION_DUMP(TAG, "led  : %u", req.data.led_state);
  TION_DUMP(TAG, "lock : %s", ONOFF(req.data.lock_state));
  TION_DUMP(TAG, "auto : %s", ONOFF(req.data.ma_auto));
  TION_DUMP(TAG, "fan  : %u", req.data.fan_speed);
  return this->write_frame(FRAME_TYPE_STATE_SET, req);
}

void TionIqApi::on_state_(uint32_t cmd_id, const tioniq_state_t &state) {
  this->last_rx_cmd_id_ = cmd_id;

  switch (this->phase_) {
    case Phase::IDLE:
      this->update_state_(state);
      this->notify_state_(cmd_id);
      break;

    case Phase::WAKE:
      this->on_ack_(WAKE_DELAY);
      break;

    case Phase::WAIT_ACK:
      this->on_ack_(CONFIRM_DELAY);
      break;

    case Phase::WAIT_CONFIRM:
      if (!this->confirm_requested_) {
        // состояние запрошено до применения команды
        TION_LOGD(TAG, "Skip outdated state");
        break;
      }
      this->phase_ = Phase::IDLE;
      this->confirm_requested_ = false;
      this->update_state_(state);
      this->notify_state_(cmd_id);
      this->flush_pending_();
      break;
  }
}

void TionIqApi::on_ack_(uint32_t delay) {
  // ответ на команду содержит состояние до ее применения, поэтому состояние не обновляем
  TION_LOGD(TAG, "Command[%" PRIu32 "] accepted, confirm in %" PRIu32 " ms", this->tx_cmd_id_, delay);
  this->phase_ = Phase::WAIT_CONFIRM;
  this->confirm_requested_ = false;
  this->defer_call_(delay, [this]() { this->request_confirm_(); });
}

void TionIqApi::request_confirm_() {
  if (this->phase_ != Phase::WAIT_CONFIRM || this->confirm_requested_) {
    return;
  }
  this->confirm_requested_ = true;
  this->request_state_();
}

const char *TionIqApi::get_air_quality() const {
  if (std::isnan(this->pm25_)) {
    return "";
  }
  if (this->pm25_ <= 25) {
    return "good";
  }
  if (this->pm25_ <= 55) {
    return "medium";
  }
  return "bad";
}

void TionIqApi::update_dev_info_(const tion_dev_info_t &dev_info) {
  TION_LOGD(TAG, "Device type: %04" PRIX32, static_cast<uint32_t>(dev_info.device_type));
  this->state_.firmware_version = dev_info.firmware_version;
  this->state_.hardware_version = dev_info.hardware_version;
}

void TionIqApi::update_state_(const tioniq_state_t &state) {
  this->state_.initialized = true;

  this->state_.power_state = state.power_state;
  this->state_.sound_state = state.sound_state;
  this->state_.auto_state = state.ma_auto;
  this->state_.comm_source = state.ma_auto ? tion::CommSource::AUTO : tion::CommSource::USER;
  // в режиме ожидания устройство сообщает скорость 0, сохраняем последнюю известную
  if (state.fan_speed != 0) {
    this->state_.fan_speed = state.fan_speed;
  }
  this->state_.max_fan_speed = this->traits_.max_fan_speed;
  this->state_.work_time = state.work_time;
  this->state_.fan_time = state.fan_time;
  this->state_.filter_time_left = state.filter_time;
  this->state_.filter_state = state.filter_time / (24 * 3600) <= FILTER_WARNING_DAYS;

  this->led_mode_ = state.led_state;
  this->lock_state_ = state.lock_state;
  this->timer_ = state.timer_state ? state.timer : 0;
  this->pm25_ = state.pm_value == PM25_NOT_READY ? NAN : static_cast<float>(state.pm_value);
  this->voc_ = static_cast<float>(state.voc_value);

  this->dump_state_(state);
}

void TionIqApi::dump_state_(const tioniq_state_t &state) const {
  this->state_.dump(TAG, this->traits_);
  TION_DUMP(TAG, "led_mode    : %u", this->led_mode_);
  TION_DUMP(TAG, "lock        : %s", ONOFF(this->lock_state_));
  TION_DUMP(TAG, "timer       : %u h", this->timer_);
  TION_DUMP(TAG, "pm25        : %.0f", this->pm25_);
  TION_DUMP(TAG, "voc         : %.0f", this->voc_);
  TION_DUMP(TAG, "unknown2    : 0x%02X", state.unknown2);
}

}  // namespace tion_iq
}  // namespace dentra
