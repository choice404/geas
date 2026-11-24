// The rolling deploy from Go: a client that reads how each of its sessions
// ended and follows the ones a server asked to stop handed over onto the
// next one, through nothing but the emitted session wrapper's Done, End,
// and Follow.
//
// The walk first closes a session itself and reads it closed, resumes a
// token no server issued and reads NOT_FOUND, and holds a session on the
// server -doomed names, says so on a line of its own, and reads it failed
// once the driver kills that server. Then it holds three sessions on the
// server -addr names, a host driven Drain with open and flaky latched, an
// engine driven DrainCourse resting at its wait, and a Drain it broke with
// Break, says so on a line of its own, and waits for all three streams to
// end. The driver sends the first server SIGTERM. The first two end handed
// over and the broken one ends broken with the row its break wrote handed
// over, and the client follows each onto the server -peer names, reads
// the latches the first server set, carries the first two to Fulfilled,
// and reads the broken one Broken with its pledges refused.
package main

import (
	"context"
	"errors"
	"fmt"
	"path/filepath"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/protobuf/proto"

	"geasbridge/drain_coursepb"
	"geasbridge/drainpb"
)

const (
	handoverWait = 30 * time.Second
	// The count flaky answers once its retry lands
	flakyCount = 7
	// A park token no server ever issued
	unknownToken = "no-such-token"
)

// handoverServers names what the walk reaches beside the first server
type handoverServers struct {
	peer    string
	doomed  string
	scratch string
}

// dial opens a channel whose unary calls run under the walk's deadline
func dial(addr string) (*grpc.ClientConn, error) {
	return grpc.NewClient(addr, grpc.WithTransportCredentials(insecure.NewCredentials()),
		grpc.WithUnaryInterceptor(boundedCall))
}

// endOf waits for a session's stream to end and answers how it ended, nil
// when it is still held after handoverWait
func endOf[T any](done <-chan struct{}, end func() *T, what string) *T {
	select {
	case <-done:
		return end()
	case <-time.After(handoverWait):
		check(false, fmt.Sprintf("%s stream is still held after %v", what, handoverWait))
		return nil
	}
}

// checkEnd demands an end of one kind, handed over or not, with the token
// it should carry
func checkEnd(end *drainpb.SessionEnd, kind drainpb.SessionEndKind, handedOver bool, token string, what string) bool {
	if end == nil {
		return false
	}
	isWanted := end.Kind == kind && end.HandedOver == handedOver && end.ParkToken == token
	check(isWanted, fmt.Sprintf("%s ended %v handed over %v token %q, got %v handed over %v token %q (%v %s)",
		what, kind, handedOver, token, end.Kind, end.HandedOver, end.ParkToken, end.Code, end.Message))
	return isWanted
}

// pollUntil reads until isDone holds on the reading, the read fails, or
// the wait runs out, and answers the last reading
func pollUntil[T any](read func() (T, error), isDone func(T) bool) (T, error) {
	deadline := time.Now().Add(handoverWait)
	for {
		reading, err := read()
		if err != nil || isDone(reading) || time.Now().After(deadline) {
			return reading, err
		}
		time.Sleep(10 * time.Millisecond)
	}
}

func courseIs(want drain_coursepb.CourseState) func(*drain_coursepb.CourseReply) bool {
	return func(reply *drain_coursepb.CourseReply) bool { return reply.GetState() == want }
}

// openDrain signs a Drain session with a ledger of its own
func openDrain(ctx context.Context, c drainpb.DrainClient, ledger string) *drainpb.DrainSession {
	s, err := drainpb.OpenDrainSession(ctx, c, &drainpb.SignRequest{
		Ledger:       proto.String(ledger),
		ExpectedHash: drainpb.DrainShapeHash,
	})
	if err != nil {
		check(false, fmt.Sprintf("the pinned Drain sign refused: %v", err))
		return nil
	}
	check(s.Signed.GetParkToken() != "", "the Drain signature carries a park token")
	return s
}

// checkClosed closes a session and reads it closed, with no token for
// Follow to resume
func checkClosed(ctx context.Context, c, next drainpb.DrainClient, scratch string) {
	s := openDrain(ctx, c, filepath.Join(scratch, "ledger_closed.txt"))
	if s == nil {
		return
	}
	check(s.End() == nil, "a held session has no end yet")
	s.Close()
	end := endOf(s.Done(), s.End, "the closed session's")
	checkEnd(end, drainpb.SessionClosed, false, "", "the closed session")
	_, err := drainpb.FollowDrainSession(ctx, next, s)
	var followed drainpb.SessionEnd
	check(errors.As(err, &followed) && followed.Kind == drainpb.SessionClosed,
		fmt.Sprintf("follow answers a closed session's end as its error, got %v", err))
}

// checkUnknownToken resumes a token no server issued
func checkUnknownToken(ctx context.Context, next drainpb.DrainClient) {
	_, err := drainpb.ResumeDrainSession(ctx, next, &drainpb.ResumeRequest{
		ParkToken:    unknownToken,
		ExpectedHash: drainpb.DrainShapeHash,
	})
	expectCode(err, codes.NotFound, "resuming a token no server issued")
}

// checkDoomed holds a session on the server the driver kills, says so,
// and reads the stream failed once the server is gone
func checkDoomed(ctx context.Context, addr string, scratch string) {
	conn, err := dial(addr)
	if err != nil {
		check(false, fmt.Sprintf("no channel to the doomed server: %v", err))
		return
	}
	defer conn.Close()
	c := drainpb.NewDrainClient(conn)
	s := openDrain(ctx, c, filepath.Join(scratch, "ledger_doomed.txt"))
	if s == nil {
		return
	}
	defer s.Close()
	// The driver reads this line and kills the doomed server
	fmt.Printf("[bridge_client_go] doomed %s\n", s.Signed.GetParkToken())
	end := endOf(s.Done(), s.End, "the doomed session's")
	if checkEnd(end, drainpb.SessionFailed, false, "", "the doomed session") {
		check(end.Code == codes.Unavailable, fmt.Sprintf("the doomed stream ended UNAVAILABLE, got %v", end.Code))
	}
}

// holdDrain signs a Drain session and latches open and flaky on it
func holdDrain(ctx context.Context, c drainpb.DrainClient, ledger string) *drainpb.DrainSession {
	s := openDrain(ctx, c, ledger)
	if s == nil {
		return nil
	}
	id := s.Signed.GetInstanceId()
	opened, err := c.Open(ctx, &drainpb.OpenRequest{InstanceId: id, Note: "handover"})
	check(err == nil && opened.GetOk() == "opened handover", "open latches on the first server")
	landed, err := c.Flaky(ctx, &drainpb.FlakyRequest{InstanceId: id, N: flakyCount})
	check(err == nil && landed.GetOk() == flakyCount, "flaky lands on its retry on the first server")
	return s
}

// holdBroken signs a Drain session, latches open, and breaks it, its
// stream still held
func holdBroken(ctx context.Context, c drainpb.DrainClient, ledger string) *drainpb.DrainSession {
	s := openDrain(ctx, c, ledger)
	if s == nil {
		return nil
	}
	id := s.Signed.GetInstanceId()
	opened, err := c.Open(ctx, &drainpb.OpenRequest{InstanceId: id, Note: "broken"})
	check(err == nil && opened.GetOk() == "opened broken", "open latches on the session it breaks")
	_, err = c.Break(ctx, &drainpb.BreakRequest{InstanceId: id})
	check(err == nil, fmt.Sprintf("the Break lands on the first server: %v", err))
	return s
}

// holdCourse signs a DrainCourse session and waits for its course to rest
// at the wait for go, prepare latched
func holdCourse(ctx context.Context, c drain_coursepb.DrainCourseClient, ledger string) *drain_coursepb.DrainCourseSession {
	s, err := drain_coursepb.OpenDrainCourseSession(ctx, c, &drain_coursepb.SignRequest{
		Ledger:       proto.String(ledger),
		ExpectedHash: drain_coursepb.DrainCourseShapeHash,
	})
	if err != nil {
		check(false, fmt.Sprintf("the pinned DrainCourse sign refused: %v", err))
		return nil
	}
	check(s.Signed.GetParkToken() != "", "the DrainCourse signature carries a park token")
	reply, err := pollUntil(func() (*drain_coursepb.CourseReply, error) { return s.GetCourse(ctx, c) },
		courseIs(drain_coursepb.CourseState_COURSE_WAITING))
	check(err == nil && reply.GetState() == drain_coursepb.CourseState_COURSE_WAITING,
		"the course rests at its wait for go on the first server")
	return s
}

// finishDrain follows the Drain session onto the next server, reads the
// latches the first one set, and lands the rest
func finishDrain(ctx context.Context, c drainpb.DrainClient, held *drainpb.DrainSession) {
	s, err := drainpb.FollowDrainSession(ctx, c, held)
	if err != nil {
		check(false, fmt.Sprintf("the Drain follow refused: %v", err))
		return
	}
	defer s.Close()
	id := s.Signed.GetInstanceId()
	check(s.Signed.GetParkToken() == held.Signed.GetParkToken() && s.Signed.GetLedger() == held.Signed.GetLedger(),
		"the resumed signature carries the same token and vow")
	p, err := c.GetPartial(ctx, &drainpb.PartialRequest{InstanceId: id})
	check(err == nil && p.GetState() == drainpb.ContractState_PARTIAL && sliceEq(p.GetFulfilled(), "open", "flaky"),
		fmt.Sprintf("open and flaky are still latched on the next server, read %v %v", p.GetState(), p.GetFulfilled()))
	slow, err := c.Slow(ctx, &drainpb.SlowRequest{InstanceId: id, Ms: 1})
	check(err == nil && slow.GetOk() == 1, "slow lands after the claim")
	fail, err := c.Fail(ctx, &drainpb.FailRequest{InstanceId: id, N: 1})
	check(err == nil && fail.GetOk() == 1, "fail lands after the claim")
	p, err = c.GetPartial(ctx, &drainpb.PartialRequest{InstanceId: id})
	check(err == nil && p.GetState() == drainpb.ContractState_FULFILLED, "the Drain session fulfills on the next server")
	fmt.Printf("[bridge_client_go] session %s resumed as %d and FULFILLED\n", held.Signed.GetParkToken(), id)
}

// finishBroken follows the broken session onto the next server and reads
// it Broken with open latched and its pledges refused
func finishBroken(ctx context.Context, c drainpb.DrainClient, held *drainpb.DrainSession) {
	s, err := drainpb.FollowDrainSession(ctx, c, held)
	if err != nil {
		check(false, fmt.Sprintf("the broken session's follow refused: %v", err))
		return
	}
	defer s.Close()
	id := s.Signed.GetInstanceId()
	p, err := c.GetPartial(ctx, &drainpb.PartialRequest{InstanceId: id})
	check(err == nil && p.GetState() == drainpb.ContractState_BROKEN && sliceEq(p.GetFulfilled(), "open"),
		fmt.Sprintf("the broken session reads Broken with open latched on the next server, read %v %v",
			p.GetState(), p.GetFulfilled()))
	_, err = c.Slow(ctx, &drainpb.SlowRequest{InstanceId: id, Ms: 1})
	expectCode(err, codes.FailedPrecondition, "a pledge on the broken session")
	fmt.Printf("[bridge_client_go] session %s resumed as %d and BROKEN\n", held.Signed.GetParkToken(), id)
}

// finishCourse follows the DrainCourse session onto the next server, finds
// its course at the same wait, and hands go in
func finishCourse(ctx context.Context, c drain_coursepb.DrainCourseClient, held *drain_coursepb.DrainCourseSession) {
	s, err := drain_coursepb.FollowDrainCourseSession(ctx, c, held)
	if err != nil {
		check(false, fmt.Sprintf("the DrainCourse follow refused: %v", err))
		return
	}
	defer s.Close()
	id := s.Signed.GetInstanceId()
	readCourse := func() (*drain_coursepb.CourseReply, error) { return s.GetCourse(ctx, c) }
	reply, err := pollUntil(readCourse, courseIs(drain_coursepb.CourseState_COURSE_WAITING))
	check(err == nil && reply.GetState() == drain_coursepb.CourseState_COURSE_WAITING,
		"the course waits for go on the next server")
	p, err := c.GetPartial(ctx, &drain_coursepb.PartialRequest{InstanceId: id})
	check(err == nil && sliceEq(p.GetFulfilled(), "prepare"), "prepare is still latched on the next server")
	err = s.SignalGo(ctx, c, &drain_coursepb.SignalGoRequest{Note: "go"})
	check(err == nil, fmt.Sprintf("the go signal lands on the next server: %v", err))
	reply, err = pollUntil(readCourse, courseIs(drain_coursepb.CourseState_COURSE_FINISHED))
	check(err == nil && reply.GetState() == drain_coursepb.CourseState_COURSE_FINISHED,
		"the course runs to its end on the next server")
	p, err = pollUntil(func() (*drain_coursepb.PartialReply, error) {
		return c.GetPartial(ctx, &drain_coursepb.PartialRequest{InstanceId: id})
	}, func(r *drain_coursepb.PartialReply) bool {
		return r.GetState() == drain_coursepb.ContractState_FULFILLED
	})
	check(err == nil && p.GetState() == drain_coursepb.ContractState_FULFILLED,
		"the DrainCourse session fulfills on the next server")
	fmt.Printf("[bridge_client_go] session %s resumed as %d and FULFILLED\n", held.Signed.GetParkToken(), id)
}

// heldSessions are the three sessions the first server hands over
type heldSessions struct {
	host   *drainpb.DrainSession
	engine *drain_coursepb.DrainCourseSession
	broken *drainpb.DrainSession
}

// holdOnFirst holds the three sessions on the first server, nil when one
// of them did not sign
func holdOnFirst(ctx context.Context, conn *grpc.ClientConn, scratch string) *heldSessions {
	host := drainpb.NewDrainClient(conn)
	engine := drain_coursepb.NewDrainCourseClient(conn)
	held := &heldSessions{
		host:   holdDrain(ctx, host, filepath.Join(scratch, "ledger_host.txt")),
		engine: holdCourse(ctx, engine, filepath.Join(scratch, "ledger_engine.txt")),
		broken: holdBroken(ctx, host, filepath.Join(scratch, "ledger_broken.txt")),
	}
	if held.host == nil || held.engine == nil || held.broken == nil {
		return nil
	}
	return held
}

// endsHandedOver waits for the three streams to end and reads each end
func endsHandedOver(held *heldSessions) bool {
	hostEnd := endOf(held.host.Done(), held.host.End, "the host driven session's")
	isHost := checkEnd(hostEnd, drainpb.SessionHandedOver, true, held.host.Signed.GetParkToken(),
		"the host driven session")
	engineEnd := endOf(held.engine.Done(), held.engine.End, "the engine driven session's")
	isEngine := engineEnd != nil && engineEnd.Kind == drain_coursepb.SessionHandedOver &&
		engineEnd.ParkToken == held.engine.Signed.GetParkToken()
	check(isEngine, fmt.Sprintf("the engine driven session ended handed over, got %+v", engineEnd))
	brokenEnd := endOf(held.broken.Done(), held.broken.End, "the broken session's")
	isBroken := checkEnd(brokenEnd, drainpb.SessionBroken, true, held.broken.Signed.GetParkToken(),
		"the broken session")
	return isHost && isEngine && isBroken
}

func runHandover(ctx context.Context, conn *grpc.ClientConn, servers handoverServers) {
	if servers.peer == "" || servers.doomed == "" || servers.scratch == "" {
		check(false, "the handover walk takes -peer, the next server, -doomed, the server the driver kills, "+
			"and -scratch, a directory for its ledgers")
		return
	}
	next, err := dial(servers.peer)
	if err != nil {
		check(false, fmt.Sprintf("no channel to the next server: %v", err))
		return
	}
	defer next.Close()
	host := drainpb.NewDrainClient(conn)
	if !serverUp(func() error {
		_, err := host.GetPartial(ctx, &drainpb.PartialRequest{InstanceId: 1})
		return err
	}) {
		return
	}
	checkClosed(ctx, host, drainpb.NewDrainClient(next), servers.scratch)
	checkUnknownToken(ctx, drainpb.NewDrainClient(next))
	checkDoomed(ctx, servers.doomed, servers.scratch)
	held := holdOnFirst(ctx, conn, servers.scratch)
	if held == nil {
		return
	}
	// The driver reads this line and asks the first server to stop
	fmt.Printf("[bridge_client_go] holding %s %s %s\n", held.host.Signed.GetParkToken(),
		held.engine.Signed.GetParkToken(), held.broken.Signed.GetParkToken())
	if !endsHandedOver(held) {
		return
	}
	finishDrain(ctx, drainpb.NewDrainClient(next), held.host)
	finishCourse(ctx, drain_coursepb.NewDrainCourseClient(next), held.engine)
	finishBroken(ctx, drainpb.NewDrainClient(next), held.broken)
}
