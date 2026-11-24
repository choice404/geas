// The rolling deploy from Node: a client that follows its sessions from a
// server that is asked to stop onto the next one. It holds two sessions on
// the server --addr names, a host driven Drain with open and flaky latched
// and an engine driven DrainCourse resting at its wait, says so on a line
// of its own, and waits for both streams to end. The driver that stands
// the servers up reads that line and sends the first server SIGTERM. Each
// stream ends UNAVAILABLE with the hand over message, and the client then
// calls the emitted wrapper's resume helper with the session's park token
// on the server --peer names, reads the latches the first server set, and
// carries each session to Fulfilled there.
//
// The emitted wrapper reads the signature off the stream and holds it. A
// client that follows a session has to see the stream end as well, and the
// wrapper asks only for something with a Session call, so the walk hands
// it one that listens for the stream's status on the way through.

import path from "node:path";

import grpc from "@grpc/grpc-js";

import {
  DrainCourseShapeHash,
  getDrainCourseCourse,
  openDrainCourseSession,
  resumeDrainCourseSession,
  signalDrainCourseGo,
} from "./gen/drain_course_session.ts";
import {
  DrainShapeHash,
  openDrainSession,
  resumeDrainSession,
} from "./gen/drain_session.ts";
import { call, check, makeClient, sliceEq, waitReady, waitUntil } from "./kit.mjs";

const WAIT_MS = 30000;

// What a draining server's stream says when the session was handed over
const HANDOVER_DETAIL = "handed this session over";

// The count flaky answers once its retry lands
const FLAKY_COUNT = "7";

// A client whose Session stream reports its ending: ended settles with the
// stream's status, or with null when the stream is still held after WAIT_MS
function followed(client) {
  let settle;
  const status = new Promise((resolve) => {
    settle = resolve;
  });
  const Session = (req) => {
    const stream = client.Session(req);
    stream.on("status", settle);
    return stream;
  };
  const ended = () => {
    let timer;
    const limit = new Promise((resolve) => {
      timer = setTimeout(() => resolve(null), WAIT_MS);
    });
    return Promise.race([status, limit]).finally(() => clearTimeout(timer));
  };
  return { Session, ended };
}

// Waits for a session stream to end and answers whether the server ended
// it by handing the session over
async function handedOver(follower, what) {
  const status = await follower.ended();
  if (status === null) {
    check(false, `${what} stream is still held after ${WAIT_MS}ms`);
    return false;
  }
  const isHandedOver = status.code === grpc.status.UNAVAILABLE &&
    String(status.details).includes(HANDOVER_DETAIL);
  check(isHandedOver, `${what} stream ended as a hand over, got ${status.code} ${status.details}`);
  return isHandedOver;
}

// Signs a Drain session and latches open and flaky on it
async function holdDrain(client, follower, ledger) {
  const s = await openDrainSession(follower, {
    ledger,
    expected_hash: DrainShapeHash.toString(),
  });
  const id = s.signed.instance_id;
  check(s.signed.park_token !== "", "the Drain signature carries a park token");
  const opened = await call(client, "Open", { instance_id: id, note: "handover" });
  check(opened.result === "ok" && opened.ok === "opened handover",
    "open latches on the first server");
  const landed = await call(client, "Flaky", { instance_id: id, n: FLAKY_COUNT });
  check(landed.result === "ok" && landed.ok === FLAKY_COUNT,
    "flaky lands on its retry on the first server");
  return s;
}

// Signs a DrainCourse session and waits for its course to rest at the wait
// for go, prepare latched
async function holdCourse(client, follower, ledger) {
  const s = await openDrainCourseSession(follower, {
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

// Resumes the Drain session on the next server, reads the latches the
// first one set, and lands the rest
async function finishDrain(client, held) {
  const s = await resumeDrainSession(client, {
    park_token: held.park_token,
    expected_hash: DrainShapeHash.toString(),
  });
  const id = s.signed.instance_id;
  check(s.signed.park_token === held.park_token && s.signed.ledger === held.ledger,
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
  console.log(`[bridge_client_node] session ${held.park_token} resumed as ${id} and FULFILLED`);
  s.close();
}

// Resumes the DrainCourse session on the next server, finds its course at
// the same wait, and hands go in
async function finishCourse(client, held) {
  const s = await resumeDrainCourseSession(client, {
    park_token: held.park_token,
    expected_hash: DrainCourseShapeHash.toString(),
  });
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
  console.log(`[bridge_client_node] session ${held.park_token} resumed as ${id} and FULFILLED`);
  s.close();
}

export async function walk(addr, { peer, scratch }) {
  if (!peer || !scratch) {
    check(false, "the handover walk takes --peer, the next server, and --scratch, a directory for its ledgers");
    return;
  }
  const host = makeClient("drain", "drain", "Drain", addr);
  const engine = makeClient("drain_course", "drain_course", "DrainCourse", addr);
  await waitReady(host);
  await waitReady(engine);
  const hostFollower = followed(host);
  const engineFollower = followed(engine);
  const hostSession = await holdDrain(host, hostFollower, path.join(scratch, "ledger_host.txt"));
  const engineSession = await holdCourse(engine, engineFollower,
    path.join(scratch, "ledger_engine.txt"));
  // The driver reads this line and asks the first server to stop
  console.log(`[bridge_client_node] holding ${hostSession.signed.park_token} ${engineSession.signed.park_token}`);
  const isHostOver = await handedOver(hostFollower, "the host driven session's");
  const isEngineOver = await handedOver(engineFollower, "the engine driven session's");
  if (!isHostOver || !isEngineOver) {
    return;
  }
  await finishDrain(makeClient("drain", "drain", "Drain", peer), hostSession.signed);
  await finishCourse(makeClient("drain_course", "drain_course", "DrainCourse", peer),
    engineSession.signed);
}
