// The names the bridge surface writes, see emitprotonames.hpp. The fixed
// names follow the text emitproto.cpp, emitsession.cpp, and
// emitsessionend.cpp write, and the Go stub names follow protoc-gen-go and
// protoc-gen-go-grpc, so a name added to any of them is added here too. A
// proto name lands in Go under its GoCamelCase spelling, while the session
// wrapper's own names land as written
#include "emitprotonames.hpp"

#include <algorithm>
#include <initializer_list>
#include <unordered_map>

#include "emitc.hpp"
#include "emitproto.hpp"
#include "emittext.hpp"

namespace geas {

namespace {

bool isASCIILower(char c) {
    return c >= 'a' && c <= 'z';
}

void claim(std::vector<BridgeName>& names, std::string name, std::string_view origin,
           BridgeSpace space, std::int64_t lo, std::int64_t hi) {
    names.push_back(BridgeName{std::move(name), std::string{origin}, space, lo, hi, false});
}

void claimAll(std::vector<BridgeName>& names, std::initializer_list<std::string_view> each,
              std::string_view origin, BridgeSpace space) {
    for (const std::string_view name : each) {
        claim(names, std::string{name}, origin, space, -1, -1);
    }
}

// A proto enum: its name, each value in the package scope proto shares
// with the enum, and in Go the type, a constant per value, and the two maps
void claimEnum(std::vector<BridgeName>& names, std::string_view enumName,
               std::initializer_list<std::string_view> values, std::string_view origin) {
    claimMessage(names, enumName, origin, -1, -1, false);
    const std::string goEnum = goCamelCase(enumName);
    for (const std::string_view value : values) {
        claim(names, std::string{value}, origin, BridgeSpace::Proto, -1, -1);
        claim(names, joined(goEnum, "_", value), origin, BridgeSpace::Go, -1, -1);
    }
    claim(names, joined(goEnum, "_name"), origin, BridgeSpace::Go, -1, -1);
    claim(names, joined(goEnum, "_value"), origin, BridgeSpace::Go, -1, -1);
}

// The lifecycle surface every .proto carries, and the signal reply and the
// course read a file carries when a contract of it needs them
void claimFixedProto(std::vector<BridgeName>& names, bool hasWorkflow, bool hasSignals,
                     bool hasCourse) {
    constexpr std::string_view lifecycle = "the shared lifecycle messages";
    if (hasWorkflow) {
        claimEnum(names, "ContractState",
                  {"UNSIGNED", "SIGNED", "FULFILLED", "PARTIAL", "BROKEN", "REMEDYING"}, lifecycle);
    } else {
        claimEnum(names, "ContractState", {"UNSIGNED", "SIGNED", "FULFILLED", "PARTIAL", "BROKEN"},
                  lifecycle);
    }
    for (const std::string_view message :
         {"PledgeError", "PartialRequest", "PartialReply", "BreakRequest", "BreakReply"}) {
        claimMessage(names, message, lifecycle, -1, -1, false);
    }
    if (hasSignals) {
        claimMessage(names, "SignalReply", "the shared signal reply", -1, -1, false);
    }
    if (!hasCourse) {
        return;
    }
    constexpr std::string_view course = "the shared course read";
    claimEnum(names, "CourseState",
              {"COURSE_NONE", "COURSE_RUNNING", "COURSE_WAITING", "COURSE_FINISHED",
               "COURSE_HALTED", "COURSE_CANCELLED"},
              course);
    claimMessage(names, "CourseRequest", course, -1, -1, false);
    claimMessage(names, "CourseReply", course, -1, -1, false);
}

// The ending both session wrappers carry once per file
void claimFixedWrappers(std::vector<BridgeName>& names, bool hasCourse) {
    claimAll(names,
             {"SessionEndKind", "SessionHandedOver", "SessionBroken", "SessionClosed",
              "SessionFailed", "SessionEnd", "sessionEndKey", "sessionHandoverDetail",
              "sessionEndOf", "sessionWatch", "watchSession"},
             "the Go session ending", BridgeSpace::Go);
    claimAll(names,
             {"SessionStream", "SessionEndKind", "SessionEnd", "SessionStatus",
              "SessionStatusStream", "SESSION_END_KEY", "SESSION_HANDOVER_DETAIL",
              "CODE_CANCELLED", "CODE_UNAVAILABLE", "sessionEndOf", "SessionWatch",
              "watchSession"},
             "the TypeScript session ending", BridgeSpace::TypeScript);
    if (hasCourse) {
        claimAll(names, {"CourseReply"}, "the TypeScript course read", BridgeSpace::TypeScript);
    }
}

// The request message of one pledge, the spelling ProtoEmitter::requestName
// writes: a pledge spelled sign steps aside from the session's SignRequest
std::string pledgeRequest(std::string_view prefix, std::string_view camel) {
    return joined(prefix, camel, camel == "Sign" ? "PledgeRequest" : "Request");
}

// The rpcs of one contract's service, in the order the service declares them
std::vector<std::string> rpcNames(const IRContract& contract) {
    std::vector<std::string> rpcs{"Session", "Resume"};
    for (std::size_t i = 0; !contract.course && i < contract.pledges.size(); ++i) {
        rpcs.push_back(camelCase(contract.pledges[i].name));
    }
    for (const IRSignal& signal : contract.signals) {
        rpcs.push_back(joined("Signal", camelCase(signal.name)));
    }
    rpcs.emplace_back("GetPartial");
    if (contract.course) {
        rpcs.emplace_back("GetCourse");
    }
    rpcs.emplace_back("Break");
    return rpcs;
}

// The Go names protoc-gen-go-grpc writes for one service
void claimStubs(std::vector<BridgeName>& names, const IRContract& contract) {
    const std::string origin = joined("the gRPC stubs of the contract ", contract.name);
    const std::string service = goCamelCase(contract.name);
    const auto go = [&](std::string name) {
        claim(names, std::move(name), origin, BridgeSpace::Go, contract.lo, contract.hi);
    };
    for (const std::string_view suffix : {"Client", "Server"}) {
        go(joined(service, suffix));
    }
    go(joined("New", service, "Client"));
    go(joined("Register", service, "Server"));
    go(joined("Unimplemented", service, "Server"));
    go(joined("Unsafe", service, "Server"));
    go(joined(service, "_ServiceDesc"));
    for (const std::string_view stream : {"_SessionClient", "_SessionServer", "_ResumeClient",
                                          "_ResumeServer"}) {
        go(joined(service, stream));
    }
    for (const std::string& rpc : rpcNames(contract)) {
        go(joined(service, "_", goCamelCase(rpc), "_FullMethodName"));
    }
}

// The .proto's own names for one contract: the service, its session
// messages, and a request message per pledge and per signal
void claimContractProto(std::vector<BridgeName>& names, const IRContract& contract,
                        std::string_view prefix) {
    const std::string origin = joined("the session surface of the contract ", contract.name);
    claim(names, contract.name, origin, BridgeSpace::Proto, contract.lo, contract.hi);
    for (const std::string_view message : {"SignRequest", "Signed", "SessionEvent",
                                           "ResumeRequest"}) {
        claimMessage(names, joined(prefix, message), origin, contract.lo, contract.hi, false);
    }
    for (std::size_t i = 0; !contract.course && i < contract.pledges.size(); ++i) {
        const IRPledge& pledge = contract.pledges[i];
        claimMessage(names, pledgeRequest(prefix, camelCase(pledge.name)),
                     joined("the pledge ", pledge.name, " of the contract ", contract.name),
                     pledge.lo, pledge.hi, false);
    }
    for (const IRSignal& signal : contract.signals) {
        claimMessage(names, joined(prefix, "Signal", camelCase(signal.name), "Request"),
                     joined("the signal ", signal.name, " of the contract ", contract.name),
                     signal.lo, signal.hi, false);
    }
}

// What the two session wrappers write for one contract
void claimContractWrappers(std::vector<BridgeName>& names, const IRContract& contract) {
    const std::string& name = contract.name;
    const std::string goOrigin = joined("the Go session handle of the contract ", name);
    for (std::string each : {joined(name, "ShapeHash"), joined(name, "Session"),
                             joined("Open", name, "Session"), joined("Resume", name, "Session"),
                             joined("Follow", name, "Session")}) {
        claim(names, std::move(each), goOrigin, BridgeSpace::Go, contract.lo, contract.hi);
    }
    const std::string tsOrigin = joined("the TypeScript session of the contract ", name);
    const auto ts = [&](std::string each) {
        claim(names, std::move(each), tsOrigin, BridgeSpace::TypeScript, contract.lo, contract.hi);
    };
    for (const std::string_view suffix : {"ShapeHash", "SignRequest", "ResumeRequest", "Signed",
                                          "Session"}) {
        ts(joined(name, suffix));
    }
    for (const std::string_view verb : {"open", "resume", "follow"}) {
        ts(joined(verb, name, "Session"));
    }
    if (contract.course) {
        ts(joined("get", name, "Course"));
    }
    for (const IRSignal& signal : contract.signals) {
        ts(joined("signal", name, camelCase(signal.name)));
    }
}

std::string_view spaceWord(BridgeSpace space) {
    switch (space) {
        case BridgeSpace::Proto: return "the .proto";
        case BridgeSpace::Go: return "Go";
        case BridgeSpace::TypeScript: return "TypeScript";
    }
    return "";
}

// The key two claims clash under, the space and the name
std::string clashKey(const BridgeName& claimed) {
    return joined(spaceWord(claimed.space), "\n", claimed.name);
}

// The pair of sources a clash is reported once for, either order
std::string pairKey(const BridgeName& first, const BridgeName& second) {
    const bool isOrdered = first.origin < second.origin;
    return isOrdered ? joined(first.origin, "\n", second.origin)
                     : joined(second.origin, "\n", first.origin);
}

// Faults one clash at the program's own declaration when one side is one,
// at the later claim's source otherwise
void reportClash(const IRLookup& lookup, const BridgeName& earlier, const BridgeName& later) {
    const bool isEarlierSite = earlier.isDeclared && !later.isDeclared;
    const bool hasLaterSpan = later.lo >= 0;
    const BridgeName& site = isEarlierSite || !hasLaterSpan ? earlier : later;
    const BridgeName& other = &site == &earlier ? later : earlier;
    lookup.fault(site.lo, site.hi,
                 joined("codegen: ", site.origin, " collides with ", other.origin,
                        " on the bridge surface: ", site.name, " in ", spaceWord(site.space)));
}

}  // namespace

std::string goCamelCase(std::string_view name) {
    std::string out;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        const bool isNextLower = i + 1 < name.size() && isASCIILower(name[i + 1]);
        if (c == '_' && i == 0) {
            out.push_back('X');
            continue;
        }
        if (c == '_' && isNextLower) {
            continue;
        }
        if (c >= '0' && c <= '9') {
            out.push_back(c);
            continue;
        }
        out.push_back(isASCIILower(c) ? static_cast<char>(c - 'a' + 'A') : c);
        // A run of lowercase letters rides behind the letter that starts it
        for (; i + 1 < name.size() && isASCIILower(name[i + 1]); ++i) {
            out.push_back(name[i + 1]);
        }
    }
    return out;
}

void claimMessage(std::vector<BridgeName>& names, std::string_view message,
                  std::string_view origin, std::int64_t lo, std::int64_t hi, bool isDeclared) {
    names.push_back(BridgeName{std::string{message}, std::string{origin}, BridgeSpace::Proto, lo,
                               hi, isDeclared});
    names.push_back(BridgeName{goCamelCase(message), std::string{origin}, BridgeSpace::Go, lo, hi,
                               isDeclared});
}

void claimSurfaceNames(const IRLookup& lookup, std::vector<BridgeName>& names) {
    const std::vector<const IRContract*> contracts = lookup.publicContracts();
    const bool hasManyContracts = contracts.size() > 1;
    bool hasWorkflow = false;
    bool hasSignals = false;
    bool hasCourse = false;
    for (const IRContract* contract : contracts) {
        hasWorkflow = hasWorkflow || hasWorkflowTail(*contract);
        hasSignals = hasSignals || !contract->signals.empty();
        hasCourse = hasCourse || contract->course.has_value();
    }
    claimFixedProto(names, hasWorkflow, hasSignals, hasCourse);
    claimFixedWrappers(names, hasCourse);
    for (const IRContract* contract : contracts) {
        const std::string_view prefix = hasManyContracts ? std::string_view{contract->name} : "";
        claimContractProto(names, *contract, prefix);
        claimStubs(names, *contract);
        claimContractWrappers(names, *contract);
    }
}

void checkBridgeNames(const IRLookup& lookup, const std::vector<BridgeName>& names) {
    // Each key's claims, one per distinct source
    std::unordered_map<std::string, std::vector<std::size_t>> sources;
    std::vector<std::string> reported;
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::vector<std::size_t>& earlier = sources[clashKey(names[i])];
        const auto isSameSource = [&](std::size_t j) { return names[j].origin == names[i].origin; };
        if (std::ranges::any_of(earlier, isSameSource)) {
            continue;
        }
        for (const std::size_t j : earlier) {
            std::string pair = pairKey(names[j], names[i]);
            if (std::ranges::find(reported, pair) == reported.end()) {
                reported.push_back(std::move(pair));
                reportClash(lookup, names[j], names[i]);
            }
        }
        earlier.push_back(i);
    }
}

}  // namespace geas
