// The rolling deploy from Go: a client that follows its sessions from a
// server that is asked to stop onto the next one. It holds two sessions on
// the server -addr names, a host driven Drain with open and flaky latched
// and an engine driven DrainCourse resting at its wait, says so on a line
// of its own, and waits for both streams to end. The driver that stands
// the servers up reads that line and sends the first server SIGTERM. Each
// stream ends UNAVAILABLE with the hand over message, and the client then
// calls the emitted wrapper's Resume helper with the session's park token
// on the server -peer names, reads the latches the first server set, and
// carries each session to Fulfilled there.
//
// The emitted wrapper reads the signature off the stream and holds it. A
// client that follows a session has to see the stream end as well, so the
// client the wrapper is handed here is the protoc client with its Session
// call wrapped: the stream it answers passes the signature through and
// then reads on to the end on a goroutine of its own.
package main

import (
	"context"
	"fmt"
	"path/filepath"
	"strings"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"

	"geasbridge/drain_coursepb"
	"geasbridge/drainpb"
)

const (
	handoverWait = 30 * time.Second
	// What a draining server's stream says when the session was handed over
	handoverDetail = "handed this session over"
	// The count flaky answers once its retry lands
	flakyCount = 7
)

// followedStream is a session stream that reports its own ending. The
// first Recv is the wrapper's read of the signature; after it a goroutine
// reads the stream to its end and leaves the ending on ended.
type followedStream[E any] struct {
	grpc.ServerStreamingClient[E]
	ended    chan error
	isSigned bool
}

func (f *followedStream[E]) Recv() (*E, error) {
	event, err := f.ServerStreamingClient.Recv()
	if err != nil || f.isSigned {
		return event, err
	}
	f.isSigned = true
	go f.readToEnd()
	return event, nil
}

func (f *followedStream[E]) readToEnd() {
	for {
		if _, err := f.ServerStreamingClient.Recv(); err != nil {
			f.ended <- err
			return
		}
	}
}

// followedDrain is a Drain client whose Session stream reports its ending
type followedDrain struct {
	drainpb.DrainClient
	ended chan error
}

func (f *followedDrain) Session(ctx context.Context, in *drainpb.SignRequest, opts ...grpc.CallOption) (
	grpc.ServerStreamingClient[drainpb.SessionEvent], error,
) {
	stream, err := f.DrainClient.Session(ctx, in, opts...)
	if err != nil {
		return nil, err
	}
	return &followedStream[drainpb.SessionEvent]{ServerStreamingClient: stream, ended: f.ended}, nil
}

// followedCourse is a DrainCourse client whose Session stream reports its ending
type followedCourse struct {
	drain_coursepb.DrainCourseClient
	ended chan error
}

func (f *followedCourse) Session(ctx context.Context, in *drain_coursepb.SignRequest, opts ...grpc.CallOption) (
	grpc.ServerStreamingClient[drain_coursepb.SessionEvent], error,
) {
	stream, err := f.DrainCourseClient.Session(ctx, in, opts...)
	if err != nil {
		return nil, err
	}
	return &followedStream[drain_coursepb.SessionEvent]{ServerStreamingClient: stream, ended: f.ended}, nil
}

// handedOver waits for a session stream to end and answers whether the
// server ended it by handing the session over
func handedOver(ended chan error, what string) bool {
	select {
	case err := <-ended:
		st, _ := status.FromError(err)
		isHandedOver := st.Code() == codes.Unavailable && strings.Contains(st.Message(), handoverDetail)
		check(isHandedOver, fmt.Sprintf("%s stream ended as a hand over, got %v", what, err))
		return isHandedOver
	case <-time.After(handoverWait):
		check(false, fmt.Sprintf("%s stream is still held after %v", what, handoverWait))
		return false
	}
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

// holdDrain signs a Drain session and latches open and flaky on it
func holdDrain(ctx context.Context, c drainpb.DrainClient, ledger string) *drainpb.DrainSession {
	s, err := drainpb.OpenDrainSession(ctx, c, &drainpb.SignRequest{
		Ledger:       proto.String(ledger),
		ExpectedHash: drainpb.DrainShapeHash,
	})
	if err != nil {
		check(false, fmt.Sprintf("the pinned Drain sign refused: %v", err))
		return nil
	}
	id := s.Signed.GetInstanceId()
	check(s.Signed.GetParkToken() != "", "the Drain signature carries a park token")
	opened, err := c.Open(ctx, &drainpb.OpenRequest{InstanceId: id, Note: "handover"})
	check(err == nil && opened.GetOk() == "opened handover", "open latches on the first server")
	landed, err := c.Flaky(ctx, &drainpb.FlakyRequest{InstanceId: id, N: flakyCount})
	check(err == nil && landed.GetOk() == flakyCount, "flaky lands on its retry on the first server")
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

// finishDrain resumes the Drain session on the next server, reads the
// latches the first one set, and lands the rest
func finishDrain(ctx context.Context, c drainpb.DrainClient, held *drainpb.Signed) {
	s, err := drainpb.ResumeDrainSession(ctx, c, &drainpb.ResumeRequest{
		ParkToken:    held.GetParkToken(),
		ExpectedHash: drainpb.DrainShapeHash,
	})
	if err != nil {
		check(false, fmt.Sprintf("the Drain resume refused: %v", err))
		return
	}
	defer s.Close()
	id := s.Signed.GetInstanceId()
	check(s.Signed.GetParkToken() == held.GetParkToken() && s.Signed.GetLedger() == held.GetLedger(),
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
	fmt.Printf("[bridge_client_go] session %s resumed as %d and FULFILLED\n", held.GetParkToken(), id)
}

// finishCourse resumes the DrainCourse session on the next server, finds
// its course at the same wait, and hands go in
func finishCourse(ctx context.Context, c drain_coursepb.DrainCourseClient, held *drain_coursepb.Signed) {
	s, err := drain_coursepb.ResumeDrainCourseSession(ctx, c, &drain_coursepb.ResumeRequest{
		ParkToken:    held.GetParkToken(),
		ExpectedHash: drain_coursepb.DrainCourseShapeHash,
	})
	if err != nil {
		check(false, fmt.Sprintf("the DrainCourse resume refused: %v", err))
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
	fmt.Printf("[bridge_client_go] session %s resumed as %d and FULFILLED\n", held.GetParkToken(), id)
}

func runHandover(ctx context.Context, conn *grpc.ClientConn, peer string, scratch string) {
	if peer == "" || scratch == "" {
		check(false, "the handover walk takes -peer, the next server, and -scratch, a directory for its ledgers")
		return
	}
	next, err := grpc.NewClient(peer, grpc.WithTransportCredentials(insecure.NewCredentials()),
		grpc.WithUnaryInterceptor(boundedCall))
	if err != nil {
		check(false, fmt.Sprintf("no channel to the next server: %v", err))
		return
	}
	defer next.Close()
	host := &followedDrain{DrainClient: drainpb.NewDrainClient(conn), ended: make(chan error, 1)}
	engine := &followedCourse{DrainCourseClient: drain_coursepb.NewDrainCourseClient(conn), ended: make(chan error, 1)}
	if !serverUp(func() error {
		_, err := host.GetPartial(ctx, &drainpb.PartialRequest{InstanceId: 1})
		return err
	}) {
		return
	}
	hostSession := holdDrain(ctx, host, filepath.Join(scratch, "ledger_host.txt"))
	engineSession := holdCourse(ctx, engine, filepath.Join(scratch, "ledger_engine.txt"))
	if hostSession == nil || engineSession == nil {
		return
	}
	// The driver reads this line and asks the first server to stop
	fmt.Printf("[bridge_client_go] holding %s %s\n",
		hostSession.Signed.GetParkToken(), engineSession.Signed.GetParkToken())
	isHostOver := handedOver(host.ended, "the host driven session's")
	isEngineOver := handedOver(engine.ended, "the engine driven session's")
	hostSession.Close()
	engineSession.Close()
	if !isHostOver || !isEngineOver {
		return
	}
	finishDrain(ctx, drainpb.NewDrainClient(next), hostSession.Signed)
	finishCourse(ctx, drain_coursepb.NewDrainCourseClient(next), engineSession.Signed)
}
