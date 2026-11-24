// The rolling deploy from Node: a client that reads how each of its
// sessions ended and follows the ones a server asked to stop handed over
// onto the next one, through nothing but the emitted session wrapper's
// ended promise and its follow helper.
//
// The walk first closes a session itself and reads it closed, resumes a
// token no server issued and reads NOT_FOUND, and holds a session on the
// server --doomed names, says so on a line of its own, and reads it failed
// once the driver kills that server. Then it holds three sessions on the
// server --addr names, a host driven Drain with open and flaky latched, an
// engine driven DrainCourse resting at its wait, and a Drain it broke with
// Break, says so on a line of its own, and waits for all three streams to
// end. The driver sends the first server SIGTERM. The first two end handed
// over and the broken one ends broken with the row its break wrote handed
// over, and the client follows each onto the server --peer names, reads
// the latches the first server set, carries the first two to Fulfilled,
// and reads the broken one Broken with its pledges refused.

import path from "node:path";

import grpc from "@grpc/grpc-js";

import {
  DrainCourseShapeHash,
  followDrainCourseSession,
  getDrainCourseCourse,
  openDrainCourseSession,
  signalDrainCourseGo,
} from "./gen/drain_course_session.ts";
import {
  DrainShapeHash,
  followDrainSession,
  openDrainSession,
  resumeDrainSession,
} from "./gen/drain_session.ts";
import { call, check, expectCode, makeClient, sliceEq, waitReady, waitUntil } from "./kit.mjs";

const WAIT_MS = 30000;

// The count flaky answers once its retry lands
const FLAKY_COUNT = "7";

// A park token no server ever issued
const UNKNOWN_TOKEN = "no-such-token";

// How a session's stream ended, null when it is still held after WAIT_MS
async function endOf(session, what) {
  let timer;
  const limit = new Promise((resolve) => {
    timer = setTimeout(() => resolve(null), WAIT_MS);
  });
  const end = await Promise.race([session.ended, limit]).finally(() => clearTimeout(timer));
  check(end !== null, `${what} stream is still held after ${WAIT_MS}ms`);
  return end;
}

// Demands an end of one kind, handed over or not, with the token it
// should carry
function checkEnd(end, kind, handedOver, token, what) {
  if (end === null) {
    return false;
  }
  const isWanted = end.kind === kind && end.handed_over === handedOver && end.park_token === token;
  check(isWanted, `${what} ended ${kind} handed over ${handedOver} token ${token}, got ` +
    `${end.kind} handed over ${end.handed_over} token ${end.park_token} (${end.code} ${end.details})`);
  return isWanted;
}

// Signs a Drain session with a ledger of its own
async function openDrain(client, ledger) {
  const s = await openDrainSession(client, {
    ledger,
    expected_hash: DrainShapeHash.toString(),
  });
  check(s.signed.park_token !== "", "the Drain signature carries a park token");
  return s;
}

// Closes a session and reads it closed, with no token for follow to resume
async function checkClosed(client, next, scratch) {
  const s = await openDrain(client, path.join(scratch, "ledger_closed.txt"));
  s.close();
  checkEnd(await endOf(s, "the closed session's"), "closed", false, "", "the closed session");
  try {
    await followDrainSession(next, s);
    check(false, "follow resumed a closed session");
  } catch (err) {
    check(err.end?.kind === "closed", `follow answers a closed session's end as its error, got ${err}`);
  }
}

// Holds a session on the server the driver kills, says so, and reads the
// stream failed once the server is gone
async function checkDoomed(addr, scratch) {
  const client = makeClient("drain", "drain", "Drain", addr);
  await waitReady(client);
  const s = await openDrain(client, path.join(scratch, "ledger_doomed.txt"));
  // The driver reads this line and kills the doomed server
  console.log(`[bridge_client_node] doomed ${s.signed.park_token}`);
  const end = await endOf(s, "the doomed session's");
  if (checkEnd(end, "failed", false, "", "the doomed session")) {
    check(end.code === grpc.status.UNAVAILABLE, `the doomed stream ended UNAVAILABLE, got ${end.code}`);
  }
  s.close();
  client.close();
}

// Signs a Drain session and latches open and flaky on it
async function holdDrain(client, ledger) {
  const s = await openDrain(client, ledger);
  const id = s.signed.instance_id;
  const opened = await call(client, "Open", { instance_id: id, note: "handover" });
  check(opened.result === "ok" && opened.ok === "opened handover",
    "open latches on the first server");
  const landed = await call(client, "Flaky", { instance_id: id, n: FLAKY_COUNT });
  check(landed.result === "ok" && landed.ok === FLAKY_COUNT,
    "flaky lands on its retry on the first server");
  return s;
}

// Signs a Drain session, latches open, and breaks it, its stream still held
async function holdBroken(client, ledger) {
  const s = await openDrain(client, ledger);
  const id = s.signed.instance_id;
  const opened = await call(client, "Open", { instance_id: id, note: "broken" });
  check(opened.result === "ok" && opened.ok === "opened broken",
    "open latches on the session it breaks");
  await call(client, "Break", { instance_id: id });
  return s;
}

// Signs a DrainCourse session and waits for its course to rest at the wait
// for go, prepare latched
async function holdCourse(client, ledger) {
  const s = await openDrainCourseSession(client, {
    ledger,
    expected_hash: DrainCourseShapeHash.toString(),
  });
  check(s.signed.park_token !== "", "the DrainCourse signature carries a park token");
  const course = await waitUntil(() => getDrainCourseCourse(client, s),
    (c) => c.state === "COURSE_WAITING", WAIT_MS);
  check(course.state === "COURSE_WAITING",
    "the course rests at its wait for go on the first server");
  return s;
}

// Follows the Drain session onto the next server, reads the latches the
// first one set, and lands the rest
async function finishDrain(client, held) {
  const s = await followDrainSession(client, held);
  const id = s.signed.instance_id;
  check(s.signed.park_token === held.signed.park_token && s.signed.ledger === held.signed.ledger,
    "the resumed signature carries the same token and vow");
  let p = await call(client, "GetPartial", { instance_id: id });
  check(p.state === "PARTIAL" && sliceEq(p.fulfilled, ["open", "flaky"]),
    `open and flaky are still latched on the next server, read ${p.state} ${p.fulfilled}`);
  const slow = await call(client, "Slow", { instance_id: id, ms: "1" });
  check(slow.result === "ok" && slow.ok === "1", "slow lands after the claim");
  const fail = await call(client, "Fail", { instance_id: id, n: "1" });
  check(fail.result === "ok" && fail.ok === "1", "fail lands after the claim");
  p = await call(client, "GetPartial", { instance_id: id });
  check(p.state === "FULFILLED", "the Drain session fulfills on the next server");
  console.log(`[bridge_client_node] session ${held.signed.park_token} resumed as ${id} and FULFILLED`);
  s.close();
}

// Follows the broken session onto the next server and reads it Broken with
// open latched and its pledges refused
async function finishBroken(client, held) {
  const s = await followDrainSession(client, held);
  const id = s.signed.instance_id;
  const p = await call(client, "GetPartial", { instance_id: id });
  check(p.state === "BROKEN" && sliceEq(p.fulfilled, ["open"]),
    `the broken session reads Broken with open latched on the next server, read ${p.state} ${p.fulfilled}`);
  await expectCode(call(client, "Slow", { instance_id: id, ms: "1" }),
    grpc.status.FAILED_PRECONDITION, "slow", "a pledge on the broken session");
  console.log(`[bridge_client_node] session ${held.signed.park_token} resumed as ${id} and BROKEN`);
  s.close();
}

// Follows the DrainCourse session onto the next server, finds its course
// at the same wait, and hands go in
async function finishCourse(client, held) {
  const s = await followDrainCourseSession(client, held);
  const id = s.signed.instance_id;
  let course = await waitUntil(() => getDrainCourseCourse(client, s),
    (c) => c.state === "COURSE_WAITING", WAIT_MS);
  check(course.state === "COURSE_WAITING", "the course waits for go on the next server");
  let p = await call(client, "GetPartial", { instance_id: id });
  check(sliceEq(p.fulfilled, ["prepare"]), "prepare is still latched on the next server");
  await signalDrainCourseGo(client, s, { note: "go" });
  course = await waitUntil(() => getDrainCourseCourse(client, s),
    (c) => c.state === "COURSE_FINISHED", WAIT_MS);
  check(course.state === "COURSE_FINISHED", "the course runs to its end on the next server");
  p = await waitUntil(() => call(client, "GetPartial", { instance_id: id }),
    (r) => r.state === "FULFILLED", WAIT_MS);
  check(p.state === "FULFILLED", "the DrainCourse session fulfills on the next server");
  console.log(`[bridge_client_node] session ${held.signed.park_token} resumed as ${id} and FULFILLED`);
  s.close();
}

// Waits for the three streams to end and reads each end
async function endsHandedOver(held) {
  const isHost = checkEnd(await endOf(held.host, "the host driven session's"),
    "handed_over", true, held.host.signed.park_token, "the host driven session");
  const isEngine = checkEnd(await endOf(held.engine, "the engine driven session's"),
    "handed_over", true, held.engine.signed.park_token, "the engine driven session");
  const isBroken = checkEnd(await endOf(held.broken, "the broken session's"),
    "broken", true, held.broken.signed.park_token, "the broken session");
  return isHost && isEngine && isBroken;
}

export async function walk(addr, { peer, scratch, doomed }) {
  if (!peer || !scratch || !doomed) {
    check(false, "the handover walk takes --peer, the next server, --doomed, the server the " +
      "driver kills, and --scratch, a directory for its ledgers");
    return;
  }
  const host = makeClient("drain", "drain", "Drain", addr);
  const engine = makeClient("drain_course", "drain_course", "DrainCourse", addr);
  const next = makeClient("drain", "drain", "Drain", peer);
  await waitReady(host);
  await waitReady(engine);
  await checkClosed(host, next, scratch);
  await expectCode(resumeDrainSession(next, {
    park_token: UNKNOWN_TOKEN,
    expected_hash: DrainShapeHash.toString(),
  }), grpc.status.NOT_FOUND, "resume", "resuming a token no server issued");
  await checkDoomed(doomed, scratch);
  const held = {
    host: await holdDrain(host, path.join(scratch, "ledger_host.txt")),
    engine: await holdCourse(engine, path.join(scratch, "ledger_engine.txt")),
    broken: await holdBroken(host, path.join(scratch, "ledger_broken.txt")),
  };
  // The driver reads this line and asks the first server to stop
  console.log(`[bridge_client_node] holding ${held.host.signed.park_token} ` +
    `${held.engine.signed.park_token} ${held.broken.signed.park_token}`);
  if (!(await endsHandedOver(held))) {
    return;
  }
  await finishDrain(next, held.host);
  await finishCourse(makeClient("drain_course", "drain_course", "DrainCourse", peer), held.engine);
  await finishBroken(next, held.broken);
}
