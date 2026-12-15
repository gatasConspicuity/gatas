import assert from "node:assert/strict";
import test from "node:test";

import { compactConfig, encodeSection, formatConfig, parseConfig, splitConfig } from "../src/components/configini.mjs";

test("Wi-Fi credentials survive INI section round trips as strings", () => {
  const values = { ap: { ssid: " 0,#;= ", password: '"001234567"' }, clients: [] };
  assert.deepEqual(parseConfig(encodeSection("WifiService", values)).WifiService, values);
});

test("parsed board and aircraft values can be used as observable objects", () => {
  const config = parseConfig("[hardware]\ntype=WAVESHARE_LITE\n[aircraft.XX-XXX]\nprotocols.0.OGN.mode=RT\n");
  assert.deepEqual(config.hardware, { type: "WAVESHARE_LITE" });
  assert.deepEqual(config["aircraft.XX-XXX"], { protocols: [{ OGN: { mode: "RT" } }] });
});

test("configuration editor separates sections and compacts the uploaded INI", () => {
  const source = "  [General]  \n pilotname= GATAS \n\n[hardware]\ntype=PICO_2RADIO\n";
  assert.equal(formatConfig(source), "[General]\npilotname= GATAS\n\n[hardware]\ntype=PICO_2RADIO");
  assert.equal(compactConfig(formatConfig(source)), "[General]\npilotname= GATAS\n[hardware]\ntype=PICO_2RADIO");
});

test("hardware editor keeps board sections and their comments together", () => {
  const source = "# Settings\n[config]\npilotname=GATAS\n# Hardware selection\n[hardware]\ntype=PICO_2RADIO\n[Modules]\nmodules=WifiClient\n# HARDWARE\n[PICO_2RADIO.AceSpi_0]\n# Reset pin\nrst=5\n[WAVESHARE_LITE.Sx1262_0]\ncs=3\n";
  const sections = splitConfig(source, ["PICO_2RADIO", "WAVESHARE_LITE"]);
  assert.equal(sections.software, "# Settings\n\n[config]\npilotname=GATAS\n\n[Modules]\nmodules=WifiClient");
  assert.equal(sections.hardware, "# Hardware selection\n\n[hardware]\ntype=PICO_2RADIO\n# HARDWARE\n\n[PICO_2RADIO.AceSpi_0]\n# Reset pin\nrst=5\n\n[WAVESHARE_LITE.Sx1262_0]\ncs=3");
});
