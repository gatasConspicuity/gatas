import test from "node:test";
import assert from "node:assert/strict";
import { copyText } from "../src/components/clipboard.mjs";

function legacyDocument(result = true) {
  const calls = [];
  const field = {
    style: {},
    setAttribute: (...args) => calls.push(["attribute", ...args]),
    focus: () => calls.push(["focus"]),
    select: () => calls.push(["select"]),
    setSelectionRange: (...args) => calls.push(["range", ...args]),
    remove: () => calls.push(["remove"]),
  };
  return {
    field, calls,
    activeElement: { focus: () => calls.push(["restoreFocus"]) },
    createElement: () => field,
    body: { appendChild: () => calls.push(["append"]) },
    execCommand: (command) => { calls.push(["exec", command]); return result; },
  };
}

test("copies the exact Device ID using the Clipboard API", async () => {
  let copied;
  const doc = legacyDocument();
  await copyText("543AB449", { writeText: async (value) => { copied = value; } }, doc);
  assert.equal(copied, "543AB449");
  assert.deepEqual(doc.calls, []);
});

test("copies on local HTTP when the Clipboard API is unavailable or rejects", async () => {
  for (const clipboard of [null, { writeText: async () => { throw new Error("denied"); } }]) {
    const doc = legacyDocument();
    await copyText("543AB449", clipboard, doc);
    assert.equal(doc.field.value, "543AB449");
    assert.ok(doc.calls.some((call) => call[0] === "exec" && call[1] === "copy"));
    assert.ok(doc.calls.some((call) => call[0] === "remove"));
  }
});

test("reports a failed copy and removes the temporary field", async () => {
  const doc = legacyDocument(false);
  await assert.rejects(copyText("543AB449", null, doc), /Copy unavailable/);
  assert.ok(doc.calls.some((call) => call[0] === "remove"));
  await assert.rejects(copyText("", null, doc), /Nothing to copy/);
});
