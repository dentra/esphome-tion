#pragma once

#include <cstddef>
#include <cstdint>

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
    // Байт 0, бит 5-7.
    uint8_t unknown0_5_7 : 3;
  };
  struct {
    // Байт 1, бит 0-1.
    uint8_t unknown1_0_1 : 2;
    // Байт 1, бит 2.
    bool ma_auto : 1;
    // Байт 1, бит 3.
    bool timer_state : 1;
    // Байт 1, бит 4-7.
    uint8_t unknown1_4_7 : 4;
  };
  // Байт 2.
  uint8_t unknown2;
  // Байт 3.
  uint8_t fan_speed;
  // Байт 4. Таймер отключения в часах.
  uint8_t timer;
  // Байт 5-6. PM2.5 в мкг/м3, 0x8000 - датчик не готов.
  uint16_t pm_value;
  // Байт 7-8.
  uint16_t voc_value;
  // Байт 9-12. Время работы в секундах.
  uint32_t work_time;
  // Байт 13-16. Время работы вентилятора в секундах.
  uint32_t fan_time;
  // Байт 17-20. Оставшийся ресурс фильтра в секундах.
  uint32_t filter_time;
  // Байт 21-30.
  uint8_t reserved[10];
};

static_assert(sizeof(tioniq_state_t) == 31, "Invalid tioniq_state_t size");
static_assert(offsetof(tioniq_state_t, unknown2) == 2, "Invalid tioniq_state_t::unknown2 offset");
static_assert(offsetof(tioniq_state_t, fan_speed) == 3, "Invalid tioniq_state_t::fan_speed offset");
static_assert(offsetof(tioniq_state_t, timer) == 4, "Invalid tioniq_state_t::timer offset");
static_assert(offsetof(tioniq_state_t, pm_value) == 5, "Invalid tioniq_state_t::pm_value offset");
static_assert(offsetof(tioniq_state_t, voc_value) == 7, "Invalid tioniq_state_t::voc_value offset");
static_assert(offsetof(tioniq_state_t, work_time) == 9, "Invalid tioniq_state_t::work_time offset");
static_assert(offsetof(tioniq_state_t, fan_time) == 13, "Invalid tioniq_state_t::fan_time offset");
static_assert(offsetof(tioniq_state_t, filter_time) == 17, "Invalid tioniq_state_t::filter_time offset");
static_assert(offsetof(tioniq_state_t, reserved) == 21, "Invalid tioniq_state_t::reserved offset");

// Запрос на изменение состояния, 10 байт.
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
    // Байт 0, бит 5-7.
    uint8_t reserved0_5_7 : 3;
  };
  struct {
    // Байт 1, бит 0-3.
    uint8_t reserved1_0_3 : 4;
    // Байт 1, бит 4. В отличие от ответа, здесь бит 4, а не 2.
    bool ma_auto : 1;
    // Байт 1, бит 5. 1 - применить значение timer, 0 - не изменять текущий таймер.
    bool set_timer : 1;
    // Байт 1, бит 6-7.
    uint8_t reserved1_6_7 : 2;
  };
  // Байт 2.
  uint8_t fan_speed;
  // Байт 3. Таймер отключения в часах, учитывается только при set_timer=1.
  uint8_t timer;
  // Байт 4-9.
  uint8_t reserved[6];
};

static_assert(sizeof(tioniq_state_set_t) == 10, "Invalid tioniq_state_set_t size");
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
static_assert(sizeof(tioniq_raw_frame_t<tioniq_state_set_t>) == 14,
              "Invalid tioniq_raw_frame_t<tioniq_state_set_t> size");

#pragma pack(pop)

}  // namespace tion_iq
}  // namespace dentra
