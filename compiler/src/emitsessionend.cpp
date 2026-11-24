// The ending every session wrapper emit-proto writes carries, fixed text
// once per file that names no contract: the four kinds a session's stream
// ends as, handed over, broken, closed, and failed, the end a handle
// answers, and the watch that reads a stream's status to tell them apart.
// A draining bridge server names the ending in the stream's trailing
// metadata under geas-session-end; a server that names none is read by
// its code and message alone, so a hand over still reads as one
#include "emitproto.hpp"

namespace geas {
namespace {

// The Go ending every session handle of a file shares, once per file: the
// kinds, the end a handle answers, and the watch that reads a stream to
// its end
constexpr std::string_view goSessionEnd =
    R"GO(// SessionEndKind says how a session's stream ended.
type SessionEndKind int

const (
	// SessionHandedOver is a session a draining server parked and handed
	// over: Resume its ParkToken on another server holding the same store.
	SessionHandedOver SessionEndKind = iota + 1
	// SessionBroken is a session that ended Broken. HandedOver says whether
	// the row its break wrote was handed over, and a Resume of its
	// ParkToken then reads the broken session on another server.
	SessionBroken
	// SessionClosed is a session the client ended with Close.
	SessionClosed
	// SessionFailed is a stream that ended any other way, a server that
	// died or a drain that could not hand the session over among them.
	SessionFailed
)

// String names the kind in plain words.
func (k SessionEndKind) String() string {
	switch k {
	case SessionHandedOver:
		return "handed over"
	case SessionBroken:
		return "broken"
	case SessionClosed:
		return "closed"
	case SessionFailed:
		return "failed"
	}
	return fmt.Sprintf("SessionEndKind(%d)", int(k))
}

// SessionEnd is how a session's stream ended: its kind, whether the
// session was handed over and the park token a Resume on another server
// takes when it was, and the status the stream ended with. A SessionEnd is
// also the error a Follow answers for an end that carries no token.
type SessionEnd struct {
	Kind       SessionEndKind
	HandedOver bool
	ParkToken  string
	Code       codes.Code
	Message    string
}

// Error says how the session ended.
func (e SessionEnd) Error() string {
	return fmt.Sprintf("the session ended %v: %v %s", e.Kind, e.Code, e.Message)
}

// The trailing metadata key a draining server names a session's ending under
const sessionEndKey = "geas-session-end"

// What a draining server's status says when it handed a session over, read
// when the trailing metadata names no ending
const sessionHandoverDetail = "handed this session over"

// sessionEndOf reads a stream's ending off the error its last Recv
// answered, the word its trailing metadata carries, whether the client
// closed it, and the park token its signature carried.
func sessionEndOf(err error, words []string, isClosed bool, token string) SessionEnd {
	st := status.Convert(err)
	if err == io.EOF {
		st = status.New(codes.OK, "")
	}
	end := SessionEnd{Kind: SessionFailed, Code: st.Code(), Message: st.Message()}
	word := ""
	if len(words) > 0 {
		word = words[0]
	}
	isHandoverDetail := word == "" && end.Code == codes.Unavailable &&
		strings.Contains(end.Message, sessionHandoverDetail)
	switch {
	case word == "handed-over" || isHandoverDetail:
		end.Kind, end.HandedOver, end.ParkToken = SessionHandedOver, true, token
	case word == "handed-over-broken":
		end.Kind, end.HandedOver, end.ParkToken = SessionBroken, true, token
	case word == "broken":
		end.Kind = SessionBroken
	case word == "" && isClosed && end.Code == codes.Canceled:
		end.Kind = SessionClosed
	}
	return end
}

// sessionWatch reads a session stream to its end once something asks how
// it ended, and holds the answer.
type sessionWatch struct {
	once     sync.Once
	done     chan struct{}
	isClosed atomic.Bool
	end      SessionEnd
}

// watchSession starts the read, once, and answers the channel closed at
// the stream's end. Every event after the signature is read past.
func watchSession[E any](w *sessionWatch, stream grpc.ServerStreamingClient[E], token string) <-chan struct{} {
	w.once.Do(func() {
		w.done = make(chan struct{})
		go func() {
			var err error
			for err == nil {
				_, err = stream.Recv()
			}
			w.end = sessionEndOf(err, stream.Trailer().Get(sessionEndKey), w.isClosed.Load(), token)
			close(w.done)
		}()
	})
	return w.done
}
)GO";

// The TypeScript ending every session of a file shares, once per file:
// the kinds, the end a session settles with, and the watch over a
// stream's status
constexpr std::string_view tsSessionEnd =
    R"TS(// How a session's stream ended. handed_over: a draining server parked the
// session and handed it over, so its park_token resumes on another server
// holding the same store. broken: the session ended Broken, handed_over
// saying whether the row its break wrote was handed over with the
// park_token. closed: the client called close. failed: the stream ended
// any other way, a server that died or a drain that could not hand the
// session over among them.
export type SessionEndKind = "handed_over" | "broken" | "closed" | "failed";

export interface SessionEnd {
  kind: SessionEndKind;
  handed_over: boolean;
  park_token: string;  // what a Resume on another server takes; empty when nothing was handed over
  code: number;  // the gRPC status code the stream ended with
  details: string;  // the status message the stream ended with
}

// The status a session stream ends with, the part of grpc-js's the
// wrapper reads, and the event that carries it.
interface SessionStatus {
  code: number;
  details: string;
  metadata?: { get(key: string): unknown[] };
}

interface SessionStatusStream {
  on(event: "status", listener: (status: SessionStatus) => void): unknown;
}

// The trailing metadata key a draining server names a session's ending
// under, and what its status says when it handed a session over, read
// when the trailing metadata names no ending
const SESSION_END_KEY = "geas-session-end";
const SESSION_HANDOVER_DETAIL = "handed this session over";

// The gRPC codes an ending reads
const CODE_CANCELLED = 1;
const CODE_UNAVAILABLE = 14;

// Reads a stream's ending off its status, whether the client closed it,
// and the park token its signature carried.
function sessionEndOf(status: SessionStatus, isClosed: boolean, token: string): SessionEnd {
  const word = String(status.metadata?.get(SESSION_END_KEY)[0] ?? "");
  const details = String(status.details ?? "");
  const end: SessionEnd = { kind: "failed", handed_over: false, park_token: "", code: status.code, details };
  const isHandoverDetail = word === "" && status.code === CODE_UNAVAILABLE &&
    details.includes(SESSION_HANDOVER_DETAIL);
  if (word === "handed-over" || isHandoverDetail) {
    return { ...end, kind: "handed_over", handed_over: true, park_token: token };
  }
  if (word === "handed-over-broken") {
    return { ...end, kind: "broken", handed_over: true, park_token: token };
  }
  if (word === "broken") {
    return { ...end, kind: "broken" };
  }
  if (word === "" && isClosed && status.code === CODE_CANCELLED) {
    return { ...end, kind: "closed" };
  }
  return end;
}

// One stream's ending, watched from the moment it opens: the park token
// is set once the signature arrives, and close marks the end as the
// client's own.
interface SessionWatch {
  ended: Promise<SessionEnd>;
  token: string;
  close(): void;
}

function watchSession(stream: SessionStream): SessionWatch {
  let isClosed = false;
  let settle: (end: SessionEnd) => void = () => {};
  const watch: SessionWatch = {
    ended: new Promise((resolve) => {
      settle = resolve;
    }),
    token: "",
    close: () => {
      isClosed = true;
      stream.cancel();
    },
  };
  (stream as SessionStream & SessionStatusStream).on("status", (status) => {
    settle(sessionEndOf(status, isClosed, watch.token));
  });
  return watch;
}

)TS";

}  // namespace

std::string_view goSessionEndText() {
    return goSessionEnd;
}

std::string_view tsSessionEndText() {
    return tsSessionEnd;
}

}  // namespace geas
