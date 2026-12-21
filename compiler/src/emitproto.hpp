// The .proto emitter behind geas emit-proto. It spells every public
// contract as its own typed service, one rpc per pledge with the contract's
// argument and result types, so a consumer gets them from protoc alone. The
// signing rpc is the surface's one load bearing decision: Session takes
// what sign takes and answers with a stream whose first event is the
// signature, and the stream stays open for the instance's life. The pledge
// rpcs are unary and typed, keyed by the instance id the stream issued.
//
// Message names carry no contract prefix while the file declares one public
// contract; a file with several prefixes every contract scoped message with
// its contract's name so the shared file stays unambiguous. Each type
// definition is emitted once per file, tracked by name in seen_. The member
// functions are spread over emitproto.cpp, emitprototype.cpp,
// emitprotodecl.cpp, and emitprotomsg.cpp.
//
// The narrow spelling, emit-proto --narrow, brings Byte and Char onto the
// whole surface: a Byte rides uint32 and a Char rides a string of one
// Unicode scalar value. A string cannot say it is a Char by its type, so
// every field spelled narrow carries a trailing comment that names it, the
// marker the bridge server reads back out of the descriptor's source info.
// Without the flag the file is the one it always was. Every record, sum,
// and wrapper the emitter writes is also claimed in the names vector it
// was built with, so the bridge's own names are held apart from them, see
// emitprotonames.hpp
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "diagnostics.hpp"
#include "emitprotonames.hpp"
#include "irlookup.hpp"

namespace geas {

/**
 * snake_case to CamelCase, the rpc spelling of a pledge name.
 * @params name - the pledge name
 * @returns {std::string} - the CamelCase spelling
 */
std::string camelCase(std::string_view name);

/**
 * The Go session ending every emitted Go wrapper carries once.
 * @returns {std::string_view} - fixed text, the kinds, the end, and the watch
 */
std::string_view goSessionEndText();

/**
 * The TypeScript session ending every emitted TypeScript wrapper carries once.
 * @returns {std::string_view} - fixed text, the kinds, the end, and the watch
 */
std::string_view tsSessionEndText();

class ProtoEmitter {
public:
    ProtoEmitter(ModuleIR& ir, std::vector<Diagnostic>& diagnostics,
                 std::vector<BridgeName>& names, std::string_view stem, bool isNarrow);

    /**
     * Emits the whole .proto.
     * @returns {std::string} - the file, to be thrown away when faults landed in the diagnostics
     * vector the emitter was built with
     */
    std::string emit() &&;

private:
    // The file frame and the services, emitproto.cpp
    void top(std::string_view text);
    bool isSeen(std::string_view name) const;
    void emitService(const IRContract& contract);
    std::string prefixOf(const IRContract& contract) const;
    std::string requestName(std::string_view prefix, std::string_view camel) const;

    // Types on the wire, emitprototype.cpp
    std::string_view scalarOf(TyId type) const;
    std::string_view narrowNote(TyId type) const;
    std::string narrowTail(TyId type) const;
    std::string wordOf(TyId type) const;
    std::string tupleWord(const TyNode& node) const;
    std::string returnName(TyId ret) const;
    bool isPlainSum(TyId type) const;
    bool tracksPresence(TyId inner) const;
    std::string ensureType(TyId type, std::int64_t lo, std::int64_t hi);
    std::string ensureUnit();
    void claimWrapper(std::string_view word, TyId type, std::int64_t lo, std::int64_t hi);
    std::string ensureOption(TyId type, std::int64_t lo, std::int64_t hi);
    std::string ensureList(TyId type, std::int64_t lo, std::int64_t hi);
    std::string ensureMap(TyId type, std::int64_t lo, std::int64_t hi);
    std::string ensureTuple(TyId type, std::int64_t lo, std::int64_t hi);

    // Declared records and sums, emitprotodecl.cpp
    std::string ensureRecord(std::string_view name, std::int64_t lo, std::int64_t hi);
    std::string ensureSum(const IRSum& sum, std::int64_t lo, std::int64_t hi);
    void claimSum(const IRSum& sum, bool isPlain);
    void emitPlainSum(const IRSum& sum);
    bool emitArmMessages(const IRSum& sum, std::int64_t lo, std::int64_t hi);
    std::string fieldLine(std::string_view name, TyId type, std::int64_t number, std::int64_t lo,
                          std::int64_t hi);
    bool buildFieldLines(const std::vector<FieldSig>& fields, std::int64_t lo, std::int64_t hi,
                         std::vector<std::string>& lines);

    // One contract's messages, emitprotomsg.cpp
    void emitContractMessages(const IRContract& contract);
    std::vector<std::string> vowSpellings(const IRContract& contract);
    std::string_view vowLabel(TyId type) const;
    bool isBridgedComposite(TyKind kind) const;
    void emitSignRequest(const IRContract& contract, std::string_view prefix,
                         const std::vector<std::string>& spellings);
    void emitSigned(const IRContract& contract, std::string_view prefix,
                    const std::vector<std::string>& spellings);
    void emitSessionMessages(std::string_view prefix);
    std::string ensureReturn(const IRPledge& pledge, TyId ret);
    std::string ensureResult(TyId ret, std::int64_t lo, std::int64_t hi);
    void emitRequestMessage(const IRPledge& pledge, std::string_view prefix);

    // The signal rpcs and their requests, emitprotosignal.cpp
    void emitSignalRequests(const IRContract& contract, std::string_view prefix);
    void emitSignalRpcs(const IRContract& contract, std::string_view prefix);

    IRLookup lookup_;
    std::vector<BridgeName>& names_;
    std::string stem_;
    std::string out_;
    std::vector<std::string> seen_;
    bool hasManyContracts_ = false;
    bool isNarrow_ = false;
};

}  // namespace geas
