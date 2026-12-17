"""Exercise the guided Wiimote setup without contacting a real adapter."""
from contextlib import redirect_stdout
from io import StringIO
import importlib.util
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

script = Path(__file__).resolve().parents[1] / "scripts/pair_wiimotes.py"
spec = importlib.util.spec_from_file_location("pair_wiimotes", script)
pairing = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pairing)

ADAPTER = "/org/bluez/hci0"


class PairingTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.objects = {ADAPTER: {pairing.ADAPTER: {"Powered": True}}}
        self.clients = {ADAPTER: Mock(), "/": Mock()}
        self.clients["/"].GetManagedObjects.return_value = self.objects
        dbus = SimpleNamespace(SystemBus=Mock(), Boolean=bool, DBusException=OSError,
                               Interface=lambda path, name: self.clients[path],
                               Dictionary=lambda value, **kw: value)
        dbus.SystemBus.return_value.get_object.side_effect = lambda service, path: path
        self.radio = pairing.BlueZ(dbus, None)
        self.scan = self.clients[ADAPTER]
        self.output = StringIO()
        self.enterContext(redirect_stdout(self.output))
        self.enterContext(patch.object(pairing.time, "sleep"))
        actual_devices = pairing.hid_devices
        self.enterContext(patch.object(pairing, "hid_devices",
                                       lambda: actual_devices(self.root / "class", self.root / "dev")))
        self.answer = self.enterContext(patch("builtins.input", return_value="y"))

    def add(self, index, model="Nintendo RVL-CNT-01", adapter=ADAPTER, **kwargs):
        path = f"{adapter}/remote{index}"
        address = f"AA:00:00:00:00:{index:02X}"
        info = dict(Address=address, Adapter=adapter, Name=model, **kwargs)
        self.objects[path] = {pairing.DEVICE: info}
        client = self.clients[path] = Mock()

        def connect(**kwargs):
            info["Connected"] = True
            node = f"hidraw{index}"
            data = self.root / "class" / node / "device"
            data.mkdir(parents=True)
            product = "0330" if model.endswith("-TR") else "0306"
            (data / "uevent").write_text(f"HID_ID=0005:0000057e:0000{product}\nHID_UNIQ={address.lower()}\n")
            dev = self.root / "dev"
            dev.mkdir(exist_ok=True)
            (dev / node).touch()
        client.Connect.side_effect = connect
        if info.get("Connected"):
            connect()
        return client

    def test_three_and_reconnect(self):
        active = self.add(1, Paired=True, Connected=True)
        saved = self.add(2, Paired=True, Trusted=True, RSSI=-62)
        new = self.add(3, "Nintendo RVL-CNT-01-TR", RSSI=-58)
        pairing.pair(self.radio, 3)
        self.assertFalse(active.mock_calls)
        self.assertEqual(saved.mock_calls, [call.Connect(timeout=20)])
        self.assertEqual(new.mock_calls, [call.Pair(timeout=30),
                                          call.Set(pairing.DEVICE, "Trusted", True), call.Connect(timeout=20)])
        self.assertEqual(self.answer.call_count, 2)
        self.scan.StartDiscovery.assert_called_once()
        self.scan.StopDiscovery.assert_called_once()
        self.assertIn("party --players 3", self.output.getvalue())
        self.assertEqual(pairing.status(self.radio), 3)

    def test_already_ready_skips_scan(self):
        self.add(1, Connected=True)
        pairing.pair(self.radio, 1)
        self.assertFalse(self.scan.mock_calls)
        self.answer.assert_not_called()

    def test_no_action_on_skipped_sleeping_or_unrelated_devices(self):
        others = [self.add(1, "Nintendo RVL-CNT-01-UC", RSSI=-33), self.add(2, Paired=True),
                  self.add(3, adapter="/org/bluez/hci1", RSSI=-22), self.add(4, RSSI=-32)]
        accepted = self.add(5, RSSI=-44)
        self.answer.side_effect = ["n", "yes"]
        pairing.pair(self.radio, 1)
        for other in others:
            self.assertFalse(other.mock_calls)
        accepted.Pair.assert_called_once()

    def test_interrupted_pair_releases_scan(self):
        remote = self.add(1, RSSI=-40)
        self.answer.side_effect = KeyboardInterrupt()
        with self.assertRaises(KeyboardInterrupt):
            pairing.pair(self.radio, 1)
        self.scan.StopDiscovery.assert_called_once()

    def test_radio_unplugged_while_scanning(self):
        self.scan.StartDiscovery.side_effect = lambda: self.objects.pop(ADAPTER)
        self.scan.StopDiscovery.side_effect = OSError("UnknownObject")
        with self.assertRaisesRegex(RuntimeError, "Bluetooth radio"):
            pairing.pair(self.radio, 3)
        self.scan.StopDiscovery.assert_called_once()
        self.answer.assert_not_called()

    def test_radio_switched_off_during_confirmation(self):
        remote = self.add(2, RSSI=-30)

        def turn_off(_):
            self.objects[ADAPTER][pairing.ADAPTER]["Powered"] = False
            return "yes"

        self.answer.side_effect = turn_off
        with self.assertRaisesRegex(RuntimeError, "switched off"):
            pairing.pair(self.radio, 1)
        self.scan.StopDiscovery.assert_called_once()
        remote.Pair.assert_not_called()
        remote.Set.assert_not_called()
        self.assertFalse(remote.mock_calls)

    def test_no_trust_if_pairing_fails_or_identity_changes(self):
        remote = self.add(1, RSSI=-40)
        with self.assertRaisesRegex(RuntimeError, "disappeared"):
            self.radio.connect(f"{ADAPTER}/remote1", "unrelated")
        self.assertFalse(remote.mock_calls)
        remote.Pair.side_effect = RuntimeError("not available")
        with self.assertRaisesRegex(RuntimeError, "not available"):
            pairing.pair(self.radio, 1)
        self.scan.StopDiscovery.assert_called_once()
        remote.Set.assert_not_called()
        remote.Connect.assert_not_called()

    def test_hid_access_and_identity(self):
        self.add(1, Connected=True)
        with patch.object(pairing.os, "access", return_value=False):
            self.assertEqual(pairing.status(self.radio), 0)
            with patch.object(pairing.time, "monotonic", side_effect=(1, 2, 3, 20)):
                with self.assertRaisesRegex(RuntimeError, "setup-wiimotes"):
                    pairing.pair(self.radio, 1)
        node = self.root / "class/hidraw1/device/uevent"
        node.write_text(node.read_text().replace("0306", "2222"))
        self.assertEqual(pairing.status(self.radio), 0)

    def test_adapter_selection(self):
        with self.assertRaisesRegex(RuntimeError, "Turn on"):
            pairing.select_adapter({ADAPTER: {"Powered": False}}, None)
        choices = {ADAPTER: {"Powered": True}, "/org/bluez/hci1": {"Powered": True}}
        with self.assertRaisesRegex(RuntimeError, "Multiple"):
            pairing.select_adapter(choices, None)
        self.assertEqual(pairing.select_adapter(choices, "hci0"), ADAPTER)

    def test_status_across_two_radios(self):
        second = "/org/bluez/hci1"
        self.objects[second] = {pairing.ADAPTER: {"Powered": True}}
        self.objects["/org/bluez/hci2"] = {pairing.ADAPTER: {"Powered": False}}
        for i in range(6):
            self.add(i, adapter=ADAPTER if i < 3 else second, Connected=True)
        # A previously saved address on another radio must not inflate the total.
        self.add(0, adapter=second, Bonded=True)
        self.assertEqual(pairing.all_status(self.radio.dbus), 6)
        self.assertEqual(pairing.status(self.radio), 3)
        self.assertIn("6 distinct remotes ready across 2 radios", self.output.getvalue())
        self.assertNotIn("hci2", self.output.getvalue())
        self.assertFalse(self.scan.mock_calls)
        self.answer.assert_not_called()

    def test_status_without_powered_radio(self):
        self.objects[ADAPTER][pairing.ADAPTER]["Powered"] = False
        with self.assertRaisesRegex(RuntimeError, "Turn on"):
            pairing.all_status(self.radio.dbus)


if __name__ == "__main__":
    unittest.main()
