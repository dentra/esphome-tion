"""Configuration level tests: validated config produced by `esphome config`."""

import os
import shutil
import subprocess
import sys
from functools import cache
from pathlib import Path

import pytest
import yaml

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build.tmp"
GEN_CONFIGS = sorted((ROOT / "tests" / "gen").glob("tion-*.yaml"))


class _Loader(yaml.SafeLoader):
    """Keeps esphome tags like !lambda or !secret as plain values."""


_Loader.add_multi_constructor("!", lambda loader, suffix, node: loader.construct_scalar(node)
                              if isinstance(node, yaml.ScalarNode) else None)


def esphome_config(config: Path) -> subprocess.CompletedProcess:
    env = dict(os.environ, ESPHOME_DATA_DIR=str(BUILD / "esphome"), ESPHOME_NOGITIGNORE="1")
    return subprocess.run([sys.executable, "-m", "esphome", "config", str(config)], cwd=ROOT, env=env,
                          capture_output=True, text=True, check=False)


@cache
def validated(config: Path) -> dict:
    """Returns config validated by esphome."""
    res = esphome_config(config)
    assert res.returncode == 0, res.stdout + res.stderr
    return yaml.load(res.stdout, Loader=_Loader)


def includes_spruthub(config: Path) -> bool:
    return any(line.strip().startswith("spruthub:") for line in config.read_text().splitlines())


@pytest.mark.parametrize("config", GEN_CONFIGS, ids=lambda p: p.stem)
def test_main_climate_name(config: Path) -> None:
    """SprutHub expects main climate without own name, so topics are <prefix>/climate/<device name>/...
    Otherwise it is named Climate."""
    climate = next((c for c in validated(config).get("climate", []) if c.get("id") == "tion_climate"), None)
    if climate is None:
        pytest.skip("no main climate")
    # entity without name is internal, name must be present
    assert "name" in climate
    assert not climate.get("internal", False)
    if includes_spruthub(config):
        assert climate["name"] == ""
    else:
        assert climate["name"] == "Climate"


def test_spruthub_is_covered() -> None:
    """At least one config with spruthub package and one without."""
    with_spruthub = [c for c in GEN_CONFIGS if includes_spruthub(c)]
    assert with_spruthub and len(with_spruthub) < len(GEN_CONFIGS)


def test_enable_kiv_over_ble_is_rejected() -> None:
    """KIV works only over UART, BLE config with enable_kiv must fail validation."""
    src = ROOT / "tests" / "gen" / "tion-lt-ble-api.yaml"
    # same depth as tests/gen, relative paths in config stay valid
    dst = BUILD / "config-tests" / "tion-lt-ble-kiv.yaml"
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy(src.with_name("secrets.yaml"), dst.with_name("secrets.yaml"))
    dst.write_text(src.read_text().replace("tion:\n  type: lt\n", "tion:\n  type: lt\n  enable_kiv: true\n", 1))
    assert "enable_kiv: true" in dst.read_text()
    res = esphome_config(dst)
    assert res.returncode != 0
    assert "enable_kiv is supported only over UART" in res.stdout + res.stderr


def config_variant(src_name: str, dst_name: str, old: str, new: str) -> Path:
    """Copies tests/gen config with replaced text, relative paths in config stay valid."""
    src = ROOT / "tests" / "gen" / src_name
    dst = BUILD / "config-tests" / dst_name
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy(src.with_name("secrets.yaml"), dst.with_name("secrets.yaml"))
    text = src.read_text()
    assert old in text
    dst.write_text(text.replace(old, new, 1))
    return dst


def test_iq_config() -> None:
    """Tion IQ is controlled with fan, has IQ only entities and no climate."""
    config = validated(ROOT / "tests" / "gen" / "tion-iq-ble-api.yaml")
    assert [t["type"] for t in config["tion"]] == ["iq"]
    assert "climate" not in config
    assert any(f.get("platform") == "tion" for f in config["fan"])
    types = {(domain, e.get("type"))
             for domain in ("sensor", "switch", "select", "text_sensor", "binary_sensor", "button")
             for e in config.get(domain, []) if e.get("platform") == "tion"}
    assert {("sensor", "pm25"), ("switch", "lock"), ("switch", "sound"), ("select", "led_mode"),
            ("text_sensor", "air_quality"), ("binary_sensor", "filter"), ("binary_sensor", "biosafety"),
            ("button", "reset_filter")} <= types


IQ_REJECTED = {
    "climate": ("\nfan:\n", "\nclimate:\n  - platform: tion\n    name: Climate\n\nfan:\n",
                "climate is not supported for the type iq"),
    "auto": ("tion:\n  type: iq\n", "tion:\n  type: iq\n  auto:\n    co2: true\n",
             "auto is not supported for the type iq"),
    "button_presets": ("tion:\n  type: iq\n",
                       "tion:\n  type: iq\n  button_presets:\n    temperature: [10, 15, 20]\n"
                       "    fan_speed: [1, 3, 5]\n",
                       "button_presets is not valid for the type"),
    "enable_kiv": ("tion:\n  type: iq\n", "tion:\n  type: iq\n  enable_kiv: true\n",
                   "enable_kiv is valid only for the type lt"),
    "number_auto": ("\nnumber:\n", "\nnumber:\n  - platform: tion\n    type: auto_setpoint\n    name: Auto Setpoint\n",
                    "number type auto_setpoint is not supported for the type iq"),
    "number_target_temperature": ("\nnumber:\n",
                                  "\nnumber:\n  - platform: tion\n    type: target_temperature\n    name: Target Temp\n",
                                  "number type target_temperature is not supported for the type iq"),
    "switch_heater": ("\nswitch:\n", "\nswitch:\n  - platform: tion\n    type: heater\n    name: Heater\n",
                      "switch type heater is not supported for the type iq"),
    "preset_heater": ("tion:\n  type: iq\n", "tion:\n  type: iq\n  presets:\n    warm: { heater: true }\n",
                      "heater is not supported for the type iq"),
}


@pytest.mark.parametrize("case", IQ_REJECTED.keys())
def test_iq_unsupported_is_rejected(case: str) -> None:
    """Breezer only features must fail validation for Tion IQ."""
    old, new, error = IQ_REJECTED[case]
    res = esphome_config(config_variant("tion-iq-ble-api.yaml", f"tion-iq-ble-{case}.yaml", old, new))
    assert res.returncode != 0
    assert error in res.stdout + res.stderr


@pytest.mark.parametrize(
    ("entity_type", "section", "label"),
    [
        ("pm25", "sensor", "PM2.5"),
        ("biosafety", "binary_sensor", "BioSafety"),
    ],
)
def test_iq_entities_for_breezer_are_rejected(entity_type: str, section: str, label: str) -> None:
    """Tion IQ only entities must fail validation for breezers."""
    dst = config_variant(
        "tion-4s-ble-api.yaml",
        f"tion-4s-ble-{entity_type}.yaml",
        f"\n{section}:\n",
        f"\n{section}:\n  - platform: tion\n    type: {entity_type}\n    name: {label}\n",
    )
    res = esphome_config(dst)
    assert res.returncode != 0
    assert f"{section} type {entity_type} is supported only for the type iq" in res.stdout + res.stderr


@pytest.mark.parametrize(("block", "expected"), [
    ("", None),
    (" {}", None),
    (" {kp: 0.2736}", {"kp": 0.2736, "ti": 16.0, "db": 8}),
    (" {kp: 0.21, ti: 12, db: 6}", {"kp": 0.21, "ti": 12.0, "db": 6}),
], ids=["null", "empty-map", "partial", "explicit"])
def test_pi_profile(block, expected, tmp_path):
    """Only explicit coefficients select Custom, before schema defaults are applied."""
    src = ROOT / "tests" / "smoke" / "tion-auto-pi.yaml"
    dst = tmp_path / src.name
    template = src.read_text().replace("../../", f"{ROOT}/")
    template = template.replace("  auto_pi_presets: !include", "  # auto_pi_presets: !include")
    assert template.count("    pi_controller:\n") == 1
    dst.write_text(template.replace("    pi_controller:\n", f"    pi_controller:{block}\n"))
    auto = validated(dst)["tion"][0]["auto"]
    assert auto["pi_controller"] == expected
