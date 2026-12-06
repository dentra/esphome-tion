"""E2E fixtures: host firmware from tests/smoke with breezer emulators on pty."""

import asyncio
import os
import pty
import re
import shutil
import subprocess
import sys
import time
from collections.abc import AsyncIterator, Callable
from pathlib import Path

import pytest
from aioesphomeapi import APIClient, EntityInfo, EntityState

from emu import Iq200Emulator, PtyPort, Tion3sUart, Tion4sUart, TionLtUart, TionO2Uart

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build.tmp"
NODE_NAME = "tion-e2e"
API_PORT = 6053
# host uart port must be a two level path
MODELS = ("4s", "3s", "lt", "o2", "iq")
PORTS = {m: f"/tmp/tion-e2e-{m}" for m in MODELS}


def build_firmware(config: str, node_name: str, models: tuple[str, ...]) -> Path:
    """Builds host firmware from tests/smoke/<config>. Set TION_E2E_NO_BUILD=1 to reuse existing build."""
    program = BUILD / "esphome" / "build" / node_name / ".pioenvs" / node_name / "program"
    if os.environ.get("TION_E2E_NO_BUILD") and program.exists():
        return program
    args = [sys.executable, "-m", "esphome", "-s", "node_name", node_name, "-s", "tion_update_interval", "2s"]
    args += ["-s", "flash_write_interval", "1s", "-s", "tion_state_timeout", "1s"]
    for m in models:
        args += ["-s", f"port_{m}", PORTS[m]]
    # use local esphome-components when linked into components dir
    if (ROOT / "components" / "vport").exists():
        args += ["-s", "vport_source", str(ROOT / "components")]
    args += ["compile", str(ROOT / "tests" / "smoke" / config)]
    log = BUILD / "logs" / f"{node_name}-build.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, ESPHOME_DATA_DIR=str(BUILD / "esphome"), ESPHOME_NOGITIGNORE="1")
    with log.open("w") as f:
        res = subprocess.run(args, cwd=ROOT, env=env, stdout=f, stderr=subprocess.STDOUT, check=False)
    if res.returncode != 0:
        pytest.fail(f"firmware build failed, see {log}")
    return program


@pytest.fixture(scope="session")
def firmware() -> Path:
    """Host firmware from tests/smoke/tion-smoke.yaml, all breezer models."""
    return build_firmware("tion-smoke.yaml", NODE_NAME, MODELS)


@pytest.fixture(scope="session")
def auto_co2_firmware() -> Path:
    """Host firmware from tests/smoke/tion-auto-co2.yaml, 4S with packages/tion/auto_co2.yaml."""
    return build_firmware("tion-auto-co2.yaml", f"{NODE_NAME}-auto-co2", ("4s",))


def object_id(name: str) -> str:
    return re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")


def domain(obj: EntityInfo | EntityState) -> str:
    """BinarySensorInfo/BinarySensorState -> binary_sensor."""
    name = type(obj).__name__.removesuffix("Info").removesuffix("State")
    return re.sub(r"(?<!^)(?=[A-Z])", "_", name).lower()


def entity_id(info: EntityInfo) -> str:
    """Home Assistant like id: BinarySensorInfo "4S Power" -> binary_sensor.4s_power."""
    return f"{domain(info)}.{object_id(info.name)}"


class Device:
    """Running firmware connected through native API."""

    def __init__(self, client: APIClient, bench: "Bench") -> None:
        self.client = client
        self.emu4s = bench.emu4s
        self.emu3s = bench.emu3s
        self.emult = bench.emult
        self.emuo2 = bench.emuo2
        self.emuiq = bench.emuiq
        self.entities: dict[str, EntityInfo] = {}
        # entity keys are unique only within a domain
        self.states: dict[tuple[str, int], EntityState] = {}
        self.state_updates: dict[tuple[str, int], int] = {}

    def on_state(self, st: EntityState) -> None:
        k = (domain(st), st.key)
        self.states[k] = st
        self.state_updates[k] = self.state_updates.get(k, 0) + 1

    def updates(self, eid: str) -> int:
        return self.state_updates.get((eid.split(".")[0], self.key(eid)), 0)

    def entity(self, eid: str) -> EntityInfo:
        """Entity by id like "sensor.4s_fan_speed"."""
        return self.entities[eid]

    def key(self, eid: str) -> int:
        return self.entity(eid).key

    def state(self, eid: str) -> EntityState | None:
        return self.states.get((eid.split(".")[0], self.key(eid)))

    def value(self, eid: str):
        """Shortcut for state().state, None if no state yet."""
        st = self.state(eid)
        return None if st is None else st.state

    async def wait_for(self, predicate: Callable[[], bool], timeout: float = 10, what: str = "") -> None:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            await asyncio.sleep(0.05)
        pytest.fail(f"timeout waiting for {what or predicate}")


class Bench:
    """Ports, emulators and preferences live for the whole test, firmware can be restarted."""

    def __init__(self, firmware: Path, name: str, models: tuple[str, ...] = MODELS) -> None:
        self.firmware = firmware
        self.models = models
        self.name = name
        self.prefs = BUILD / "e2e" / "prefs" / name
        shutil.rmtree(self.prefs, ignore_errors=True)
        self.prefs.mkdir(parents=True)
        self.log_dir = BUILD / "logs" / "e2e"
        self.log_dir.mkdir(parents=True, exist_ok=True)
        self.loop = asyncio.get_running_loop()
        self.ports = {m: PtyPort(PORTS[m]) for m in models}
        emu_types = {
            "4s": Tion4sUart,
            "3s": Tion3sUart,
            "lt": TionLtUart,
            "o2": TionO2Uart,
            "iq": Iq200Emulator,
        }
        emus = {m: emu_types[m](port) for m, port in self.ports.items()}
        self.emu4s = emus.get("4s")
        self.emu3s = emus.get("3s")
        self.emult = emus.get("lt")
        self.emuo2 = emus.get("o2")
        self.emuiq = emus.get("iq")
        self.emus = list(emus.values())
        for emu in self.emus:
            emu.attach(self.loop)
        self.runs = 0
        self.device: Device | None = None
        self._proc: subprocess.Popen | None = None
        self._log_file = None
        self.log_path: Path | None = None

    async def start(self) -> Device:
        """Starts firmware and waits until breezer state is received."""
        assert self._proc is None, "firmware is already running"
        self.runs += 1
        suffix = "" if self.runs == 1 else f"-{self.runs}"
        self.log_path = self.log_dir / f"{self.name}{suffix}.log"
        self._log_file = self.log_path.open("wb")
        env = dict(os.environ, ESPHOME_PREFDIR=str(self.prefs))
        # pty makes firmware output line buffered, so boot logs are captured even after kill
        self._out, out_slave = pty.openpty()
        self._proc = subprocess.Popen([str(self.firmware)], env=env, stdout=out_slave, stderr=out_slave)
        os.close(out_slave)
        self.loop.add_reader(self._out, self._on_output)
        client = APIClient("127.0.0.1", API_PORT, None)
        deadline = time.monotonic() + 15
        while True:
            try:
                await client.connect(login=True, log_errors=False)
                break
            except Exception:  # pylint: disable=broad-except
                if time.monotonic() > deadline or self._proc.poll() is not None:
                    raise
                await asyncio.sleep(0.2)

        dev = Device(client, self)
        self.device = dev
        entities, _ = await client.list_entities_services()
        dev.entities = {entity_id(e): e for e in entities}
        client.subscribe_states(dev.on_state)
        # commands are ignored until breezer state is received
        for m in self.models:
            await dev.wait_for(lambda: dev.value(f"text_sensor.{m}_firmware_version") not in (None, ""),
                               what=f"{m} state")
            main_entity = f"fan.{m}_fan" if m == "iq" else f"climate.{m}_climate"
            await dev.wait_for(lambda: dev.state(main_entity) is not None, what=f"{m} main entity")
        return dev

    def _on_output(self) -> None:
        try:
            data = os.read(self._out, 4096)
        except OSError:
            data = b""
        if not data:
            self.loop.remove_reader(self._out)
            return
        self._log_file.write(re.sub(rb"\x1b\[[0-9;]*m", b"", data).replace(b"\r", b""))

    def log(self) -> str:
        """Firmware output of the current (or last) run."""
        if self.log_path is None:
            return ""
        if self._log_file is not None:
            self._log_file.flush()
        return self.log_path.read_text(errors="replace")

    async def stop(self) -> None:
        """Kills firmware like power loss, preferences already written are kept."""
        if self.device is not None:
            await self.device.client.disconnect(force=True)
            self.device = None
        if self._proc is not None:
            self._proc.kill()
            self._proc.wait(5)
            self._proc = None
            self.loop.remove_reader(self._out)
            os.close(self._out)
        if self._log_file is not None:
            self._log_file.close()
            self._log_file = None

    async def close(self) -> None:
        await self.stop()
        for emu in self.emus:
            emu.detach(self.loop)
        for p in self.ports.values():
            p.close()


@pytest.fixture
async def bench(firmware: Path, request: pytest.FixtureRequest) -> AsyncIterator[Bench]:
    b = Bench(firmware, re.sub(r"[^a-zA-Z0-9_]+", "_", request.node.name))
    try:
        yield b
    finally:
        await b.close()


@pytest.fixture
async def device(bench: Bench) -> Device:
    return await bench.start()


@pytest.fixture
async def auto_co2_device(auto_co2_firmware: Path, request: pytest.FixtureRequest) -> AsyncIterator[Device]:
    b = Bench(auto_co2_firmware, re.sub(r"[^a-zA-Z0-9_]+", "_", request.node.name), ("4s",))
    try:
        yield await b.start()
    finally:
        await b.close()
