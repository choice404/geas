// The SQL text the store builds: the keyed statements of the SQLite backend
// and the predicate forms every backend with a SQL engine receives. The text
// is the subset docs/abi.md lists, byte for byte, since a backend in another
// language reads it
#include <cstring>

#include "store.hpp"

namespace geas::rt {

// ---- SqlText ----

void SqlText::add(const char* s) {
    if (isFailed_) return;
    size_t n = strlen(s);
    size_t at = buf_.size();
    // Room for the text and the NUL that rides past it
    if (buf_.reserve(at + n + 1) != Status::Ok) {
        isFailed_ = true;
        return;
    }
    for (size_t i = 0; i < n; i++) buf_.push(s[i]);
}

void SqlText::addUint(uint64_t n) {
    char digits[24];
    size_t i = sizeof(digits);
    digits[--i] = 0;
    do {
        digits[--i] = static_cast<char>('0' + n % 10);
        n /= 10;
    } while (n);
    add(digits + i);
}

const char* SqlText::text() {
    if (isFailed_) return nullptr;
    if (buf_.push('\0') != Status::Ok) return nullptr;
    buf_.truncate(buf_.size() - 1);
    return buf_.data();
}

void SqlText::freeAll() {
    buf_.freeAll();
    isFailed_ = false;
}

namespace {

constexpr const char* cmpOps[] = {"=", "<>", "<", "<=", ">", ">="};

// c0, c1, ... cn
void addColumns(SqlText& q, const GeasSchemaDesc& s) {
    for (uint32_t i = 0; i < s.ncols; i++) {
        if (i) q.add(", ");
        q.add(s.cols[i].name);
    }
}

// SELECT c0, ... cn FROM t WHERE
void addSelectHead(SqlText& q, const GeasSchemaDesc& s) {
    q.add("SELECT ");
    addColumns(q, s);
    q.add(" FROM ");
    q.add(s.table);
    q.add(" WHERE ");
}

// One term, col OP ?N
void addTerm(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm& t, uint32_t slot) {
    q.add(s.cols[t.col].name);
    q.add(" ");
    q.add(cmpOps[t.cmp]);
    q.add(" ?");
    q.addUint(slot);
}

// a OP ?1 AND b OP ?2 ...
void addAndTerms(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                 uint32_t nterms) {
    for (uint32_t i = 0; i < nterms; i++) {
        if (i) q.add(" AND ");
        addTerm(q, s, terms[i], i + 1);
    }
}

// (a OP ?1 AND ...) OR (...), the slots counted across the groups
void addAnyTerms(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                 const uint32_t* groupLens, uint32_t ngroups) {
    uint32_t at = 0;
    for (uint32_t g = 0; g < ngroups; g++) {
        q.add(g ? " OR (" : "(");
        for (uint32_t i = 0; i < groupLens[g]; i++) {
            if (i) q.add(" AND ");
            addTerm(q, s, terms[at], at + 1);
            at++;
        }
        q.add(")");
    }
}

// The literal zero of a summed column's type
const char* zeroOf(const GeasSchemaDesc& s, uint32_t col) {
    return s.cols[col].ty == GEAS_TY_FLOAT ? "0.0" : "0";
}

// SELECT COALESCE(SUM(c), ZERO) FROM t WHERE
void addSumHead(SqlText& q, const GeasSchemaDesc& s, uint32_t col) {
    q.add("SELECT COALESCE(SUM(");
    q.add(s.cols[col].name);
    q.add("), ");
    q.add(zeroOf(s, col));
    q.add(") FROM ");
    q.add(s.table);
    q.add(" WHERE ");
}

void addOrder(SqlText& q, const GeasSchemaDesc& s, uint32_t col, uint32_t isDesc) {
    q.add(" ORDER BY ");
    q.add(s.cols[col].name);
    q.add(isDesc ? " DESC" : " ASC");
}

uint32_t termTotal(const uint32_t* groupLens, uint32_t ngroups) {
    uint32_t total = 0;
    for (uint32_t g = 0; g < ngroups; g++) total += groupLens[g];
    return total;
}

}  // namespace

// ---- the predicate forms ----

void sqlSelectEq(SqlText& q, const GeasSchemaDesc& s, uint32_t col) {
    addSelectHead(q, s);
    q.add(s.cols[col].name);
    q.add("=?1");
}

void sqlSelectWhere(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                    uint32_t nterms) {
    addSelectHead(q, s);
    addAndTerms(q, s, terms, nterms);
}

void sqlCountWhere(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                   uint32_t nterms) {
    q.add("SELECT COUNT(*) FROM ");
    q.add(s.table);
    q.add(" WHERE ");
    addAndTerms(q, s, terms, nterms);
}

void sqlSumWhere(SqlText& q, const GeasSchemaDesc& s, uint32_t sumCol,
                 const GeasStoreTerm* terms, uint32_t nterms) {
    addSumHead(q, s, sumCol);
    addAndTerms(q, s, terms, nterms);
}

void sqlSelectOrdered(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                      uint32_t nterms, uint32_t orderCol, uint32_t orderDesc, bool isBounded) {
    addSelectHead(q, s);
    addAndTerms(q, s, terms, nterms);
    addOrder(q, s, orderCol, orderDesc);
    if (!isBounded) return;
    q.add(" LIMIT ?");
    q.addUint(static_cast<uint64_t>(nterms) + 1);
}

void sqlSelectAny(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                  const uint32_t* groupLens, uint32_t ngroups, uint32_t orderCol,
                  uint32_t orderDesc, bool isBounded) {
    addSelectHead(q, s);
    addAnyTerms(q, s, terms, groupLens, ngroups);
    if (orderCol != storeNoOrder) addOrder(q, s, orderCol, orderDesc);
    if (!isBounded) return;
    q.add(" LIMIT ?");
    q.addUint(static_cast<uint64_t>(termTotal(groupLens, ngroups)) + 1);
}

void sqlCountAny(SqlText& q, const GeasSchemaDesc& s, const GeasStoreTerm* terms,
                 const uint32_t* groupLens, uint32_t ngroups) {
    q.add("SELECT COUNT(*) FROM ");
    q.add(s.table);
    q.add(" WHERE ");
    addAnyTerms(q, s, terms, groupLens, ngroups);
}

void sqlSumAny(SqlText& q, const GeasSchemaDesc& s, uint32_t sumCol, const GeasStoreTerm* terms,
               const uint32_t* groupLens, uint32_t ngroups) {
    addSumHead(q, s, sumCol);
    addAnyTerms(q, s, terms, groupLens, ngroups);
}

void sqlExtremeAny(SqlText& q, const GeasSchemaDesc& s, uint32_t aggCol, uint32_t isDesc,
                   const GeasStoreTerm* terms, const uint32_t* groupLens, uint32_t ngroups) {
    q.add("SELECT ");
    q.add(s.cols[aggCol].name);
    q.add(" FROM ");
    q.add(s.table);
    q.add(" WHERE ");
    addAnyTerms(q, s, terms, groupLens, ngroups);
    addOrder(q, s, aggCol, isDesc);
    q.add(" LIMIT 1");
}

void sqlAvgAny(SqlText& q, const GeasSchemaDesc& s, uint32_t aggCol, const GeasStoreTerm* terms,
               const uint32_t* groupLens, uint32_t ngroups) {
    q.add("SELECT COUNT(*), COALESCE(SUM(");
    q.add(s.cols[aggCol].name);
    q.add("), ");
    q.add(zeroOf(s, aggCol));
    q.add(") FROM ");
    q.add(s.table);
    q.add(" WHERE ");
    addAnyTerms(q, s, terms, groupLens, ngroups);
}

// ---- the keyed statements ----

void sqlRowSelect(SqlText& q, const GeasSchemaDesc& s) {
    addSelectHead(q, s);
    q.add(s.cols[0].name);
    q.add("=?");
}

void sqlRowInsert(SqlText& q, const GeasSchemaDesc& s) {
    q.add("INSERT INTO ");
    q.add(s.table);
    q.add("(");
    addColumns(q, s);
    q.add(") VALUES(");
    for (uint32_t i = 0; i < s.ncols; i++) q.add(i ? ", ?" : "?");
    q.add(")");
}

void sqlRowUpdate(SqlText& q, const GeasSchemaDesc& s) {
    q.add("UPDATE ");
    q.add(s.table);
    q.add(" SET ");
    for (uint32_t i = 0; i < s.ncols; i++) {
        if (i) q.add(", ");
        q.add(s.cols[i].name);
        q.add("=?");
    }
    q.add(" WHERE ");
    q.add(s.cols[0].name);
    q.add("=?");
}

void sqlRowDelete(SqlText& q, const GeasSchemaDesc& s) {
    q.add("DELETE FROM ");
    q.add(s.table);
    q.add(" WHERE ");
    q.add(s.cols[0].name);
    q.add("=?");
}

}  // namespace geas::rt
