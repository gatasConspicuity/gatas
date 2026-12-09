import assert from "node:assert/strict";
import test from "node:test";

import { encodeSection, parseConfig } from "../src/components/configini.mjs";

test("Wi-Fi credentials survive INI section round trips as strings", () => {
  const values = { ap: { ssid: " 0,#;= ", password: '"001234567"' }, clients: [] };
  assert.deepEqual(parseConfig(encodeSection("WifiService", values)).WifiService, values);
});

test("parsed board and aircraft values can be used as observable objects", () => {
  const config = parseConfig("[hardware]\ntype=WAVESHARE_LITE\n[aircraft.XX-XXX]\nprotocols.0.OGN.mode=RT\n");
  assert.deepEqual(config.hardware, { type: "WAVESHARE_LITE" });
  assert.deepEqual(config["aircraft.XX-XXX"], { protocols: [{ OGN: { mode: "RT" } }] });
});
