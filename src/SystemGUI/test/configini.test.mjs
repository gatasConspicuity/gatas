import assert from "node:assert/strict";
import test from "node:test";

import { compactConfig, encodeSection, formatConfig, parseConfig, protocolMode, splitConfig } from "../src/components/configini.mjs";

test("Wi-Fi credentials survive INI section round trips as strings", () => {
  const values = { ap: { ssid: " 0,#;= ", password: '"001234567"' }, clients: [] };
  assert.deepEqual(parseConfig(encodeSection("WifiService", values)).WifiService, values);
});

test("parsed board and aircraft values can be used as observable objects", () => {
  const config = parseConfig("[hardware]\ntype=WAVESHARE_LITE\n[aircraft.XX-XXX]\nprotocols.0.OGN.mode=RX_TX\n");
  assert.deepEqual(config.hardware, { type: "WAVESHARE_LITE" });
  assert.deepEqual(config["aircraft.XX-XXX"], { protocols: [{ OGN: { mode: "RX_TX" } }] });
});

test("configuration editor separates sections and compacts the uploaded INI", () => {
  const source = "  [General]  \n pilotname= GATAS \n\n[hardware]\ntype=PICO_2RADIO\n";
  assert.equal(formatConfig(source), "[General]\npilotname= GATAS\n\n[hardware]\ntype=PICO_2RADIO");
  assert.equal(compactConfig(formatConfig(source)), "[General]\npilotname= GATAS\n[hardware]\ntype=PICO_2RADIO");
});

test("hardware editor keeps board sections and their comments together", () => {
  const source = "# Settings\n[config]\npilotname=GATAS\n# Hardware selection\n[hardware]\ntype=PICO_2RADIO\n[Modules]\nmodules=[WifiClient]\n# HARDWARE\n[PICO_2RADIO.AceSpi_0]\n# Reset pin\nrst=5\n[WAVESHARE_LITE.Sx1262_0]\ncs=3\n";
  const sections = splitConfig(source, ["PICO_2RADIO", "WAVESHARE_LITE"]);
  assert.equal(sections.software, "# Settings\n\n[config]\npilotname=GATAS\n\n[Modules]\nmodules=[WifiClient]");
  assert.equal(sections.hardware, "# Hardware selection\n\n[hardware]\ntype=PICO_2RADIO\n# HARDWARE\n\n[PICO_2RADIO.AceSpi_0]\n# Reset pin\nrst=5\n\n[WAVESHARE_LITE.Sx1262_0]\ncs=3");
});

test("aircraft modes cannot gain permissions when edited and saved", () => {
  for (const value of ["OFF", "RT", "T", "RXX", "", undefined, null, 1]) {
    assert.equal(protocolMode("OGN", value), "OFF");
    assert.equal(protocolMode("ADSB", value), "OFF");
  }
  for (const mode of ["RX", "TX", "RX_TX", "OFF"]) {
    const section = "aircraft.TEST";
    const text = encodeSection(section, { protocols: [{ OGN: { mode } }] });
    const parsed = parseConfig(text)[section].protocols[0].OGN.mode;
    assert.equal(protocolMode("OGN", parsed), mode);
  }
  assert.equal(protocolMode("ADSB", "TX"), "OFF");
  assert.equal(protocolMode("ADSB", "RX_TX"), "RX");
  assert.equal(protocolMode("ADSB", "rx"), "RX");
});

test("INI lists ignore empty fields and surrounding spaces and tabs", () => {
  for (const [section, key, values] of [
    ["Modules", "modules", ["Ogn1", "Flarm"]],
    ["PICO_2RADIO.Lr2021_0", "capabilities", ["Gfsk868", "Lora868"]],
    ["GDLoverUDP", "defaultPorts", [4000, 4001]],
  ]) {
    const raw = `[, \t${values[0]} , ,\t,${values[1]}\t,,]`;
    const fields = parseConfig(`[${section}]\n${key}=${raw}`)[section];
    assert.deepEqual(fields[key], values);
    for (const list of [values, values.slice(0, 1), []]) {
      const text = encodeSection(section, { [key]: list });
      assert.equal(text, `[${section}]\n${key}=[${list.join(",")}]\n`);
      assert.deepEqual(parseConfig(text)[section][key], list);
    }
    for (const invalid of ["", "a,b", "a", "[a", "a]", "[[a]]", '"[a]"']) {
      assert.throws(() => parseConfig(`[${section}]\n${key}=${invalid}`));
    }
  }
  assert.equal(parseConfig('[config]\npilotname="a,b"').config.pilotname, "a,b");
  assert.deepEqual(parseConfig("[WifiService]\nclients=[]").WifiService.clients, []);
});
