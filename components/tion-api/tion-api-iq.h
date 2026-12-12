#pragma once

#include <cmath>
#include <functional>

#include "tion-api.h"
#include "tion-api-writer.h"
#include "tion-api-internal.h"
#include "tion-api-iq-internal.h"

namespace dentra {
namespace tion_iq {

/// API очистителя воздуха Tion IQ 200 поверх протокола BLE 4S/Lite (31 Б состояние, 8 Б запись).
///
/// Особенности прошивки (проверено на Tion IQ 200, FW 0001, HW 1):
///  - каждая команда записи должна нести новый ненулевой cmd_id (`max(request_id, last_rx_cmd_id) + 1`),
///    повтор с прежним cmd_id устройством игнорируется;
///  - немедленный ответ на команду записи содержит состояние до ее применения, актуальное состояние
///    публикуется только после отложенного подтверждающего запроса через 600 мс (CONFIRM_DELAY);
///  - при выходе из режима ожидания устройство восстанавливает прежние настройки, поэтому включение
///    с дополнительными параметрами выполняется в два шага (питание -> задержка 700 мс WAKE_DELAY -> параметры);
///  - таймер отключения меняется только при установленном флаге set_timer, команды отправляются
///    с set_timer=0, чтобы не сбрасывать и не перезаписывать таймер на устройстве;
///  - значение PM2.5 0x8000 возвращается при прогреве и в паузах опроса датчика: при включенном
///    питании удерживается последнее валидное значение, в режиме ожидания и до первого замера отдается NAN;
///  - состояние фильтра (filter_state) и индикатор BioSafety (biosafety) читаются из аппаратных флагов,
///    сброс ресурса фильтра выполняется установкой флага filter_reset.
class TionIqApi : public tion::TionApiBase, public tion::TionApiWriter {
 public:
  /// Задержка запроса состояния после ответа на команду изменения состояния, мс.
  static constexpr uint32_t CONFIRM_DELAY = 600;
  /// Задержка запроса состояния после ответа на команду включения из режима ожидания, мс.
  static constexpr uint32_t WAKE_DELAY = 700;

  /// Отложенный вызов функции fn через timeout мс.
  using defer_type = std::function<void(uint32_t timeout, std::function<void()> &&fn)>;

  TionIqApi();

  void read_frame(uint16_t frame_type, const void *frame_data, size_t frame_data_size);

  uint16_t get_state_type() const;

  /// Устанавливает функцию отложенного вызова, без нее вызов выполняется немедленно.
  void set_defer(defer_type &&defer) { this->defer_ = std::move(defer); }
  /// Устанавливает таймаут ожидания ответа на команду, мс (0 - без таймаута).
  void set_command_timeout(uint32_t timeout) { this->command_timeout_ = timeout; }

  void request_state() override;
  void write_state(tion::TionStateCall *call) override;
  void reset_filter() override;

  /// PM2.5, мкг/м3. NAN если датчик еще не готов.
  float get_pm25() const { return this->pm25_; }
  /// VOC, сырое значение.
  float get_voc() const { return this->voc_; }
  /// Качество воздуха по PM2.5: good, medium, bad или пустая строка если датчик еще не готов.
  const char *get_air_quality() const;
  /// Режим подсветки 0..3.
  uint8_t get_led_mode() const { return this->led_mode_; }
  /// Блокировка кнопок.
  bool get_lock_state() const { return this->lock_state_; }
  /// Индикатор BioSafety.
  bool get_biosafety() const { return this->biosafety_; }

  /// Выполняется ли команда изменения состояния.
  bool is_busy() const { return this->phase_ != Phase::IDLE; }

 protected:
  enum class Phase : uint8_t {
    // нет команд в процессе выполнения.
    IDLE,
    // отправлена команда включения из режима ожидания, ожидается ответ.
    WAKE,
    // отправлена команда изменения состояния, ожидается ответ.
    WAIT_ACK,
    // получен ответ на команду, ожидается подтверждение применения.
    WAIT_CONFIRM,
  };

  defer_type defer_{};
  uint32_t command_timeout_{};

  float pm25_{NAN};
  float voc_{NAN};
  uint8_t led_mode_{};
  bool lock_state_{};
  bool biosafety_{};
  bool unknown0_7_{};
  bool ma_connected_{};
  // таймер отключения устройства в часах, только для диагностики.
  uint8_t timer_{};

  Phase phase_{Phase::IDLE};
  // запрос подтверждения отправлен.
  bool confirm_requested_{};
  // выполняется первый шаг выхода из режима ожидания.
  bool waking_{};
  // отложенный сброс ресурса фильтра во время выполнения команды.
  bool pending_filter_reset_{};
  // cmd_id последнего полученного состояния.
  uint32_t last_rx_cmd_id_{};
  // cmd_id последней отправленной команды.
  uint32_t tx_cmd_id_{};
  // изменения, накопленные во время выполнения команды.
  tion::TionStateCall pending_{this};

  bool request_dev_info_() const;
  bool request_state_() const;

  uint32_t next_cmd_id_();
  void defer_call_(uint32_t timeout, std::function<void()> &&fn);
  void schedule_timeout_(uint32_t cmd_id);
  void on_command_timeout_(uint32_t cmd_id);
  void merge_pending_(const tion::TionStateCall *call);
  void flush_pending_();
  bool send_state_(const tion::TionState &state, const tion::TionStateCall *call);
  void on_state_(uint32_t cmd_id, const tioniq_state_t &state);
  void on_ack_(uint32_t delay);
  void request_confirm_();

  void update_state_(const tioniq_state_t &state);
  void update_dev_info_(const tion::tion_dev_info_t &dev_info);
  void dump_state_() const;
};

}  // namespace tion_iq
}  // namespace dentra
