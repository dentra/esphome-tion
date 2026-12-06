"""E2E-тесты Tion IQ 200 поверх эмулятора UART."""

import asyncio
import math
import struct

from conftest import Bench, Device
from emu import Iq200Emulator, TionIqState

# flash_write_interval в E2E-сборке равен 1s
PREFS_SYNC = 2.5


def iq_power_loss(emu: Iq200Emulator) -> None:
    """Сброс состояния устройства после потери питания: режим ожидания, счетчики сохранены."""
    emu.state = TionIqState(
        power_state=False,
        ma_auto=False,
        fan_speed=0,
        work_time=emu.state.work_time,
        fan_time=emu.state.fan_time,
        filter_time=emu.state.filter_time,
    )
    emu.frames.clear()


async def test_state_is_published(device: Device) -> None:
    """Публикация базового состояния, версий прошивки/железа, PM2.5, VOC и отсутствие climate."""
    emu = device.emuiq
    emu.state.fan_speed = 3
    emu.state.pm_value = 35
    emu.state.voc_value = 42

    await device.wait_for(lambda: device.value("sensor.iq_fan_speed") == 3, what="iq fan speed 3")
    await device.wait_for(lambda: device.value("sensor.iq_pm2_5") == 35.0, what="iq pm2.5 35")
    assert device.value("sensor.iq_voc") == 42.0
    assert device.value("text_sensor.iq_air_quality") == "medium"
    assert device.value("text_sensor.iq_firmware_version") == "0001"
    assert device.value("text_sensor.iq_hardware_version") == "0001"
    assert device.value("binary_sensor.iq_state") is False
    assert device.state("fan.iq_fan").state is True
    assert device.state("fan.iq_fan").speed_level == 3
    assert "climate.iq_climate" not in device.entities


async def test_fan_and_native_auto(device: Device) -> None:
    """Управление через fan и нативный авто-режим (в т.ч. сохранение auto при включении)."""
    emu = device.emuiq
    fan = device.entity("fan.iq_fan")
    assert fan.supported_speed_count == 6

    # Включение нативного авто-режима
    device.client.switch_command(device.key("switch.iq_auto"), True)
    await device.wait_for(lambda: emu.state.ma_auto, what="native auto on")
    await device.wait_for(lambda: device.value("switch.iq_auto") is True, what="switch auto on")

    # Ручная установка скорости, совпадающей с текущей, все равно выключает авто-режим
    current_speed = emu.state.fan_speed
    device.client.fan_command(fan.key, speed_level=current_speed)
    await device.wait_for(lambda: not emu.state.ma_auto, what="native auto off on equal manual speed")
    await device.wait_for(lambda: device.value("switch.iq_auto") is False, what="switch auto off")

    # Переключение скорости на 5
    device.client.fan_command(fan.key, speed_level=5)
    await device.wait_for(lambda: emu.state.fan_speed == 5, what="iq fan speed 5")
    await device.wait_for(lambda: device.state("fan.iq_fan").speed_level == 5, what="ha fan speed 5")

    # Включаем auto, уходим в ожидание и включаем обратно через fan: нативный auto должен сохраниться
    device.client.switch_command(device.key("switch.iq_auto"), True)
    await device.wait_for(lambda: emu.state.ma_auto, what="auto enabled before standby")
    device.client.fan_command(fan.key, state=False)
    await device.wait_for(lambda: not emu.state.power_state, what="iq standby")
    await device.wait_for(lambda: device.state("fan.iq_fan").state is False, what="ha fan off")

    device.client.fan_command(fan.key, state=True)
    await device.wait_for(lambda: emu.state.power_state, what="iq turned back on")
    await device.wait_for(lambda: device.value("switch.iq_auto") is True, what="native auto kept on turn on")
    assert emu.state.ma_auto is True


async def test_two_step_wake_and_boot_in_standby(bench: Bench) -> None:
    """Старт в режиме ожидания и двухшаговое включение с дополнительными параметрами."""
    emu = bench.emuiq
    emu.state.power_state = False
    emu.state.fan_speed = 0
    emu._saved["ma_auto"] = True
    emu._saved["fan_speed"] = 3

    dev = await bench.start()
    fan = dev.entity("fan.iq_fan")
    await dev.wait_for(lambda: dev.state("fan.iq_fan").state is False, what="boot in standby")
    assert dev.state("fan.iq_fan").speed_level == 0

    # Включение fan после старта в режиме ожидания не должно подставлять скорость и сбрасывать auto
    dev.client.fan_command(fan.key, state=True)
    await dev.wait_for(lambda: emu.state.power_state, what="woke up from standby boot")
    await dev.wait_for(lambda: dev.value("switch.iq_auto") is True, what="native auto kept after standby boot")
    assert emu.state.ma_auto is True

    # Снова ожидание, затем включение со сменой скорости -> 2 команды: питание и затем скорость
    dev.client.fan_command(fan.key, state=False)
    await dev.wait_for(lambda: not emu.state.power_state, what="standby before 2-step wake")
    before_sets = len(emu.received(Iq200Emulator.STATE_SET))

    dev.client.fan_command(fan.key, state=True, speed_level=4)
    await dev.wait_for(
        lambda: emu.state.power_state and emu.state.fan_speed == 4 and not emu.state.ma_auto,
        what="2-step wake applied fan speed 4",
    )
    sets = emu.received(Iq200Emulator.STATE_SET)[before_sets:]
    assert len(sets) == 2
    assert bool(sets[0].data[4] & 0x01) is True
    assert sets[1].data[4 + 2] == 4


async def test_boost_with_auto_and_standby(device: Device) -> None:
    """Совместная работа программного Boost с нативным auto и выходом из ожидания."""
    emu = device.emuiq

    # Boost из нативного auto временно отключает auto, а по истечении времени восстанавливает его
    device.client.switch_command(device.key("switch.iq_auto"), True)
    await device.wait_for(lambda: device.value("switch.iq_auto") is True, what="auto on")

    device.client.switch_command(device.key("switch.iq_boost"), True)
    await device.wait_for(lambda: device.value("switch.iq_boost") is True, what="boost switch on")
    assert emu.state.fan_speed == 6
    assert emu.state.ma_auto is False

    emu.state.work_time += 10 * 60 + 1
    await device.wait_for(lambda: device.value("switch.iq_boost") is False, what="boost switch off")
    await device.wait_for(lambda: emu.state.ma_auto and emu.state.power_state, what="auto restored")
    await device.wait_for(lambda: device.value("switch.iq_auto") is True, what="ha auto restored")

    # Boost из режима ожидания будит устройство на 6 скорости, отмена возвращает в ожидание
    device.client.switch_command(device.key("switch.iq_power"), False)
    await device.wait_for(lambda: device.value("switch.iq_power") is False, what="standby before boost")

    device.client.switch_command(device.key("switch.iq_boost"), True)
    await device.wait_for(lambda: device.value("switch.iq_boost") is True, what="boost switch on from standby")
    assert emu.state.power_state and emu.state.fan_speed == 6

    device.client.switch_command(device.key("switch.iq_boost"), False)
    await device.wait_for(lambda: device.value("switch.iq_boost") is False, what="boost switch off after cancel")
    await device.wait_for(lambda: not emu.state.power_state, what="standby restored after boost cancel")


async def test_sound_led_mode_and_lock(device: Device) -> None:
    """Независимое управление звуком, режимами подсветки Off/Night/Evening/Day и блокировкой кнопок."""
    emu = device.emuiq
    led = device.entity("select.iq_led_mode")
    assert led.options == ["Off", "Night", "Evening", "Day"]
    await device.wait_for(lambda: device.value("select.iq_led_mode") == "Day", what="initial led Day")

    # Смена led_mode не затрагивает sound
    for label, mode_val in [("Night", 1), ("Off", 0), ("Evening", 2), ("Day", 3)]:
        device.client.select_command(led.key, label)
        await device.wait_for(lambda mv=mode_val: emu.state.led_state == mv, what=f"led_state {label}")
        await device.wait_for(lambda lbl=label: device.value("select.iq_led_mode") == lbl, what=f"select {label}")
        assert emu.state.sound_state is True

    # Выключение звука не затрагивает led_mode
    device.client.switch_command(device.key("switch.iq_sound"), False)
    await device.wait_for(lambda: not emu.state.sound_state, what="sound off")
    await device.wait_for(lambda: device.value("switch.iq_sound") is False, what="ha sound off")
    assert emu.state.led_state == 3

    # Блокировка кнопок (защита от детей)
    device.client.switch_command(device.key("switch.iq_lock"), True)
    await device.wait_for(lambda: emu.state.lock_state, what="lock on")
    await device.wait_for(lambda: device.value("switch.iq_lock") is True, what="ha lock on")
    device.client.switch_command(device.key("switch.iq_lock"), False)
    await device.wait_for(lambda: not emu.state.lock_state, what="lock off")


async def test_pm25_warmup_no_nan_spam_and_air_quality(device: Device) -> None:
    """Прогрев датчика PM2.5 (0x8000 -> NAN без повторных публикаций) и пороги air_quality."""
    emu = device.emuiq

    emu.state.pm_value = 0x8000
    await device.wait_for(lambda: math.isnan(device.value("sensor.iq_pm2_5")), what="pm2.5 NAN on warmup")
    await device.wait_for(lambda: device.value("text_sensor.iq_air_quality") == "", what="empty air quality")
    publishes_at_nan = device.updates("sensor.iq_pm2_5")
    # За несколько интервалов опроса (2s) повторный NAN публиковаться не должен
    await asyncio.sleep(4.5)
    assert device.updates("sensor.iq_pm2_5") == publishes_at_nan

    for raw, label in [(25, "good"), (55, "medium"), (56, "bad")]:
        emu.state.pm_value = raw
        await device.wait_for(lambda r=raw: device.value("sensor.iq_pm2_5") == float(r), what=f"pm2.5 {raw}")
        await device.wait_for(
            lambda lbl=label: device.value("text_sensor.iq_air_quality") == lbl,
            what=f"air quality {label}",
        )


async def test_filter_standby_counters_and_timer_untouched(device: Device) -> None:
    """Порог фильтра <= 30 дней, сохранность физического таймера и счетчики в ожидании."""
    emu = device.emuiq
    emu.state.filter_time = 31 * 86400
    await device.wait_for(lambda: device.value("sensor.iq_filter_time_left_days") == 31, what="filter 31d")
    assert device.value("binary_sensor.iq_filter") is False

    emu.state.filter_time = 30 * 86400
    await device.wait_for(lambda: device.value("sensor.iq_filter_time_left_days") == 30, what="filter 30d")
    await device.wait_for(lambda: device.value("binary_sensor.iq_filter") is True, what="filter warning <= 30d")

    # Физический таймер устройства не должен сбрасываться командами (set_timer=0, timer=0)
    emu.state.timer_state = True
    emu.state.timer = 5
    device.client.fan_command(device.key("fan.iq_fan"), speed_level=4)
    device.client.switch_command(device.key("switch.iq_lock"), True)
    await device.wait_for(lambda: emu.state.fan_speed == 4 and emu.state.lock_state, what="cmd with timer")
    assert emu.state.timer_state is True
    assert emu.state.timer == 5
    for frame in emu.received(Iq200Emulator.STATE_SET):
        p1 = frame.data[4 + 1]
        timer_val = frame.data[4 + 3]
        assert (p1 & 0x20) == 0
        assert timer_val == 0

    # В режиме ожидания счетчик work_time растет, а fan_time стоит на месте
    device.client.switch_command(device.key("switch.iq_power"), False)
    await device.wait_for(lambda: not emu.state.power_state, what="standby for counter check")
    work_before = emu.state.work_time
    fan_before = emu.state.fan_time
    await device.wait_for(lambda: emu.state.work_time >= work_before + 2, what="work_time advances in standby")
    await device.wait_for(lambda: device.value("sensor.iq_work_time") >= work_before + 2, what="ha work_time updated")
    assert emu.state.fan_time == fan_before
    assert device.value("sensor.iq_fan_time") == fan_before


async def test_pre_apply_ack_and_cmd_id_dedup(device: Device) -> None:
    """Игнорирование pre-apply ACK до подтверждения через 600 мс и синхронизация cmd_id."""
    emu = device.emuiq
    emu.apply_delay = 0.25

    device.client.fan_command(device.key("fan.iq_fan"), speed_level=4)
    await device.wait_for(lambda: len(emu.received(Iq200Emulator.STATE_SET)) == 1, what="set sent")
    # Немедленный ACK уже получен, но команда еще не применилась: сущность должна оставаться на 2
    await asyncio.sleep(0.1)
    assert emu.state.fan_speed == 2
    assert device.value("sensor.iq_fan_speed") == 2

    # После отложенного подтверждающего запроса скорость 4 применяется и публикуется
    await device.wait_for(lambda: device.value("sensor.iq_fan_speed") == 4, what="confirmed fan speed 4")
    assert emu.applied == 1
    assert emu.ignored == 0

    (cmd_id,) = struct.unpack("<I", emu.received(Iq200Emulator.STATE_SET)[0].data[:4])
    assert cmd_id == 101

    # Если другой клиент увеличил cmd_id на устройстве, следующая команда должна взять больший cmd_id
    emu.last_cmd_id = 500
    await device.wait_for(lambda: device.value("sensor.iq_work_time") is not None, what="work time")
    work_before = emu.state.work_time
    await device.wait_for(lambda: emu.state.work_time > work_before, what="poll synced last_cmd_id")
    device.client.fan_command(device.key("fan.iq_fan"), speed_level=3)
    await device.wait_for(lambda: device.value("sensor.iq_fan_speed") == 3, what="confirmed fan speed 3")
    (cmd_id2,) = struct.unpack("<I", emu.received(Iq200Emulator.STATE_SET)[1].data[:4])
    assert cmd_id2 == 501
    assert emu.ignored == 0


async def test_restore_state_in_native_auto(bench: Bench) -> None:
    """restore_state сохраняет и восстанавливает питание при включенном нативном auto."""
    dev = await bench.start()
    emu = bench.emuiq

    dev.client.switch_command(dev.key("switch.iq_auto"), True)
    await dev.wait_for(lambda: emu.state.ma_auto, what="iq auto enabled")
    # Ждем публикации состояния в ESPHome, чтобы save_state_() успел записаться перед PREFS_SYNC
    await dev.wait_for(lambda: dev.value("switch.iq_auto") is True, what="ha iq auto enabled")
    await asyncio.sleep(PREFS_SYNC)
    await bench.stop()

    iq_power_loss(emu)
    await bench.start()

    await bench.device.wait_for(
        lambda: emu.state.power_state and emu.state.ma_auto,
        what="iq power and native auto restored",
    )
