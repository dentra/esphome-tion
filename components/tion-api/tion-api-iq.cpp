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

TionIqApi::TionIqApi() {
  this->traits_.supports_sound_state = true;
  this->traits_.supports_led_state = false;
  this->traits_.supports_work_time = true;
  this->traits_.supports_fan_time = true;
  this->traits_.supports_boost = false;
  this->traits_.supports_reset_filter = true;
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

void TionIqApi::reset_filter() {
  if (!this->state_.is_initialized()) {
    TION_LOGW(TAG, "State was not initialized");
    return;
  }

  if (this->phase_ != Phase::IDLE) {
    TION_LOGD(TAG, "Command is in progress, filter reset is postponed");
    this->pending_filter_reset_ = true;
    return;
  }

  tioniq_raw_state_set_req_t req(this->next_cmd_id_(), this->state_, this->led_mode_, this->lock_state_,
                                 this->unknown0_7_, this->ma_connected_);
  req.data.filter_reset = true;

  TION_LOGD(TAG, "Request[%" PRIu32 "] Reset filter", req.cmd_id);
  this->phase_ = Phase::WAIT_ACK;
  this->waking_ = false;
  if (!this->write_frame(FRAME_TYPE_STATE_SET, req)) {
    this->phase_ = Phase::IDLE;
  } else if (this->phase_ == Phase::WAIT_ACK) {
    this->schedule_timeout_(this->tx_cmd_id_);
  }
}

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

void TionIqApi::schedule_timeout_(uint32_t cmd_id) {
  if (this->defer_ && this->command_timeout_ > 0) {
    this->defer_(this->command_timeout_, [this, cmd_id]() { this->on_command_timeout_(cmd_id); });
  }
}

void TionIqApi::on_command_timeout_(uint32_t cmd_id) {
  if (this->phase_ == Phase::IDLE || this->tx_cmd_id_ != cmd_id) {
    return;
  }
  TION_LOGW(TAG, "Command[%" PRIu32 "] timed out, resetting state", cmd_id);
  this->phase_ = Phase::IDLE;
  this->waking_ = false;
  this->confirm_requested_ = false;
  this->pending_filter_reset_ = false;
  this->pending_.reset();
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
  if (this->phase_ != Phase::IDLE) {
    return;
  }
  if (this->pending_filter_reset_) {
    this->pending_filter_reset_ = false;
    this->reset_filter();
    return;
  }
  if (!this->pending_.has_changes()) {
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
    this->waking_ = true;
    if (!this->send_state_(ws, nullptr)) {
      this->phase_ = Phase::IDLE;
      this->waking_ = false;
      this->pending_.reset();
    } else if (this->phase_ == Phase::WAKE) {
      this->schedule_timeout_(this->tx_cmd_id_);
    }
    return;
  }

  this->phase_ = Phase::WAIT_ACK;
  this->waking_ = false;
  if (!this->send_state_(ns, call)) {
    this->phase_ = Phase::IDLE;
  } else if (this->phase_ == Phase::WAIT_ACK) {
    this->schedule_timeout_(this->tx_cmd_id_);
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

  const tioniq_raw_state_set_req_t req(this->next_cmd_id_(), state, led_mode, lock_state, this->unknown0_7_,
                                       this->ma_connected_);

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
  // В ответе на запись и при последующем опросе ожидаем cmd_id этой команды.
  if (this->phase_ != Phase::IDLE && cmd_id != this->tx_cmd_id_) {
    TION_LOGD(TAG, "Skip state[%" PRIu32 "], waiting for command[%" PRIu32 "]", cmd_id, this->tx_cmd_id_);
    return;
  }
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

    case Phase::WAIT_CONFIRM: {
      if (!this->confirm_requested_) {
        // состояние запрошено до применения команды
        TION_LOGD(TAG, "Skip outdated state");
        break;
      }
      const bool was_waking = this->waking_;
      this->phase_ = Phase::IDLE;
      this->waking_ = false;
      this->confirm_requested_ = false;
      this->update_state_(state);
      this->notify_state_(cmd_id);
      if (was_waking && !this->state_.power_state) {
        TION_LOGW(TAG, "Wake up did not turn device on, dropping pending changes");
        this->pending_filter_reset_ = false;
        this->pending_.reset();
      } else {
        this->flush_pending_();
      }
      break;
    }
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
  const uint32_t cmd_id = this->tx_cmd_id_;
  this->confirm_requested_ = true;
  this->request_state_();
  if (this->phase_ == Phase::WAIT_CONFIRM && this->tx_cmd_id_ == cmd_id) {
    this->schedule_timeout_(cmd_id);
  }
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
  TION_LOGD(TAG, "Device type: %04X:%04X", static_cast<unsigned>(dev_info.device_type),
            static_cast<unsigned>(dev_info.device_subtype));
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
  this->state_.max_fan_speed = state.max_fan_speed != 0 ? state.max_fan_speed : this->traits_.max_fan_speed;
  this->state_.work_time = state.work_time;
  this->state_.fan_time = state.fan_time;
  this->state_.filter_time_left = state.filter_time;
  this->state_.filter_state = state.filter_state;
  this->state_.errors = state.errors;

  this->led_mode_ = state.led_state;
  this->lock_state_ = state.lock_state;
  this->biosafety_ = state.biosafety;
  this->unknown0_7_ = state.unknown0_7;
  this->ma_connected_ = state.ma_connected;
  this->timer_ = state.timer_state ? state.timer : 0;
  if (!state.power_state) {
    this->pm25_ = NAN;
  } else if (state.pm_value != PM25_NOT_READY) {
    this->pm25_ = static_cast<float>(state.pm_value);
  }
  // Сырое значение без фильтрации: на IQ 200 датчика VOC нет (всегда 0),
  // поведение IQ 400 в standby и при прогреве на устройстве не проверено.
  this->voc_ = static_cast<float>(state.voc_value);

  this->dump_state_();
}

void TionIqApi::dump_state_() const {
  this->state_.dump(TAG, this->traits_);
  TION_DUMP(TAG, "led_mode    : %u", this->led_mode_);
  TION_DUMP(TAG, "lock        : %s", ONOFF(this->lock_state_));
  TION_DUMP(TAG, "biosafety   : %s", ONOFF(this->biosafety_));
  TION_DUMP(TAG, "ma_connected: %s", ONOFF(this->ma_connected_));
  TION_DUMP(TAG, "timer       : %u h", this->timer_);
  TION_DUMP(TAG, "pm25        : %.0f", this->pm25_);
  TION_DUMP(TAG, "voc         : %.0f", this->voc_);
}

}  // namespace tion_iq
}  // namespace dentra
