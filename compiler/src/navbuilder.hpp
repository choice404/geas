// The insides of the name index, see navindex.hpp. TokenView lexes every
// loaded file again into one program wide token stream and answers the
// questions the tree cannot, since a parameter, a field, a let, or a
// pattern carries no span of its own: where its name token is, what its
// declaration line reads, and which comment sits above it. Builder walks
// the tree once for declarations and once for bodies, mirroring the
// checker's scopes, and then claims every name token nothing claimed yet.
// The member functions are spread over the nav*.cpp files by area
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ast.hpp"
#include "lexer.hpp"
#include "navindex.hpp"

namespace geas::nav {

// One file's place in a program buffer, its base and its length
struct FileRange {
    std::int64_t base;
    std::int64_t length;
};

class TokenView {
public:
    explicit TokenView(const Program& program);
    TokenView(std::string_view text, const std::vector<FileRange>& files);

    const std::vector<Token>& tokens() const { return tokens_; }
    std::string_view text(const Token& token) const;
    std::string_view text(int index) const;
    TokenKind kind(int index) const;
    int count() const { return static_cast<int>(tokens_.size()); }
    int firstAtOrAfter(std::int64_t offset) const;
    int lastBefore(std::int64_t offset) const;
    int startingAt(std::int64_t offset) const;
    int findName(std::int64_t lo, std::int64_t hi, std::string_view name) const;
    int closerOf(int open) const;
    int skipType(int index) const;
    std::string join(int begin, int end) const;
    std::string lineSignature(int start, bool keepsBrackets) const;
    std::string fieldSignature(int name) const;
    std::string docAbove(int anchor) const;
    std::string_view between(std::int64_t lo, std::int64_t hi) const;
    const std::vector<CommentSpan>& comments() const { return comments_; }

private:
    bool isLineStart(std::int64_t offset) const;

    std::string_view text_;
    std::vector<Token> tokens_;
    std::vector<CommentSpan> comments_;
};

/**
 * The lines of one comment with its markers taken off, a block comment's
 * leading stars too and its blank edges dropped.
 * @params body - the comment as written, isBlock - whether it is a block comment
 * @returns {std::vector<std::string>} - its lines
 */
std::vector<std::string> commentLines(std::string_view body, bool isBlock);

// The span a contract's body covers and the contract
struct ContractExtent {
    std::int64_t lo;
    std::int64_t hi;
    const ContractDecl* contract;
};

using NameTable = std::unordered_map<std::string, int>;

class Builder {
public:
    Builder(const Program& program, Typing typing);

    Index run() &&;

private:
    // Declarations, navdecls.cpp
    int addDecl(DeclKind kind, std::string_view name, int token, std::string signature,
                std::string detail, int anchor);
    void collectTop(const geas::Decl& decl);
    std::vector<std::string> collectFields(int name, const std::vector<Field>& fields,
                                           DeclKind kind, const std::string& owner);
    void collectRecord(const RecordDecl& record);
    void collectSum(const SumDecl& sum);
    void collectProvisional(const ProvisionalDecl& provisional);
    void collectAttribute(const AttributeDecl& attribute);
    void collectContract(const ContractDecl& contract);
    void collectMember(const ContractDecl& contract, const Member& member, NameTable& members);
    void collectSubcontract(const ContractDecl& contract, const SubcontractDecl& sub,
                            NameTable& members);
    int collectCallable(DeclKind kind, std::string_view name, std::int64_t lo, std::int64_t hi,
                        const std::string& owner);
    void collectSchema(const ContractDecl& contract, const SchemaDecl& schema,
                       NameTable& members);
    void collectParams(int owner, int name, std::string_view ownerName);
    void collectImports();
    void adoptTable(const std::string& table, int owner);

    // Bodies and scopes, navwalk.cpp
    void walkContract(const ContractDecl& contract);
    void walkContractMember(const Member& member);
    void walkAmends(const AmendsDecl& amends);
    void walkCallable(int decl, std::optional<BlockId> body);
    void walkBlock(BlockId id);
    void walkStmt(StmtId id);
    void walkLet(const LetStmt& let);
    void walkFor(const ForStmt& loop);
    void walkLane(const LaneStmt& lane);
    int declareLocal(int nameToken, std::string signature, int anchor);
    int lookupLocal(std::string_view name) const;
    void walkIdent(const Expr& expr, const Identifier& ident);
    std::string typeText(TyId type) const;
    TyId exprType(ExprId id) const;

    // Expressions, navexpr.cpp
    void walkExpr(ExprId id);
    void walkExprKind(const Expr& expr);
    void claimSignal(int token, const std::string& signal);
    void walkCall(const Expr& expr, const CallExpr& call);
    void walkLabels(const CallExpr& call, int target);
    void walkMember(const Expr& expr, const MemberExpr& member);
    int memberTarget(const MemberExpr& member, std::string& builtin) const;
    void walkRecordLiteral(const Expr& expr, const RecordLiteral& literal);
    void walkMatch(const Expr& expr, const MatchExpr& match);
    void walkSelect(const Expr& expr, const SelectExpr& select);
    int walkArmBody(const ArmBody& body, int arrow);
    void bindPattern(PatternId pattern, int lo, int hi);
    void collectBinds(PatternId pattern, std::unordered_map<std::string, PatternId>& binds) const;
    int calleeDecl(const CallExpr& call) const;

    // The index itself, navindex.cpp
    void addUse(std::int64_t lo, std::int64_t hi, int decl, std::string builtin = {});
    void claimToken(int token, int decl, std::string builtin = {});
    void claimFallback(int token);
    int fallbackDecl(std::string_view name, std::int64_t offset) const;
    const ContractDecl* contractAround(std::int64_t offset) const;

    const Program& program_;
    const Ast& ast_;
    Typing typing_;
    TokenView view_;
    Index index_;
    NameTable globals_;
    NameTable attributes_;
    std::unordered_map<std::string, NameTable> fields_;
    std::unordered_map<const ContractDecl*, NameTable> members_;
    std::unordered_map<std::string, const ContractDecl*> contracts_;
    std::unordered_map<const void*, int> declOf_;
    std::vector<ContractExtent> extents_;
    std::unordered_map<std::int64_t, int> claimed_;
    std::vector<std::unordered_map<std::string, int>> scopes_;
    const ContractDecl* contract_ = nullptr;
    int owner_ = -1;
    std::string storeSchema_;
    bool isInAmends_ = false;
};

}  // namespace geas::nav
