import { test } from "node:test";
import assert from "node:assert/strict";
import { Panel } from "../js/panel-text.js";

const HEADING_MAX = 22;
const BODY_MAX = 30;

test("panel texts: heading and up to 4 body lines, printable ASCII, fit the panel", () => {
  for (const [name, entry] of Object.entries(Panel)) {
    const text = typeof entry === "function" ? entry("about 10 min", "0.4.1") : entry;
    const [heading, ...body] = text.split("\n");
    assert.ok(body.length <= 4, `${name}: ${body.length} body lines`);
    assert.match(text, /^[\x20-\x7e\n]*$/, name);
    assert.ok(heading.length <= HEADING_MAX, `${name}: heading "${heading}"`);
    for (const l of body) if (name !== "error") assert.ok(l.length <= BODY_MAX, `${name}: "${l}"`);
  }
});
