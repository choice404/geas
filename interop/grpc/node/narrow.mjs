// The narrow spelling from Node: interop/grpc/contracts/narrow.geas emitted
// with geas emit-proto --narrow and served by the generic bridge server.
// The loader hands a Byte over as a number and a Char as a string, the
// types the emitted TypeScript wrapper spells for the vows and the signal,
// and the server holds each to its own range off the marker the emitter
// trails the field with. Every body hands back what it was given, so each
// answer crossed the bridge twice. A Byte past 255, a Char that is empty
// or two scalar values, and a map key sent twice are each INVALID_ARGUMENT.

import grpc from "@grpc/grpc-js";

import {
  NarrowShapeHash,
  openNarrowSession,
  signalNarrowStamped,
} from "./gen/narrow_session.ts";
import { call, check, expectCode, makeClient, sliceEq, waitReady } from "./kit.mjs";

// One scalar value outside the basic plane, two UTF-16 units and one Char
const CLEF = "\u{1D11E}";

function refused(promise, what) {
  return expectCode(promise, grpc.status.INVALID_ARGUMENT, "INVALID_ARGUMENT", what);
}

function entriesEq(got, want) {
  const have = got?.entries ?? [];
  return have.length === want.length &&
    have.every((e, i) => e.key === want[i].key && e.value === want[i].value);
}

async function scalars(client, id) {
  for (const b of [0, 7, 255]) {
    const out = await call(client, "EchoByte", { instance_id: id, b });
    check(out.result === "ok" && out.ok === b, `the Byte ${b} crosses both ways`);
  }
  for (const c of ["a", "é", CLEF]) {
    const out = await call(client, "EchoChar", { instance_id: id, c });
    check(out.result === "ok" && out.ok === c, `the Char ${c} crosses both ways`);
  }
  let out = await call(client, "Pick", { instance_id: id, c: "k", b: 9, is_char: true });
  check(out.result === "ok" && out.ok === "k", "a Char crosses out on the Ok arm");
  out = await call(client, "Pick", { instance_id: id, c: "k", b: 9, is_char: false });
  check(out.result === "err" && out.err === 9, "a Byte crosses out on the Err arm");
}

async function refusals(client, id) {
  await refused(call(client, "EchoByte", { instance_id: id, b: 256 }), "a Byte of 256");
  await refused(call(client, "EchoChar", { instance_id: id }), "a Char left empty");
  await refused(call(client, "EchoChar", { instance_id: id, c: "ab" }),
    "a Char of two scalar values");
  await refused(call(client, "EchoBytes", { instance_id: id, bs: [1, 256] }),
    "a List<Byte> holding 256");
  const twice = { entries: [{ key: "a", value: "1" }, { key: "a", value: "2" }] };
  await refused(call(client, "EchoCounts", { instance_id: id, counts: twice }),
    "a Char key sent twice");
}

async function declared(client, id) {
  const glyph = { code: 200, letter: "λ", accent: "´" };
  let out = await call(client, "EchoGlyph", { instance_id: id, g: glyph });
  check(out.result === "ok" && out.ok.code === 200 && out.ok.letter === "λ" &&
    out.ok.accent === "´", "a record's Byte, Char, and Option<Char> cross");
  const mark = { accented: { base: "ñ", weight: 255 } };
  out = await call(client, "EchoMark", { instance_id: id, m: mark });
  check(out.result === "ok" && out.ok.arm === "accented" &&
    out.ok.accented.base === "ñ" && out.ok.accented.weight === 255,
  "a sum arm's Char and Byte cross");
  out = await call(client, "EchoMaybe", { instance_id: id, c: "m" });
  check(out.value === "m", "a Some of a Char crosses");
  out = await call(client, "EchoMaybe", { instance_id: id });
  check(out.value === undefined, "a None of a Char crosses unset");
}

async function containers(client, id) {
  let out = await call(client, "EchoBytes", { instance_id: id, bs: [0, 128, 255] });
  check(out.result === "ok" && sliceEq(out.ok.values, [0, 128, 255]),
    "a List<Byte> crosses as a list, each element a Byte");
  out = await call(client, "EchoChars", { instance_id: id, cs: ["a", CLEF] });
  check(out.result === "ok" && sliceEq(out.ok.values, ["a", CLEF]),
    "a List<Char> crosses, each element one scalar value");
  const counts = [{ key: "b", value: "2" }, { key: CLEF, value: "-1" }, { key: "a", value: "1" }];
  out = await call(client, "EchoCounts", { instance_id: id, counts: { entries: counts } });
  check(out.result === "ok" && entriesEq(out.ok, counts),
    "a Map keyed by Char crosses in entry order");
  const table = [{ key: 255, value: "z" }, { key: 1, value: "é" }];
  out = await call(client, "EchoTable", { instance_id: id, table: { entries: table } });
  check(out.result === "ok" && entriesEq(out.ok, table),
    "a Map keyed by Byte with Char values crosses in entry order");
  out = await call(client, "EchoPair", { instance_id: id, pair: { item1: "q", item2: "-5" } });
  check(out.result === "ok" && out.ok.item1 === "q" && out.ok.item2 === "-5",
    "a Tuple with a Char crosses");
}

// Signs with a Char and a Byte override under the pinned hash, reads them
// off the signature, and has the contract read them back
async function signWithVows(client) {
  await refused(openNarrowSession(client, { initial: "gh" }), "a Char vow of two scalar values");
  await refused(openNarrowSession(client, { level: 256 }), "a Byte vow of 256");
  const s = await openNarrowSession(client, {
    initial: CLEF,
    level: 255,
    expected_hash: NarrowShapeHash.toString(),
  });
  check(s.signed.initial === CLEF && s.signed.level === 255,
    "a Char and a Byte vow override land");
  const out = await call(client, "Vows", { instance_id: s.signed.instance_id });
  check(out.result === "ok" && out.ok.item1 === CLEF && out.ok.item2 === 255,
    "the contract reads the vows the client signed with");
  return s;
}

export async function walk(addr) {
  const client = makeClient("narrow", "narrow", "Narrow", addr);
  await waitReady(client);
  const s = await signWithVows(client);
  const id = s.signed.instance_id;
  await refusals(client, id);
  await scalars(client, id);
  await declared(client, id);
  await containers(client, id);

  await refused(signalNarrowStamped(client, s, { letter: "st" }),
    "a signal whose Char holds two scalar values");
  await signalNarrowStamped(client, s, { letter: CLEF });
  const p = await call(client, "GetPartial", { instance_id: id });
  check(p.state === "FULFILLED" && (p.broken ?? []).length === 0,
    "every pledge latched Ok, so no refusal ran a body");
  console.log(`[bridge_client_node] narrow ${id}, Byte and Char crossed in every position`);
  s.close();
}
