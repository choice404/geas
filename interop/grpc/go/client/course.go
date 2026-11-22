// The engine driven order saga from Go: skeleton/order_course.geas served
// by the generic bridge server. The emitted surface carries no pledge rpc,
// the course runs every step on the server through the handler bodies it
// was started with, and this client only opens the session, watches the
// course through the wrapper's GetCourse, hands the delivered signal in,
// and reads the course FINISHED and the saga Fulfilled.
package main

import (
	"context"
	"fmt"
	"time"

	"google.golang.org/grpc"

	"geasbridge/order_coursepb"
)

const courseWait = 10 * time.Second

// The select's step as geas dump-course numbers it. The together before it
// also rests the course WAITING, at step 3 with no wait due, while its two
// calls run on the pool, so a walk waits for this step and its deadline
const selectStep = 5

func courseUntil(ctx context.Context, s *order_coursepb.OrderCourseSession, c order_coursepb.OrderCourseClient,
	isDone func(*order_coursepb.CourseReply) bool) *order_coursepb.CourseReply {
	deadline := time.Now().Add(courseWait)
	for {
		reply, err := s.GetCourse(ctx, c)
		if err != nil {
			check(false, fmt.Sprintf("GetCourse: %v", err))
			return &order_coursepb.CourseReply{}
		}
		if isDone(reply) || time.Now().After(deadline) {
			return reply
		}
		time.Sleep(10 * time.Millisecond)
	}
}

// atSelect holds once the course rests at its select with the timeout's
// deadline stored
func atSelect(reply *order_coursepb.CourseReply) bool {
	return reply.GetState() == order_coursepb.CourseState_COURSE_WAITING &&
		reply.GetStep() == selectStep && reply.GetWaitDueMs() > 0
}

// partialUntil polls GetPartial until the contract reads want or the wait
// runs out, and answers the last reading
func partialUntil(ctx context.Context, c order_coursepb.OrderCourseClient, id uint64,
	want order_coursepb.ContractState) (*order_coursepb.PartialReply, error) {
	deadline := time.Now().Add(courseWait)
	for {
		p, err := c.GetPartial(ctx, &order_coursepb.PartialRequest{InstanceId: id})
		if err != nil || p.GetState() == want || time.Now().After(deadline) {
			return p, err
		}
		time.Sleep(10 * time.Millisecond)
	}
}

func isFinished(reply *order_coursepb.CourseReply) bool {
	return reply.GetState() == order_coursepb.CourseState_COURSE_FINISHED
}

func runCourse(ctx context.Context, conn *grpc.ClientConn) {
	c := order_coursepb.NewOrderCourseClient(conn)
	if !serverUp(func() error {
		_, err := c.GetPartial(ctx, &order_coursepb.PartialRequest{InstanceId: 1})
		return err
	}) {
		return
	}
	s, err := order_coursepb.OpenOrderCourseSession(ctx, c, &order_coursepb.SignRequest{
		ExpectedHash: order_coursepb.OrderCourseShapeHash,
	})
	if err != nil {
		check(false, fmt.Sprintf("the pinned course sign refused: %v", err))
		return
	}
	defer s.Close()
	id := s.Signed.GetInstanceId()

	reply := courseUntil(ctx, s, c, atSelect)
	check(atSelect(reply), "the course rests at its select with a wait due")
	p, err := c.GetPartial(ctx, &order_coursepb.PartialRequest{InstanceId: id})
	check(err == nil && p.GetState() == order_coursepb.ContractState_PARTIAL,
		"the course landed its steps and waits on delivered")

	err = s.SignalDelivered(ctx, c, &order_coursepb.SignalDeliveredRequest{
		Tracking: &order_coursepb.Tracking{Carrier: "ACME", Code: "T-R-sku-1"},
	})
	check(err == nil, "the delivered signal lands")
	reply = courseUntil(ctx, s, c, isFinished)
	check(isFinished(reply), "the course ran to its end")
	p, err = partialUntil(ctx, c, id, order_coursepb.ContractState_FULFILLED)
	check(err == nil && p.GetState() == order_coursepb.ContractState_FULFILLED, "the course fulfilled the saga")
	fmt.Printf("[bridge_client_go] course %d finished, saga FULFILLED\n", id)
}
