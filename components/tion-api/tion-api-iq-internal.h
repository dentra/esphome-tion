#pragma once

#include <cstddef>
#include <cstdint>

#include "tion-api-internal.h"

namespace dentra {
namespace tion_iq {

enum {
  FRAME_TYPE_STATE_SET = 0x3230,
  FRAME_TYPE_STATE_RSP = 0x3231,
  FRAME_TYPE_STATE_REQ = 0x3232,

  FRAME_TYPE_DEV_INFO_REQ = 0x3332,
  FRAME_TYPE_DEV_INFO_RSP = 0x3331,
};

#pragma pack(push, 1)

// Ответ на запрос состояния, 31 байт (Tion IQ 200, FW 0001).
// NOLINTNEXTLINE(readability-identifier-naming)
struct tioniq_state_t {
  struct {
    // Байт 0, бит 0.
    bool power_state : 1;
    // Байт 0, бит 1.
    bool sound_state : 1;
    // Байт 0, бит 2-3. принимает значения 0, 1, 2, 3.
    uint8_t led_state : 2;
    // Байт 0, бит 4. Блокировка кнопок.
    bool lock_state : 1;
    // Байт 0, бит 5-6.
    uint8_t unknown0_5_6 : 2;
    // Байт 0, бит 7. Переносится в команду как бит 7.
    bool unknown0_7 : 1;
  };
  struct {
    // Байт 1, бит 0. Индикатор необходимости замены фильтра.
    bool filter_state : 1;
    // Байт 1, бит 1. Подключение к MagicAir; в команде — бит 3.
    bool ma_connected : 1;
    // Байт 1, бит 2. Автоматический режим.
    bool ma_auto : 1;
    // Байт 1, бит 3. Таймер включён.
    bool timer_state : 1;
    // Байт 1, бит 4. Индикатор BioSafety.
    bool biosafety : 1;
    // Байт 1, бит 5-7.
    uint8_t unknown1_5_7 : 3;
  };
  // Байт 2. Максимальная скорость вентилятора.
  uint8_t max_fan_speed;
  // Байт 3.
  uint8_t fan_speed;
  // Байт 4. Таймер отключения в часах.
  uint8_t timer;
  // Байт 5-6. PM2.5 в мкг/м3, 0x8000 - датчик не готов.
  uint16_t pm_value;
  // Байт 7-8. Сырое значение VOC.
  uint16_t voc_value;
  // Байт 9-12. Время работы в секундах.
  uint32_t work_time;
  // Байт 13-16. Время работы вентилятора в секундах.
  uint32_t fan_time;
  // Байт 17-20. Оставшийся ресурс фильтра в секундах.
  uint32_t filter_time;
  // Байт 21-24. Второй счётчик ресурса фильтра в секундах.
  uint32_t filter_time_2;
  // Байт 25-26.
  uint16_t unknown25_26;
  // Байт 27-30. Битовая маска ошибок.
  uint32_t errors;
};

static_assert(sizeof(tioniq_state_t) == 31, "Invalid tioniq_state_t size");
static_assert(offsetof(tioniq_state_t, max_fan_speed) == 2, "Invalid tioniq_state_t::max_fan_speed offset");
static_assert(offsetof(tioniq_state_t, fan_speed) == 3, "Invalid tioniq_state_t::fan_speed offset");
static_assert(offsetof(tioniq_state_t, timer) == 4, "Invalid tioniq_state_t::timer offset");
static_assert(offsetof(tioniq_state_t, pm_value) == 5, "Invalid tioniq_state_t::pm_value offset");
static_assert(offsetof(tioniq_state_t, voc_value) == 7, "Invalid tioniq_state_t::voc_value offset");
static_assert(offsetof(tioniq_state_t, work_time) == 9, "Invalid tioniq_state_t::work_time offset");
static_assert(offsetof(tioniq_state_t, fan_time) == 13, "Invalid tioniq_state_t::fan_time offset");
static_assert(offsetof(tioniq_state_t, filter_time) == 17, "Invalid tioniq_state_t::filter_time offset");
static_assert(offsetof(tioniq_state_t, filter_time_2) == 21, "Invalid tioniq_state_t::filter_time_2 offset");
static_assert(offsetof(tioniq_state_t, unknown25_26) == 25, "Invalid tioniq_state_t::unknown25_26 offset");
static_assert(offsetof(tioniq_state_t, errors) == 27, "Invalid tioniq_state_t::errors offset");

// Запрос на изменение состояния, 8 байт.
// NOLINTNEXTLINE(readability-identifier-naming)
struct tioniq_state_set_t {
  struct {
    // Байт 0, бит 0.
    bool power_state : 1;
    // Байт 0, бит 1.
    bool sound_state : 1;
    // Байт 0, бит 2-3. принимает значения 0, 1, 2, 3.
    uint8_t led_state : 2;
    // Байт 0, бит 4. Блокировка кнопок.
    bool lock_state : 1;
    // Байт 0, бит 5-6.
    uint8_t unused0_5_6 : 2;
    // Байт 0, бит 7. Копируется из state.unknown0_7.
    bool unknown0_7 : 1;
  };
  struct {
    // Байт 1, бит 0. Сброс к заводским настройкам и перезагрузка.
    bool factory_reset : 1;
    // Байт 1, бит 1. Сброс ошибок.
    bool error_reset : 1;
    // Байт 1, бит 2. Сброс счётчика ресурса фильтра.
    bool filter_reset : 1;
    // Байт 1, бит 3. Подключение к MagicAir; копируется из state.ma_connected.
    bool ma_connected : 1;
    // Байт 1, бит 4. В отличие от ответа, здесь бит 4, а не 2.
    bool ma_auto : 1;
    // Байт 1, бит 5. 1 - применить значение timer, 0 - не изменять текущий таймер.
    bool set_timer : 1;
    // Байт 1, бит 6-7.
    uint8_t unused1_6_7 : 2;
  };
  // Байт 2.
  uint8_t fan_speed;
  // Байт 3. Таймер отключения в часах, учитывается только при set_timer=1.
  uint8_t timer;
  // Байт 4-7.
  uint8_t reserved[4];

  tioniq_state_set_t() = delete;
  tioniq_state_set_t(const tion::TionState &state, uint8_t led_state, bool lock_state, bool unknown0_7,
                     bool ma_connected)
      : power_state(state.power_state),
        sound_state(state.sound_state),
        led_state(led_state),
        lock_state(lock_state),
        unused0_5_6(0),
        unknown0_7(unknown0_7),
        factory_reset(false),
        error_reset(false),
        filter_reset(false),
        ma_connected(ma_connected),
        ma_auto(state.auto_state),
        set_timer(false),
        unused1_6_7(0),
        fan_speed(state.fan_speed == 0 ? static_cast<uint8_t>(1) : state.fan_speed),
        timer(0),
        reserved{} {}
};

static_assert(sizeof(tioniq_state_set_t) == 8, "Invalid tioniq_state_set_t size");
static_assert(offsetof(tioniq_state_set_t, fan_speed) == 2, "Invalid tioniq_state_set_t::fan_speed offset");
static_assert(offsetof(tioniq_state_set_t, timer) == 3, "Invalid tioniq_state_set_t::timer offset");
static_assert(offsetof(tioniq_state_set_t, reserved) == 4, "Invalid tioniq_state_set_t::reserved offset");

// Кадр состояния с идентификатором команды.
// В ответе cmd_id - идентификатор последней принятой устройством команды изменения состояния.
// NOLINTNEXTLINE(readability-identifier-naming)
template<class T> struct tioniq_raw_frame_t {
  uint32_t cmd_id;
  T data;
};

static_assert(sizeof(tioniq_raw_frame_t<tioniq_state_t>) == 35, "Invalid tioniq_raw_frame_t<tioniq_state_t> size");
static_assert(sizeof(tioniq_raw_frame_t<tioniq_state_set_t>) == 12,
              "Invalid tioniq_raw_frame_t<tioniq_state_set_t> size");

// NOLINTNEXTLINE(readability-identifier-naming)
struct tioniq_raw_state_set_req_t : tioniq_raw_frame_t<tioniq_state_set_t> {
  tioniq_raw_state_set_req_t(uint32_t cmd_id, const tion::TionState &state, uint8_t led_state, bool lock_state,
                             bool unknown0_7, bool ma_connected)
      : tioniq_raw_frame_t{cmd_id, tioniq_state_set_t(state, led_state, lock_state, unknown0_7, ma_connected)} {}
};

static_assert(sizeof(tioniq_raw_state_set_req_t) == 12, "Invalid tioniq_raw_state_set_req_t size");

#pragma pack(pop)

}  // namespace tion_iq
}  // namespace dentra
