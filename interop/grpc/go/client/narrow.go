// The narrow spelling from Go: interop/grpc/contracts/narrow.geas emitted
// with geas emit-proto --narrow and served by the generic bridge server. A
// Byte is a uint32 and a Char a string in protoc's Go output, and the
// server holds each to its own range off the marker the emitter trails the
// field with. Every body hands back what it was given, so each answer
// crossed the bridge twice. A Byte past 255, a Char that is empty or two
// scalar values, and a map key sent twice are each InvalidArgument.
package main

import (
	"context"
	"fmt"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/protobuf/proto"

	"geasbridge/narrowpb"
)

// One scalar value outside the basic plane, four UTF-8 bytes and one Char
const narrowClef = "\U0001D11E"

func narrowScalars(ctx context.Context, c narrowpb.NarrowClient, id uint64) {
	for _, b := range []uint32{0, 7, 255} {
		out, err := c.EchoByte(ctx, &narrowpb.EchoByteRequest{InstanceId: id, B: b})
		_, isOk := out.GetResult().(*narrowpb.ByteGlyphErrorResult_Ok)
		check(err == nil && isOk && out.GetOk() == b, fmt.Sprintf("the Byte %d crosses both ways", b))
	}
	for _, ch := range []string{"a", "é", narrowClef} {
		out, err := c.EchoChar(ctx, &narrowpb.EchoCharRequest{InstanceId: id, C: ch})
		check(err == nil && out.GetOk() == ch, fmt.Sprintf("the Char %q crosses both ways", ch))
	}
	out, err := c.Pick(ctx, &narrowpb.PickRequest{InstanceId: id, C: "k", B: 9, IsChar: true})
	check(err == nil && out.GetOk() == "k", "a Char crosses out on the Ok arm")
	out, err = c.Pick(ctx, &narrowpb.PickRequest{InstanceId: id, C: "k", B: 9})
	_, isErr := out.GetResult().(*narrowpb.CharByteResult_Err)
	check(err == nil && isErr && out.GetErr() == 9, "a Byte crosses out on the Err arm")
}

func narrowRefusals(ctx context.Context, c narrowpb.NarrowClient, id uint64) {
	_, err := c.EchoByte(ctx, &narrowpb.EchoByteRequest{InstanceId: id, B: 256})
	expectCode(err, codes.InvalidArgument, "a Byte of 256")
	_, err = c.EchoChar(ctx, &narrowpb.EchoCharRequest{InstanceId: id})
	expectCode(err, codes.InvalidArgument, "a Char left empty")
	_, err = c.EchoChar(ctx, &narrowpb.EchoCharRequest{InstanceId: id, C: "ab"})
	expectCode(err, codes.InvalidArgument, "a Char of two scalar values")
	_, err = c.EchoBytes(ctx, &narrowpb.EchoBytesRequest{InstanceId: id, Bs: []uint32{1, 256}})
	expectCode(err, codes.InvalidArgument, "a List<Byte> holding 256")
	twice := &narrowpb.CharIntMap{Entries: []*narrowpb.CharIntMapEntry{
		{Key: "a", Value: 1}, {Key: "a", Value: 2},
	}}
	_, err = c.EchoCounts(ctx, &narrowpb.EchoCountsRequest{InstanceId: id, Counts: twice})
	expectCode(err, codes.InvalidArgument, "a Char key sent twice")
}

func narrowDeclared(ctx context.Context, c narrowpb.NarrowClient, id uint64) {
	glyph := &narrowpb.Glyph{Code: 200, Letter: "λ", Accent: proto.String("´")}
	out, err := c.EchoGlyph(ctx, &narrowpb.EchoGlyphRequest{InstanceId: id, G: glyph})
	check(err == nil && proto.Equal(out.GetOk(), glyph), "a record's Byte, Char, and Option<Char> cross")
	mark := &narrowpb.Mark{Arm: &narrowpb.Mark_Accented{
		Accented: &narrowpb.MarkAccented{Base: "ñ", Weight: 255},
	}}
	echoed, err := c.EchoMark(ctx, &narrowpb.EchoMarkRequest{InstanceId: id, M: mark})
	check(err == nil && proto.Equal(echoed.GetOk(), mark), "a sum arm's Char and Byte cross")
	maybe, err := c.EchoMaybe(ctx, &narrowpb.EchoMaybeRequest{InstanceId: id, C: proto.String("m")})
	check(err == nil && maybe.Value != nil && maybe.GetValue() == "m", "a Some of a Char crosses")
	maybe, err = c.EchoMaybe(ctx, &narrowpb.EchoMaybeRequest{InstanceId: id})
	check(err == nil && maybe.Value == nil, "a None of a Char crosses unset")
}

func narrowContainers(ctx context.Context, c narrowpb.NarrowClient, id uint64) {
	bs, err := c.EchoBytes(ctx, &narrowpb.EchoBytesRequest{InstanceId: id, Bs: []uint32{0, 128, 255}})
	got := bs.GetOk().GetValues()
	check(err == nil && len(got) == 3 && got[0] == 0 && got[1] == 128 && got[2] == 255,
		"a List<Byte> crosses as a list, each element a Byte")
	cs, err := c.EchoChars(ctx, &narrowpb.EchoCharsRequest{InstanceId: id, Cs: []string{"a", narrowClef}})
	check(err == nil && sliceEq(cs.GetOk().GetValues(), "a", narrowClef),
		"a List<Char> crosses, each element one scalar value")
	counts := &narrowpb.CharIntMap{Entries: []*narrowpb.CharIntMapEntry{
		{Key: "b", Value: 2}, {Key: narrowClef, Value: -1}, {Key: "a", Value: 1},
	}}
	cm, err := c.EchoCounts(ctx, &narrowpb.EchoCountsRequest{InstanceId: id, Counts: counts})
	check(err == nil && proto.Equal(cm.GetOk(), counts), "a Map keyed by Char crosses in entry order")
	table := &narrowpb.ByteCharMap{Entries: []*narrowpb.ByteCharMapEntry{
		{Key: 255, Value: "z"}, {Key: 0, Value: "é"},
	}}
	tm, err := c.EchoTable(ctx, &narrowpb.EchoTableRequest{InstanceId: id, Table: table})
	check(err == nil && proto.Equal(tm.GetOk(), table),
		"a Map keyed by Byte with Char values crosses in entry order")
	pair := &narrowpb.CharIntTuple{Item1: "q", Item2: -5}
	tp, err := c.EchoPair(ctx, &narrowpb.EchoPairRequest{InstanceId: id, Pair: pair})
	check(err == nil && proto.Equal(tp.GetOk(), pair), "a Tuple with a Char crosses")
}

// narrowVows signs with a Char and a Byte override under the pinned hash,
// reads them off the signature, and has the contract read them back.
func narrowVows(ctx context.Context, c narrowpb.NarrowClient) *narrowpb.NarrowSession {
	_, err := narrowpb.OpenNarrowSession(ctx, c, &narrowpb.SignRequest{Initial: proto.String("gh")})
	expectCode(err, codes.InvalidArgument, "a Char vow of two scalar values")
	_, err = narrowpb.OpenNarrowSession(ctx, c, &narrowpb.SignRequest{Level: proto.Uint32(256)})
	expectCode(err, codes.InvalidArgument, "a Byte vow of 256")
	s, err := narrowpb.OpenNarrowSession(ctx, c, &narrowpb.SignRequest{
		Initial:      proto.String(narrowClef),
		Level:        proto.Uint32(255),
		ExpectedHash: narrowpb.NarrowShapeHash,
	})
	if err != nil {
		check(false, fmt.Sprintf("the pinned narrow sign refused: %v", err))
		return nil
	}
	check(s.Signed.GetInitial() == narrowClef && s.Signed.GetLevel() == 255,
		"a Char and a Byte vow override land")
	out, err := c.Vows(ctx, &narrowpb.VowsRequest{InstanceId: s.Signed.GetInstanceId()})
	check(err == nil && out.GetOk().GetItem1() == narrowClef && out.GetOk().GetItem2() == 255,
		"the contract reads the vows the client signed with")
	return s
}

func runNarrow(ctx context.Context, conn *grpc.ClientConn) {
	c := narrowpb.NewNarrowClient(conn)
	if !serverUp(func() error {
		_, err := c.GetPartial(ctx, &narrowpb.PartialRequest{InstanceId: 1})
		return err
	}) {
		return
	}
	s := narrowVows(ctx, c)
	if s == nil {
		return
	}
	defer s.Close()
	id := s.Signed.GetInstanceId()
	narrowRefusals(ctx, c, id)
	narrowScalars(ctx, c, id)
	narrowDeclared(ctx, c, id)
	narrowContainers(ctx, c, id)

	err := s.SignalStamped(ctx, c, &narrowpb.SignalStampedRequest{Letter: "st"})
	expectCode(err, codes.InvalidArgument, "a signal whose Char holds two scalar values")
	err = s.SignalStamped(ctx, c, &narrowpb.SignalStampedRequest{Letter: narrowClef})
	check(err == nil, "a signal's Char parameter lands")
	p, err := c.GetPartial(ctx, &narrowpb.PartialRequest{InstanceId: id})
	check(err == nil && p.GetState() == narrowpb.ContractState_FULFILLED && len(p.GetBroken()) == 0,
		"every pledge latched Ok, so no refusal ran a body")
	fmt.Printf("[bridge_client_go] narrow %d, Byte and Char crossed in every position\n", id)
}
